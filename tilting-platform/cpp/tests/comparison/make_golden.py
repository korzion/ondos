"""Writes ../golden/bridge/python_bridge_golden.json: named scenarios with their inputs and what the Python bridge does.

The C++ test (comparison_test.cpp) replays the inputs on the C++ bridge and compares, step by step, the bytes written
to the serial port and the messages published on the bus. Run it from the repository root:

    python tilting-platform/cpp/tests/comparison/make_golden.py

The script takes the repository root from its own location (tilting-platform/cpp/tests/comparison). It does not call
PlatformBridge.start(), which starts threads: it does the steps of start() itself, and the work of the two timers of the
reader and Settings threads at every whole second of a wait. The clock is fake and fixed, so the output is the same on
every run.

Differences that are not compared (the C++ bridge does them on purpose, see board_link.h):
- an e_stop written to an open port that then fails without a report: Python trusts write(), C++ sends it again.
  A scenario that sends an e_stop on an open port and loses the port later has a PlatformState with is_e_stop = true
  at least 250 ms after the e_stop.
- the Python spec has "step": null for a switch; the C++ struct leaves step out (both are allowed, IF-07). The null
  steps are removed from the expected data below.
"""
import json
import sys
from pathlib import Path

REPOSITORY_ROOT = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(REPOSITORY_ROOT))
sys.path.insert(0, str(REPOSITORY_ROOT / "tilting-platform"))

import serial  # noqa: E402
from bridge import platform_bridge  # noqa: E402
from bridge.platform_bridge import PlatformBridge  # noqa: E402
from shared import topics  # noqa: E402
from shared.protocol.framing import frame  # noqa: E402
from shared.protocol.packets import pack  # noqa: E402

GOLDEN_FILE = Path(__file__).parents[1] / "golden" / "bridge" / "python_bridge_golden.json"
START_TIME_S = 1797256800.0  # fakes::kStartTimeS of shared/cpp, the clock of the C++ test
PORT_NAME = "COM5"
SECOND_MS = 1000
PUBLISHED_BY_THE_BRIDGE = (topics.PLATFORM_STATE, topics.GLOVE_STATE,
                           topics.variables_spec("platform"), topics.variables_spec("glove"))


class FakePort:
    def __init__(self, world, name):
        self.world, self.port = world, name
        self.is_failed = False

    def write(self, data):
        if self.is_failed:
            raise serial.SerialException("device disconnected")
        self.world.written += data

    def close(self):
        pass


