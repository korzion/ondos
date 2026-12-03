"""Bus narrator: one readable line for each thing that happens on the bus, for the Dec 4 demo (E.9).

mosquitto_sub cannot show the demo step by step: game/state comes 10 times a second and platform/state 50 times, so
the one line that matters (ready -> playing) scrolls away. This tool prints a line only when something changes:

    18:02:11.204       APP -> cs/command                  start
    18:02:11.231        GM -> game/state                  ready -> playing | mode simple | game 20261203-180211

Every command, variable change and warning is printed. game/state, vision/edit_state, platform/state, the variable
specs and sys/online are printed only when their fields change. Each writer is followed on its own, so the
messages of a replay (writer "replay", labelled REPLAY) never hide or repeat the live ones. A message that does not
pass its schema is printed with the reason.

It only listens. It publishes nothing, not even sys/online, so it never stands in for a program: that is why it
uses paho directly instead of shared.bus.Bus, which announces itself as one of the programs.

From the repository root, with the venv active and the broker running:

    python control-station/tools/bus_narrator.py [--host HOST] [--port PORT]

Stop with Ctrl+C.
"""
from __future__ import annotations

import argparse
import json
import sys
from datetime import datetime
from pathlib import Path
from typing import Callable

REPO_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO_ROOT))  # so `import shared` works when started from any folder

import paho.mqtt.client as mqtt  # noqa: E402

from shared import topics as T  # noqa: E402
from shared.interfaces import ValidationError, validate  # noqa: E402

WRITER_LABELS = {"cs_app": "APP", "game_manager": "GM", "vision": "VISION", "bridge": "BRIDGE",
                 "auto_controller": "AUTO", "recorder": "RECORDER", "replay": "REPLAY"}
ENVELOPE_FIELDS = ("timestamp_s", "seq", "version", "writer")
COMMAND_OPTIONS = ("mode", "file", "speed")  # cs/command fields that are null unless the command uses them
GAME_STATE_DETAILS = ("mode", "game_id", "maze_id", "result")
NO_VALUE = "-"
TOPIC_WIDTH = len("sys/online/auto_controller")  # the longest followed topic, so the texts line up
CONNECT_TIMEOUT_S = 10

Summary = Callable[[dict], str]


class BusNarrator:
    """Turns bus messages into lines. Knows nothing of MQTT, so it is tested without a broker."""

    def __init__(self) -> None:
        self._last: dict[tuple[str, str], object] = {}  # (topic, writer) -> what was printed last
        self._every: dict[str, Callable[[str, dict], str]] = {
            T.CS_COMMAND: _command_text,
            T.GAME_WARNING: _warning_text,
            T.VISION_MAZE: _maze_text,
            **{T.cs_variables(key): _variables_text for key in T.CONFIG_KEY_VALUES},
        }
        self._on_change: dict[str, Summary] = {
            T.VISION_EDIT_STATE: _edit_state_summary,
            T.PLATFORM_STATE: _platform_summary,
        }
        self._specs = {T.variables_spec(key): key for key in T.CONFIG_KEY_VALUES}
        self._online = {T.sys_online(program): program for program in T.WRITER_VALUES}

    def topics(self) -> list[str]:
        """Every topic the narrator follows."""
        return [*self._every, T.GAME_STATE, *self._on_change, *self._specs, *self._online]

    def line(self, topic: str, payload: bytes, is_retained: bool = False, clock: datetime | None = None) -> str | None:
        """The line for one received message, or None when nothing new happened."""
        try:
            msg = json.loads(payload)
            validate(topic, msg)
        except (ValueError, ValidationError) as error:
            return _format(clock, "!!", topic, f"bad message: {_first_line(error)}")
        writer = self._online.get(topic) or msg["writer"]
        text = self._text(topic, writer, msg)
        if text is None:
            return None
        return _format(clock, WRITER_LABELS[writer], topic, text + (" (retained)" if is_retained else ""))

    def _text(self, topic: str, writer: str, msg: object) -> str | None:
        if topic in self._every:
            return self._every[topic](topic, msg)
        if topic == T.GAME_STATE:
            return self._game_state_text(writer, msg)
        if topic in self._on_change:
            return self._changed(topic, writer, self._on_change[topic](msg))
        if topic in self._specs:
            return self._spec_text(topic, writer, msg)
        return self._changed(topic, writer, "online" if msg else "OFFLINE")

    def _changed(self, topic: str, writer: str, summary: str) -> str | None:
        """summary when it differs from the last one printed for this topic and writer, else None."""
        key = (topic, writer)
        if self._last.get(key) == summary:
            return None
        self._last[key] = summary
        return summary

    def _game_state_text(self, writer: str, msg: dict) -> str | None:
        key = (T.GAME_STATE, writer)
        previous = self._last.get(key)
        current = {field: msg[field] for field in ("state", *GAME_STATE_DETAILS)}
        if current == previous:
            return None
        self._last[key] = current
        state = msg["state"] if previous is None or previous["state"] == msg["state"] \
            else f"{previous['state']} -> {msg['state']}"
        details = [f"{name.replace('_id', '')} {msg[name] or NO_VALUE}" for name in GAME_STATE_DETAILS
                   if name != "result" or msg["result"] != "none"]
        return " | ".join([state, *details])

    def _spec_text(self, topic: str, writer: str, msg: dict) -> str | None:
        """The values that changed since the last spec of this key (all of them the first time)."""
        key = (topic, writer)
        values = {variable["name"]: variable["value"] for variable in msg["variables"]}
        previous = self._last.get(key)
        self._last[key] = values
        if previous is None:
            return f"{len(values)} variables: " + _pairs(values)
        changed = {name: value for name, value in values.items() if previous.get(name) != value}
        return f"now in use: {_pairs(changed)}" if changed else None


