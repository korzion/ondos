"""Records platform/state and glove/state as the laptop receives them, for A-T4.

A plain MQTT client, not shared.bus.Bus: Bus drops a message that fails its schema, and A-T4 has to see such a
message to report it. It publishes nothing (not even sys/online), so it cannot change what it measures.

Arrival times are time.perf_counter() seconds: the gaps A-T4 measures are tens of milliseconds, finer than the
wall clock resolves on some Windows versions.
"""
import json
import threading
import time

import paho.mqtt.client as mqtt

SUBSCRIBE_TIMEOUT_S = 3.0


def reject_non_json_number(name: str) -> float:
    """json.loads accepts NaN, Infinity and -Infinity, and the schemas accept them as numbers. They are not JSON
    (Bus publishes with allow_nan=False), so such a payload is kept as bytes and the fields check reports it."""
    raise ValueError(f"{name} is not valid JSON")


class StateMonitor:
    def __init__(self, host: str, port: int, topics: tuple[str, ...], client_id: str) -> None:
        self.host, self.port, self.topics = host, port, topics
        self.lock = threading.Lock()
        self.arrivals = {topic: [] for topic in topics}  # topic -> [(perf_counter s, dict | bytes)]
        self._subscribed = threading.Event()
        self.client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=client_id)
        self.client.on_connect = self._on_connect
        self.client.on_subscribe = self._on_subscribe
        self.client.on_message = self._on_message

    def start(self) -> None:
        self.client.connect(self.host, self.port)
        self.client.loop_start()
        if not self._subscribed.wait(SUBSCRIBE_TIMEOUT_S):
            raise AssertionError(f"could not subscribe to {', '.join(self.topics)} on {self.host}:{self.port}")

    def close(self) -> None:
        self.client.disconnect()  # first, so the network loop still sends the DISCONNECT (as Bus.close does)
        self.client.loop_stop()

    def _on_connect(self, client, userdata, flags, reason_code, properties) -> None:
        client.subscribe([(topic, 0) for topic in self.topics])

    def _on_subscribe(self, client, userdata, mid, reason_codes, properties) -> None:
        self._subscribed.set()

    def _on_message(self, client, userdata, m: mqtt.MQTTMessage) -> None:
        t_recv = time.perf_counter()
        try:
            msg = json.loads(m.payload, parse_constant=reject_non_json_number)
        except ValueError:
            msg = bytes(m.payload)  # kept, so the fields check reports it
        with self.lock:
            self.arrivals[m.topic].append((t_recv, msg))

    def wait_for_first(self, topic: str, timeout_s: float) -> bool:
        end = time.perf_counter() + timeout_s
        while time.perf_counter() < end:
            with self.lock:
                if self.arrivals[topic]:
                    return True
            time.sleep(0.02)
        return False

    def record(self, duration_s: float) -> tuple[float, float]:
        """Wait duration_s and return the window (start, end) in perf_counter seconds."""
        start = time.perf_counter()
        time.sleep(duration_s)
        return start, time.perf_counter()

    def arrivals_between(self, topic: str, start: float, end: float) -> list[tuple[float, object]]:
        with self.lock:
            return [(t, msg) for t, msg in self.arrivals[topic] if start <= t <= end]