class World:
    """The fake port, the fake bus and the fake clock around one Python bridge."""

    def __init__(self):
        self.written = bytearray()
        self.published = []
        self.can_open = True
        self.is_port_lost = False
        self.elapsed_ms = 0
        self.now_s = START_TIME_S
        self.next_seq = {}
        self.port = None
        platform_bridge.serial.serial_for_url = self.open_port
        platform_bridge.now_s = lambda: self.now_s
        self.bridge = None

    # the Bus
    def subscribe(self, topic, callback):
        pass

    def publish(self, topic, fields):
        self.published.append((topic, fields))

    def open_port(self, url, **kwargs):
        if not self.can_open:
            raise serial.SerialException(f"could not open port {url}")
        self.port = FakePort(self, url)
        return self.port

    # the steps
    def start(self):
        self.bridge = PlatformBridge(platform_bridge.open_serial_port(PORT_NAME), self)
        self.bridge.mqtt_handler.subscribe_topics()
        self.bridge.send_settings()
        self.bridge.publish_spec("platform")
        self.bridge.publish_spec("glove")

    def bus_message(self, topic, writer, fields, age_ms):
        self.next_seq[(topic, writer)] = self.next_seq.get((topic, writer), -1) + 1
        message = {**fields, "timestamp_s": self.now_s - age_ms / 1000.0, "seq": self.next_seq[(topic, writer)],
                   "version": 1, "writer": writer}
        if writer != "replay":  # Bus.subscribe drops replay messages (accept_replay=False)
            self.bridge.handle_mqtt_message(topic, message)

    def serial_bytes(self, data):
        assert not self.is_port_lost, "bytes for a port that is lost"
        for payload in self.bridge.frame_reader.feed(data):
            try:
                self.bridge.handle_serial_message(payload)
            except Exception:  # as _read_loop: one bad packet does not end the loop
                pass

    def lose_port(self):
        assert self.elapsed_ms % SECOND_MS == 0, "a port is lost at a whole second, so both bridges retry together"
        self.port.is_failed = True
        self.bridge.failed_port = self.port
        self.is_port_lost = True

    def wait(self, ms):
        end_ms = self.elapsed_ms + ms
        while (self.elapsed_ms // SECOND_MS + 1) * SECOND_MS <= end_ms:
            self.elapsed_ms = (self.elapsed_ms // SECOND_MS + 1) * SECOND_MS
            self.now_s = START_TIME_S + self.elapsed_ms / 1000.0
            self.one_second()
        self.elapsed_ms = end_ms
        self.now_s = START_TIME_S + self.elapsed_ms / 1000.0

    def one_second(self):
        """What the Settings resend thread and the reconnect of the reader thread do once a second."""
        self.bridge.send_settings()
        if self.is_port_lost and self.bridge.reopen_serial_port():
            self.is_port_lost = False


def run_step(world, step):
    operation = step["op"]
    if operation == "start":
        world.start()
    elif operation == "bus":
        world.bus_message(step["topic"], step["writer"], step["fields"], step["age_ms"])
    elif operation == "serial":
        world.serial_bytes(bytes.fromhex(step["hex"]))
    elif operation == "port_lost":
        world.lose_port()
    elif operation == "port_can_open":
        world.can_open = step["value"]
    elif operation == "wait":
        world.wait(step["ms"])
    else:
        raise ValueError(f"unknown step {step}")


def without_null_steps(topic, fields):
    if topic.endswith("/variables_spec"):
        for variable in fields["variables"]:
            if variable["step"] is None:
                del variable["step"]
    return fields


def run_scenario(steps):
    world = World()
    result = []
    for step in steps:
        run_step(world, step)
        published = [{"topic": topic, "fields": without_null_steps(topic, fields)} for topic, fields in world.published]
        assert all(item["topic"] in PUBLISHED_BY_THE_BRIDGE for item in published)
        result.append({"in": step, "out": {"serial": world.written.hex(), "bus": published}})
        world.written.clear()
        world.published.clear()
    return result


# ---- inputs

def start():
    return {"op": "start"}


def wait(ms):
    return {"op": "wait", "ms": ms}


def port_lost():
    return {"op": "port_lost"}


def port_can_open(value):
    return {"op": "port_can_open", "value": value}


def bus(topic, writer, fields, age_ms=0):
    return {"op": "bus", "topic": topic, "writer": writer, "fields": fields, "age_ms": age_ms}


def game_state(state, mode, maze_id="m1", age_ms=0, writer="game_manager"):
    fields = {"state": state, "mode": mode, "game_id": None, "maze_id": maze_id, "elapsed_s": 0.0, "cell": None,
              "distance_to_exit_cells": None, "progress_pct": 0.0, "result": "none"}
    return bus(topics.GAME_STATE, writer, fields, age_ms)


def ai_target(x_deg, y_deg, maze_id="m1", writer="auto_controller"):
    fields = {"target_tilt_x_deg": x_deg, "target_tilt_y_deg": y_deg, "model_version": "golden", "ball_seq": 1,
              "maze_id": maze_id}
    return bus(topics.AI_TARGET_TILT, writer, fields)


def control_target(x_deg, y_deg, maze_id="m1", writer="auto_controller"):
    fields = {"target_tilt_x_deg": x_deg, "target_tilt_y_deg": y_deg, "ball_seq": 1, "maze_id": maze_id}
    return bus(topics.CONTROL_TARGET_TILT, writer, fields)


def warning(kind, intensity_pct):
    return bus(topics.GAME_WARNING, "game_manager", {"kind": kind, "intensity_pct": intensity_pct})


def command(cmd, **extra):
    fields = {"cmd": cmd, "mode": None, "file": None, "speed": None}  # the Bus wants the fields, empty if unused
    return bus(topics.CS_COMMAND, "cs_app", {**fields, **extra})


def variables(key, **values):
    return bus(topics.cs_variables(key), "cs_app", values)


def serial_bytes(data):
    return {"op": "serial", "hex": bytes(data).hex()}


def serial_packet(name, fields):
    return serial_bytes(frame(pack("serial", name, fields)))


def platform_state_payload(**changes):
    fields = {"tilt_x_deg": 1.5, "tilt_y_deg": -2.0, "applied_tilt_x_deg": 1.0, "applied_tilt_y_deg": -1.0,
              "source": "ai", "mode": "ai", "mode_button_presses": 3, "is_e_stop": False,
              "is_laptop_connected": True, "is_glove_connected": False, "fault": "none"}
    return pack("serial", "PlatformState", {**fields, **changes})


def platform_state(**changes):
    return serial_bytes(frame(platform_state_payload(**changes)))


def glove_data(**changes):
    fields = {"seq": 7, "hand_tilt_x_deg": 4.5, "hand_tilt_y_deg": -3.5, "ax_m_s2": 0.25, "ay_m_s2": -0.5,
              "az_m_s2": 9.5, "gx_deg_s": 1.0, "gy_deg_s": -1.0, "gz_deg_s": 0.125, "is_calibrated": True,
              "rssi_dbm": -61}
    return serial_packet("GloveDataFwd", {**fields, **changes})


def glove_status(battery_pct, firmware_version):
    return serial_packet("GloveStatusFwd", {"battery_pct": battery_pct, "firmware_version": firmware_version})


# ---- scenarios (waits are multiples of 250 ms, which the clock of both sides holds exactly)

STATES = ("setup", "ready", "playing", "paused", "finished", "e_stop")
MODES = ("glove", "ai", "simple")


def scenario_start_and_settings_resend():
    return [start(), wait(3000)]


def scenario_gate_ai_target():
    return [start(), ai_target(1.0, 1.0),  # no game/state yet
            game_state("playing", "ai"), ai_target(1.5, -2.0), ai_target(0.1, 0.2),
            ai_target(1.0, 1.0, maze_id="other"), control_target(1.0, 1.0),
            game_state("playing", "ai", maze_id=None), ai_target(1.0, 1.0),
            game_state("playing", "ai"), ai_target(1.0, 1.0)]


def scenario_gate_control_target():
    return [start(), game_state("playing", "simple"), control_target(-3.0, 4.0), ai_target(1.0, 1.0),
            control_target(1.0, 1.0, maze_id="other"), game_state("playing", "glove"), control_target(1.0, 1.0)]


def scenario_gate_states():
    steps = [start()]
    for state in STATES:
        steps += [game_state(state, "ai"), ai_target(2.0, 2.0)]
    return steps


def scenario_gate_age():
    return [start(),
            game_state("playing", "ai", age_ms=5000), ai_target(1.0, 1.0),  # old
            game_state("playing", "ai", age_ms=-1000), ai_target(1.0, 1.0),  # from the future
            game_state("playing", "ai", age_ms=250), ai_target(1.0, 1.0),
            game_state("playing", "ai"), wait(250), ai_target(1.0, 1.0),  # ageing without a new game/state
            wait(250), ai_target(1.0, 1.0),
            game_state("playing", "ai"), ai_target(1.0, 1.0),
            game_state("playing", "ai", age_ms=5000), ai_target(1.0, 1.0)]  # the last one counts, also when older


def scenario_gate_replay():
    return [start(), game_state("playing", "ai"), ai_target(1.0, 1.0, writer="replay"), ai_target(1.0, 1.0),
            game_state("paused", "ai", writer="replay"), ai_target(1.0, 1.0)]


def scenario_host_state_for_every_state_and_mode():
    steps = [start()]
    for state in STATES:
        steps += [game_state(state, mode) for mode in MODES]
    return steps + [game_state("playing", "glove", age_ms=5000), game_state("setup", "ai", age_ms=400)]


def scenario_warnings():
    steps = [start(), warning("not_moving", 50), game_state("playing", "glove", age_ms=5000),
             warning("not_moving", 50), game_state("playing", "glove")]
    for kind, intensity in (("not_moving", 0), ("not_moving", 0.5), ("away_from_exit", 1.5), ("not_moving", 2.5),
                            ("away_from_exit", 49.5), ("not_moving", 50), ("away_from_exit", 50.5),
                            ("not_moving", 99.5), ("away_from_exit", 100), ("not_moving", 33.3)):
        steps.append(warning(kind, intensity))
    return steps + [game_state("paused", "glove"), warning("not_moving", 60),
                    game_state("playing", "ai"), warning("not_moving", 60),
                    game_state("playing", "simple"), warning("not_moving", 60),
                    game_state("playing", "glove"), wait(500), warning("not_moving", 60)]


def scenario_commands():
    return [start(), command("e_stop"), command("clear_e_stop"), command("calibrate_glove"),
            command("start"), command("pause"), command("resume"), command("stop"), command("new_game"),
            command("set_mode", mode="ai"), command("read_maze"), command("calibrate_camera"),
            command("replay", file="recording.jsonl", speed=1), command("replay_pause"), command("replay_resume"),
            command("replay_stop")]


def scenario_variables_clamps_and_types():
    return [start(),
            variables("platform", max_tilt_deg=20), variables("platform", max_tilt_deg=-5),
            variables("platform", max_tilt_deg=9), variables("platform", max_tilt_deg=9.1),
            variables("platform", max_tilt_deg=True), variables("platform", max_tilt_deg="12"),
            variables("platform", max_tilt_speed_deg_s=5), variables("platform", max_tilt_speed_deg_s=500),
            variables("platform", max_tilt_speed_deg_s=1e300), variables("platform", glove_gain=3.5),
            variables("platform", glove_deadzone_deg=False),
            variables("glove", vibration_intensity_pct=-3), variables("glove", vibration_intensity_pct=40.5),
            variables("glove", vibration_intensity_pct=40.0), variables("glove", vibration_intensity_pct=150),
            variables("glove", vibration_intensity_pct="40"), variables("glove", vibration_intensity_pct=True),
            variables("glove", is_vibration_enabled=False), variables("glove", is_vibration_enabled=0),
            variables("glove", is_vibration_enabled="no"), variables("glove", is_vibration_enabled=True),
            variables("glove", filter_strength=1e39), variables("glove", filter_strength=0.4),
            variables("glove", filter_strength=-1), variables("glove", filter_strength=1)]


def scenario_variables_no_change_and_several_changes():
    return [start(),
            variables("platform", max_tilt_deg=12.0), variables("glove", vibration_intensity_pct=100),
            variables("platform", max_tilt_deg=5, max_tilt_speed_deg_s=90, glove_gain=2, glove_deadzone_deg=3),
            variables("platform", max_tilt_deg=5, max_tilt_speed_deg_s=90),
            variables("platform", max_tilt_deg=4, glove_gain="loud"),
            variables("glove", is_vibration_enabled=False, vibration_intensity_pct=30, filter_strength=0.5),
            variables("glove", is_vibration_enabled=False, vibration_intensity_pct=30, filter_strength=0.5),
            wait(2000)]


def scenario_serial_platform_state():
    steps = [start(), platform_state()]
    for mode in MODES:
        steps.append(platform_state(mode=mode, source="glove"))
    for source in ("none", "glove", "ai", "simple"):
        steps.append(platform_state(source=source))
    for fault in ("none", "motor", "imu", "power", "serial", "watchdog", "calibration"):
        steps.append(platform_state(fault=fault))
    return steps + [platform_state(is_e_stop=True, is_laptop_connected=False, is_glove_connected=True),
                    platform_state(tilt_x_deg=0.1, tilt_y_deg=-12.345, applied_tilt_x_deg=0.001),
                    platform_state(mode_button_presses=0), platform_state(mode_button_presses=70000)]


def scenario_serial_glove():
    return [start(), glove_data(), glove_status(80, 3), glove_data(seq=8), glove_status(75, 4),
            glove_data(seq=9, is_calibrated=False, rssi_dbm=-90), glove_status(0, 0), glove_data(seq=65535)]


def scenario_serial_bad_input():
    good = frame(platform_state_payload())
    unknown_code = bytearray(platform_state_payload())
    unknown_code[-1] = 42  # the fault code
    broken_crc = bytearray(good)
    broken_crc[3] ^= 0x01
    return [start(),
            serial_bytes(frame(bytes([99, 1, 2]))),  # unknown type
            serial_bytes(frame(bytes([20, 1, 2, 3]))),  # PlatformState of the wrong size
            serial_bytes(frame(bytes(unknown_code))),
            serial_bytes(frame(bytes([30, 2, 0]))),  # a valid packet that the bridge sends, never reads
            serial_bytes(frame(b"")), serial_bytes(broken_crc),
            serial_bytes(good[:5]), serial_bytes(good[5:]),  # a frame split over two reads
            serial_bytes(good + good),  # two frames in one read
            serial_bytes(b"\x00\x00\x00"), serial_bytes(b"boot text\x00" + good),
            serial_bytes(bytes(broken_crc) + good)]


def scenario_e_stop_while_the_port_is_lost():
    return [start(), wait(1000), port_lost(), command("e_stop"), command("clear_e_stop"),
            variables("platform", max_tilt_deg=8), wait(1000),  # reopened: 0x00, e_stop, Settings
            wait(250), platform_state(is_e_stop=True), wait(750),  # the board reported it
            port_lost(), wait(1000)]  # reopened again: no e_stop


def scenario_e_stop_on_an_open_port():
    return [start(), command("e_stop"), wait(250), platform_state(is_e_stop=True), wait(750),
            port_lost(), wait(2000)]


def scenario_clear_e_stop_while_the_port_is_lost():
    return [start(), wait(1000), port_lost(), command("clear_e_stop"), command("calibrate_glove"), wait(1000),
            command("calibrate_glove")]


def scenario_reconnect_retries_and_the_saved_e_stop():
    return [start(), wait(1000), port_lost(), port_can_open(False), command("e_stop"), wait(3000),
            port_can_open(True), wait(1000), wait(250), platform_state(is_e_stop=True), wait(750)]


def scenario_half_frame_across_a_reconnect():
    half = frame(platform_state_payload())
    return [start(), wait(1000), serial_bytes(half[:6]), port_lost(), wait(1000), serial_bytes(half[6:]),
            platform_state()]


def scenario_settings_after_changes_across_a_reconnect():
    return [start(), variables("glove", vibration_intensity_pct=40), wait(1000), port_lost(),
            variables("platform", max_tilt_deg=7), wait(1000), wait(2000)]


SCENARIOS = {name[len("scenario_"):]: function for name, function in sorted(globals().items())
             if name.startswith("scenario_")}


def write_golden(scenarios):
    lines = ['{', '"generated_by": "make_golden.py, from the Python platform bridge; do not edit",', '"scenarios": [']
    for number, (name, steps) in enumerate(scenarios.items()):
        lines.append(f'{{"name": {json.dumps(name)}, "steps": [')
        for index, step in enumerate(steps):
            lines.append(json.dumps(step, sort_keys=True) + ("," if index < len(steps) - 1 else ""))
        lines.append("]}" + ("," if number < len(scenarios) - 1 else ""))
    lines += [']', '}']
    GOLDEN_FILE.write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")


if __name__ == "__main__":
    write_golden({name: run_scenario(function()) for name, function in SCENARIOS.items()})
    print(f"wrote {GOLDEN_FILE}")