def _command_text(topic: str, msg: dict) -> str:
    options = [f"{name} {msg[name]}" for name in COMMAND_OPTIONS if msg[name] is not None]
    return " ".join([msg["cmd"], *options])


def _warning_text(topic: str, msg: dict) -> str:
    return f"WARNING {msg['kind']} ({msg['intensity_pct']:g} %)"


def _maze_text(topic: str, msg: dict) -> str:
    return f"maze {msg['maze_id']} ({msg['source']}, {msg['rows']}x{msg['cols']})"


def _variables_text(topic: str, msg: dict) -> str:
    return "set " + _pairs({name: value for name, value in msg.items() if name not in ENVELOPE_FIELDS})


def _edit_state_summary(msg: dict) -> str:
    reason = f" ({msg['reason']})" if msg["reason"] else ""
    return f"playfield {msg['state']}{reason}"


def _platform_summary(msg: dict) -> str:
    e_stop = "E-STOP ON" if msg["is_e_stop"] else "e-stop off"
    return f"{e_stop} | fault {msg['fault']} | mode {msg['mode']} | source {msg['source']}"


def _pairs(values: dict) -> str:
    return ", ".join(f"{name}={value}" for name, value in values.items())


def _first_line(error: Exception) -> str:
    return str(error).splitlines()[0]


def _format(clock: datetime | None, label: str, topic: str, text: str) -> str:
    time = (clock or datetime.now()).strftime("%H:%M:%S.%f")[:-3]
    return f"{time}  {label:>8} -> {topic:<{TOPIC_WIDTH}}  {text}"


def parse_args(argv: list[str] | None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="Print what happens on the Ondos bus, one line per change.")
    parser.add_argument("--host", default=T.BROKER_HOST, help="MQTT broker host")
    parser.add_argument("--port", type=int, default=T.BROKER_TCP_PORT, help="MQTT broker port")
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    narrator = BusNarrator()
    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=f"ondos-bus-narrator-{id(narrator):x}")

    def on_connect(client, userdata, flags, reason_code, properties) -> None:
        for topic in narrator.topics():
            client.subscribe(topic, qos=1)
        print(f"-- listening on {args.host}:{args.port} ({len(narrator.topics())} topics); Ctrl+C to stop",
              flush=True)

    def on_disconnect(client, userdata, flags, reason_code, properties) -> None:
        print("-- broker connection lost, trying again", flush=True)

    def on_message(client, userdata, message: mqtt.MQTTMessage) -> None:
        if not message.payload:  # a cleared retained topic
            return
        text = narrator.line(message.topic, message.payload, bool(message.retain))
        if text is not None:
            print(text, flush=True)

    client.on_connect, client.on_disconnect, client.on_message = on_connect, on_disconnect, on_message
    try:
        client.connect(args.host, args.port, keepalive=CONNECT_TIMEOUT_S)
    except OSError as error:
        print(f"no broker at {args.host}:{args.port} ({error}); start it with "
              "mosquitto -c shared/bus/mosquitto.conf", file=sys.stderr)
        return 1
    try:
        client.loop_forever()
    except KeyboardInterrupt:
        client.disconnect()
    return 0


if __name__ == "__main__":
    sys.exit(main())
