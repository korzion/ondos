"""Shared bus helper for every Python program (IF-03).

    from shared.bus import Bus
    from shared import topics as T

    bus = Bus("vision")                     # program id = envelope writer
    bus.connect()                           # LWT + sys/online/vision = true
    bus.subscribe(T.GAME_STATE, on_state)   # on_state(topic, msg, t_recv_s)
    bus.publish(T.VISION_BALL, {...})       # envelope, QoS, retain and checks are added here

What it does for you:
- envelope: timestamp_s (wall clock at start + perf_counter), seq per topic, version, writer
- QoS and retained flag from shared/interfaces/topics.json
- schema check on publish (your bug) and on receive (rejects unknown versions / bad payloads)
- drops repeated QoS 1 deliveries (same writer, seq and timestamp_s)
- drops writer = replay unless subscribe(..., accept_replay=True)
- sys/online/<program>: true on connect, false via MQTT Last Will
- username = program, no password: the station broker (station.conf) lets only a topic's writer publish it
- MQTT 5 with a subscription identifier per pattern (#357): the broker sends one copy of a message per matching
  pattern (or one copy with several identifiers), and a copy reaches only the callbacks of its own patterns, so a
  message that matches two patterns (vision/image and vision/#) reaches each callback once, also a JPEG, which has
  no envelope for the repeat check; the repeat check is per subscription
- a retained message reaches only the subscriptions that had no message of its topic since their (re)subscribe:
  MQTT sends the retained messages of a pattern again when a second callback subscribes to it (as the C++ Bus)
"""
from __future__ import annotations

import json
import logging
import threading
import time
from collections import deque
from dataclasses import dataclass, field
from typing import Callable

import paho.mqtt.client as mqtt
from paho.mqtt.packettypes import PacketTypes
from paho.mqtt.properties import Properties

from shared import topics as T
from shared.interfaces import ValidationError, validate

log = logging.getLogger("ondos.bus")

Callback = Callable[[str, object, float], None]


class Clock:
    """Laptop clock (IF-03): wall clock taken once, then perf_counter differences."""

    def __init__(self) -> None:
        self._t0_wall = time.time()
        self._t0_perf = time.perf_counter()

    def now_s(self) -> float:
        return self._t0_wall + (time.perf_counter() - self._t0_perf)


CLOCK = Clock()


def now_s() -> float:
    return CLOCK.now_s()


def age_s(msg: dict, now: float | None = None) -> float:
    """Age of a message from its envelope timestamp_s (IF-03)."""
    return (now_s() if now is None else now) - msg["timestamp_s"]


@dataclass(eq=False)
class _Subscription:
    pattern: str
    callback: Callback
    accept_replay: bool
    topics_seen: set[str] = field(default_factory=set)  # delivered since the (re)subscribe; their retained message is old


def _subscription_ids(m: mqtt.MQTTMessage) -> tuple[int, ...] | None:
    """The subscription identifiers of a copy, or None when it has none (a broker without MQTT 5)."""
    ids = getattr(m.properties, "SubscriptionIdentifier", None) if m.properties is not None else None
    if ids is None:
        return None
    return tuple(sorted(ids)) if isinstance(ids, list) else (ids,)


class Bus:
    def __init__(self, program: str, host: str = T.BROKER_HOST, port: int = T.BROKER_TCP_PORT,
                 validate_messages: bool = True) -> None:
        if program not in T.WRITER_VALUES:
            raise ValueError(f"unknown program {program!r}; allowed: {T.WRITER_VALUES}")
        self.program = program
        self.host, self.port = host, port
        self.validate_messages = validate_messages
        self._seq: dict[str, int] = {}
        self._subs: list[_Subscription] = []
        self._sub_ids: dict[str, int] = {}  # MQTT 5 subscription identifier of each pattern at the broker
        self._next_sub_id = 1
        self._seen: dict[tuple[int | None, str], deque] = {}  # per subscription identifier and topic
        self._lock = threading.Lock()
        self._connected = threading.Event()
        # Messages dropped by the receive checks. Counted per copy, so with a broker that sends one copy per pattern
        # a bad message counts once per matching pattern.
        self.rejected = 0
        self._client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=f"ondos-{program}-{id(self):x}",
                                   protocol=mqtt.MQTTv5)
        self._client.username_pw_set(program)  # open brokers accept it; the station broker's ACL needs it
        self._client.will_set(T.sys_online(program), json.dumps(False), qos=1, retain=True)
        self._client.on_connect = self._on_connect
        self._client.on_disconnect = self._on_disconnect
        self._client.on_message = self._on_message

    # ------------------------------------------------------------ connection
    def connect(self, timeout_s: float = 5.0) -> None:
        # clean_start: a new session on every connect, as the MQTT 3.1.1 clean session before (#357)
        self._client.connect(self.host, self.port, keepalive=10, clean_start=True)
        self._client.loop_start()
        if not self._connected.wait(timeout_s):
            raise ConnectionError(f"no broker at {self.host}:{self.port}")

    def is_connected(self) -> bool:
        """True while the broker connection is up. Becomes False as soon as the connection drops and True again after the automatic reconnect."""
        return self._connected.is_set()

    def close(self) -> None:
        """Clean shutdown: sys/online/<program> = false, then disconnect."""
        if self._connected.is_set():
            self._client.publish(T.sys_online(self.program), json.dumps(False), qos=1, retain=True).wait_for_publish(2)
        self._client.disconnect()
        self._client.loop_stop()
        self._connected.clear()

    def __enter__(self) -> "Bus":
        self.connect()
        return self

    def __exit__(self, *exc) -> None:
        self.close()

    def _on_disconnect(self, client, userdata, flags, reason_code, properties) -> None:
        self._connected.clear()

    def _on_connect(self, client, userdata, flags, reason_code, properties) -> None:
        client.publish(T.sys_online(self.program), json.dumps(True), qos=1, retain=True)
        with self._lock:
            patterns = list(self._sub_ids.items())
            for s in self._subs:
                s.topics_seen.clear()  # every subscription takes the retained messages again
        for pattern, sub_id in patterns:
            self._subscribe_at_broker(pattern, sub_id)
        self._connected.set()

    def _subscribe_at_broker(self, pattern: str, sub_id: int) -> None:
        properties = Properties(PacketTypes.SUBSCRIBE)
        properties.SubscriptionIdentifier = sub_id
        self._client.subscribe(pattern, options=mqtt.SubscribeOptions(qos=1), properties=properties)

    # ------------------------------------------------------------ publish
    def envelope(self, topic: str) -> dict:
        info = T.topic_info(topic)
        with self._lock:
            seq = self._seq.get(topic, 0)
            self._seq[topic] = seq + 1
        return {"timestamp_s": now_s(), "seq": seq, "version": info["version"], "writer": self.program}

    def publish(self, topic: str, fields: dict | bytes | bool) -> dict | bytes | bool:
        """Publish the topic's own fields; the envelope is added here. Returns what was sent."""
        info = T.topic_info(topic)
        if info["payload"] == "json":
            overlap = {"timestamp_s", "seq", "version", "writer"} & set(fields)
            if overlap:
                raise ValueError(f"{topic}: envelope fields {sorted(overlap)} are filled in by the bus helper")
            msg = {**self.envelope(topic), **fields}
        else:
            msg = fields
        self.publish_raw(topic, msg)
        return msg

    def publish_raw(self, topic: str, msg, retain: bool | None = None) -> None:
        """Publish a complete message as is (used by the playback tool)."""
        info = T.topic_info(topic)
        if self.validate_messages:
            validate(topic, msg)
        if info["payload"] == "jpeg":
            data = bytes(msg)
        else:
            data = json.dumps(msg, separators=(",", ":"), allow_nan=False)
        self._client.publish(topic, data, qos=info["qos"], retain=info["retained"] if retain is None else retain)

    def clear_retained(self, topic: str) -> None:
        """Remove the retained message of a topic (test brokers between tests)."""
        self._client.publish(topic, b"", qos=1, retain=True).wait_for_publish(2)

    def resubscribe(self) -> None:
        """Subscribe again to every pattern, so retained messages are delivered again (Recorder, IF-09)."""
        with self._lock:
            patterns = list(self._sub_ids.items())
            for s in self._subs:
                s.topics_seen.clear()
        # Only a new SUBSCRIBE, no UNSUBSCRIBE before it: the broker sends the retained messages again on every
        # SUBSCRIBE, and without the gap between the two a retained message published meanwhile is not lost.
        for pattern, sub_id in patterns:
            self._subscribe_at_broker(pattern, sub_id)

    # ------------------------------------------------------------ subscribe
    def subscribe(self, pattern: str, callback: Callback, accept_replay: bool = False) -> None:
        """callback(topic, msg, t_recv_s). pattern may use MQTT wildcards (+, #)."""
        with self._lock:
            self._subs.append(_Subscription(pattern, callback, accept_replay))
            sub_id = self._sub_ids.get(pattern)
            if sub_id is None:
                sub_id = self._sub_ids[pattern] = self._next_sub_id
                self._next_sub_id += 1
        if self._connected.is_set():
            # Also for a pattern that is subscribed already: the new callback gets the retained messages.
            self._subscribe_at_broker(pattern, sub_id)

    def unsubscribe(self, pattern: str, callback: Callback | None = None) -> int:
        """Stop receiving a pattern. With callback, only that callback is removed; without it, every callback
        of the pattern. The broker subscription ends when no callback is left for the pattern.
        Returns how many callbacks were removed."""
        with self._lock:
            kept = [s for s in self._subs if not (s.pattern == pattern and (callback is None or s.callback == callback))]
            removed = len(self._subs) - len(kept)
            self._subs = kept
            pattern_unused = all(s.pattern != pattern for s in kept)
            if removed and pattern_unused:
                sub_id = self._sub_ids.pop(pattern)  # a copy still on its way for it is dropped
                # The identifier is not used again, so its repeat lists go too.
                self._seen = {slot: keys for slot, keys in self._seen.items() if slot[0] != sub_id}
        if removed and pattern_unused and self._connected.is_set():
            self._client.unsubscribe(pattern)
        return removed

    def _on_message(self, client, userdata, m: mqtt.MQTTMessage) -> None:
        t_recv = now_s()
        topic = m.topic
        if not m.payload:  # a cleared retained topic
            return
        try:
            info = T.topic_info(topic)
        except KeyError:
            log.warning("message on unknown topic %s dropped", topic)
            self.rejected += 1
            return
        try:
            msg = bytes(m.payload) if info["payload"] == "jpeg" else json.loads(m.payload)
            if self.validate_messages:
                validate(topic, msg)
        except (ValueError, ValidationError) as e:
            log.warning("bad message on %s dropped: %s", topic, e)
            self.rejected += 1
            return
        is_replay = isinstance(msg, dict) and msg.get("writer") == "replay"
        ids = _subscription_ids(m)
        with self._lock:
            pattern_by_id = {i: p for p, i in self._sub_ids.items()}
            if ids is not None:
                # A broker may send one copy per subscription or one copy with several identifiers (MQTT 5).
                ids = tuple(i for i in ids if i in pattern_by_id)
                if not ids:
                    return  # a copy for a pattern that was unsubscribed meanwhile
            # Repeated QoS 1 deliveries are dropped per subscription: the copy for a second subscription is not a
            # repeat. Retained deliveries are never repeats; the subscriptions below decide who takes them.
            if isinstance(msg, dict) and not m.retain:
                key = (msg["writer"], msg["seq"], msg["timestamp_s"])
                fresh = [i for i in (ids if ids is not None else (None,)) if not self._is_repeat_locked(i, topic, key)]
                if not fresh:
                    return
                if ids is not None:
                    ids = tuple(fresh)
            # None: no identifier (a broker without MQTT 5): every pattern that matches, as with MQTT 3.1.1
            patterns = {pattern_by_id[i] for i in ids} if ids is not None else None
            callbacks = []
            for s in self._subs:
                if is_replay and not s.accept_replay:
                    continue
                is_for_it = s.pattern in patterns if patterns is not None else mqtt.topic_matches_sub(s.pattern, topic)
                if not is_for_it:
                    continue
                is_new_topic = topic not in s.topics_seen
                s.topics_seen.add(topic)
                if m.retain and not is_new_topic:
                    continue  # this subscription has a message of the topic: the retained one is old for it
                callbacks.append(s.callback)
        for cb in callbacks:
            try:
                cb(topic, msg, t_recv)
            except Exception:  # a bad callback must not stop the bus thread
                log.exception("callback for %s failed", topic)

    def _is_repeat_locked(self, sub_id: int | None, topic: str, key: tuple) -> bool:
        seen = self._seen.setdefault((sub_id, topic), deque(maxlen=32))
        if key in seen:
            return True
        seen.append(key)
        return False
