"""Tests of E · Control Station (design document E.9).

    python run_test.py --list
    python run_test.py <TEST-ID> [--input DIR]

Inputs are in fixtures/<TEST-ID>/. Each test prints PASS or FAIL for every check;
see shared/testing/runner.py for the helpers (check, load_json, play_fixture, observe, checklist).
"""
import dataclasses
import json
import math
import os
import signal
import subprocess
import sys
import tempfile
import threading
import time
from collections.abc import Callable, Iterator
from contextlib import contextmanager
from pathlib import Path
from typing import NamedTuple

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))  # repo root, for `import shared`

from shared import topics as T  # noqa: E402
from shared.bus import Bus  # noqa: E402
from shared.interfaces import SCHEMA_DIR, ValidationError, validate, validate_file  # noqa: E402
from shared.mazes import MazeGrid, plan_route  # noqa: E402
from shared.testing import TestSuite  # noqa: E402
from shared.tools.replay import Replayer  # noqa: E402

from fixtures.game_world import GameWorld  # noqa: E402

suite = TestSuite(__file__)

MODULE_DIR = Path(__file__).resolve().parent
EXAMPLE_MESSAGES = MODULE_DIR.parent / "shared" / "interfaces" / "examples" / "messages.json"
ENVELOPE_FIELDS = ("timestamp_s", "seq", "version", "writer")  # filled in by the playback tool
MS_PER_S = 1000

# E-T1: the two fields of each plotted topic that the fixture moves (the ones PlotsTab draws).
MOVING_FIELDS = {
    T.VISION_BALL: ("x_mm", "y_mm"),
    T.PLATFORM_STATE: ("tilt_x_deg", "tilt_y_deg"),
    T.GLOVE_STATE: ("hand_tilt_x_deg", "hand_tilt_y_deg"),
    T.CONTROL_TARGET_TILT: ("target_tilt_x_deg", "target_tilt_y_deg"),
}
FIXTURE_AMPLITUDE = 20.0
FIXTURE_PERIOD_S = 8.0
NODE_STARTUP_TIMEOUT_S = 15  # tsx compiles the .ts program on first start, slow on a cold machine
RECORDER_PROGRAM = "recorder"  # program ids, as in sys/online/<program> (IF-03)
GAME_MANAGER_PROGRAM = "game_manager"


def clear_retained(t, topic: str) -> None:
    """Remove a retained message from the test broker, so a stale value cannot be mistaken for a fresh one."""
    import paho.mqtt.client as mqtt
    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=f"ondos-test-clear-{id(t):x}")
    client.connect(t.host, t.port)
    client.loop_start()
    try:
        client.publish(topic, b"", qos=1, retain=True).wait_for_publish(2)
    finally:
        client.loop_stop()
        client.disconnect()


def start_recorder(t, recording_folder: Path) -> subprocess.Popen:
    """Start Recorder against the test broker and wait until it reports online."""
    return start_node_program(t, RECORDER_PROGRAM, MODULE_DIR / "recorder.ts", recording_folder)


def start_game_manager(t, output=subprocess.PIPE) -> subprocess.Popen:
    """Start GameManager against the test broker and wait until it reports online."""
    return start_node_program(t, GAME_MANAGER_PROGRAM, MODULE_DIR / "game-manager" / "main.ts", MODULE_DIR, output)


def start_node_program(t, program: str, script: Path, cwd: Path, output=subprocess.PIPE) -> subprocess.Popen:
    """Start one of E's background programs with tsx and wait until sys/online/<program> is true.
    A program that logs a lot needs a file as output: a full pipe that nobody reads blocks it."""
    t.require_broker()
    # A retained `true` left by an earlier run would make the wait below return before this program is online.
    clear_retained(t, T.sys_online(program))
    process = subprocess.Popen(
        ["node", str(MODULE_DIR.parent / "node_modules" / "tsx" / "dist" / "cli.mjs"),
         str(script), f"mqtt://{t.host}:{t.port}"],
        cwd=cwd,
        stdout=output,
        stderr=subprocess.STDOUT,
        text=True,
        # Own process group, so stop_node_program() reaches the node child that tsx starts.
        creationflags=subprocess.CREATE_NEW_PROCESS_GROUP if os.name == "nt" else 0,
        start_new_session=os.name != "nt",
    )
    online = wait_for_online(t, program, process, NODE_STARTUP_TIMEOUT_S)
    if online is True:
        time.sleep(0.5)
        return process
    if online is None:
        output = process.stdout.read() if process.stdout else ""
        raise AssertionError(f"{program} exited during startup: {output}")
    output = stop_node_program(process)
    raise AssertionError(f"{program} did not come online: {output}")


def wait_for_online(t, program: str, process: subprocess.Popen, timeout_s: float) -> bool | None:
    """Wait with one subscriber until sys/online/<program> is true.
    Returns True when online, None if the process exited first, False on timeout."""
    import paho.mqtt.client as mqtt
    online = threading.Event()

    def on_connect(client, *args):
        client.subscribe(T.sys_online(program), qos=1)

    def on_message(client, userdata, message):
        if message.payload == b"true":
            online.set()

    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=f"ondos-test-wait-{program}-{id(t):x}")
    client.on_connect, client.on_message = on_connect, on_message
    client.connect(t.host, t.port)
    client.loop_start()
    try:
        deadline = time.monotonic() + timeout_s
        while time.monotonic() < deadline:
            if online.wait(0.1):
                return True
            if process.poll() is not None:
                return None
        return online.is_set()
    finally:
        client.loop_stop()
        client.disconnect()


def fixture_game_ids(t, name: str) -> list[str]:
    """The game_ids of the game/state messages of a fixture, in order of first appearance."""
    return list(dict.fromkeys(
        line["msg"]["game_id"] for line in t.load_jsonl(name)
        if line["topic"] == T.GAME_STATE and line["msg"].get("game_id")))


def kill_process_tree(process: subprocess.Popen) -> None:
    """Kill the tsx launcher and the node child it runs the program in."""
    if os.name == "nt":
        # process.kill() would end only the launcher; /T also ends the child holding the MQTT connection.
        subprocess.run(["taskkill", "/T", "/F", "/PID", str(process.pid)],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False)
    else:
        os.killpg(process.pid, signal.SIGKILL)


def stop_node_program(process: subprocess.Popen) -> str:
    """Stop a program from start_node_program() without leaving its MQTT client running after a test.
    Returns what it printed."""
    if process.poll() is None:
        if os.name == "nt":
            process.send_signal(signal.CTRL_BREAK_EVENT)
        else:
            os.killpg(process.pid, signal.SIGTERM)
    try:
        output, _ = process.communicate(timeout=2)
    except subprocess.TimeoutExpired:
        kill_process_tree(process)
        output, _ = process.communicate(timeout=3)
    return output


def report_log_on_failure(t, program: str, output: str) -> None:
    """On a failed test, write the program's output to the temp folder and print only its path:
    the FAIL lines already say what differs, and a long log would hide them."""
    if all(check.ok for check in t.checks):
        return
    log_path = Path(tempfile.gettempdir()) / f"ondos-{t.test_id}-{program}.log"
    log_path.write_text(output, encoding="utf-8")
    print(f"{program} log: {log_path}")


def wait_for_file(path: Path, timeout_s: float = 3) -> bool:
    """Wait until Recorder has created a non-empty JSONL file."""
    deadline = time.monotonic() + timeout_s
    while time.monotonic() < deadline:
        if path.is_file() and path.stat().st_size > 0:
            return True
        time.sleep(0.05)
    return path.is_file() and path.stat().st_size > 0


def recording_rows(path: Path) -> list[dict]:
    return [json.loads(line) for line in path.read_text(encoding="utf-8").splitlines() if line]


def is_valid_recording(rows: list[dict]) -> bool:
    if not rows:
        return False
    try:
        validate_file("recording_header", rows[0])
        for row in rows[1:]:
            validate_file("recording_line", row)
            validate(row["topic"], row["msg"])
    except (ValidationError, KeyError, TypeError):
        return False
    return True


def example_payload(topic: str) -> dict:
    """The valid example message of a topic, without the envelope the playback tool adds."""
    examples = json.loads(EXAMPLE_MESSAGES.read_text(encoding="utf-8"))["examples"]
    msg = next(e["msg"] for e in examples if e["topic"] == topic)
    return {k: v for k, v in msg.items() if k not in ENVELOPE_FIELDS}


def e_t1_fixture_lines(params: dict) -> list[dict]:
    """Fixture lines for the playback tool: every plotted topic moves on a slow circle."""
    lines = []
    for topic, rate_hz in params["publish_rates_hz"].items():
        x_field, y_field = MOVING_FIELDS[topic]
        payload = example_payload(topic)
        for i in range(int(params["play_duration_s"] * rate_hz)):
            t_s = i / rate_hz  # one message every 1 / rate_hz seconds
            # x follows sin and y follows cos of the same phase, so the point runs on a circle and both
            # plotted lines keep moving. One turn takes FIXTURE_PERIOD_S.
            phase = 2 * math.pi * t_s / FIXTURE_PERIOD_S
            msg = {**payload, x_field: FIXTURE_AMPLITUDE * math.sin(phase), y_field: FIXTURE_AMPLITUDE * math.cos(phase)}
            lines.append({"t_s": t_s, "topic": topic, "msg": msg})
    return lines


def play_e_t1_fixture(t, params: dict) -> tuple[float, float]:
    """Play the generated game on the broker. Returns the wall-clock start and end (epoch s)."""
    from shared.tools.replay import play_fixture  # needs paho, so not imported for `--list`

    t.require_broker()
    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder) / "input.jsonl"
        path.write_text("\n".join(json.dumps(line) for line in e_t1_fixture_lines(params)), encoding="utf-8")
        start_s = time.time()
        play_fixture(path, t.host, t.port)
    return start_s, time.time()


def read_test_log(path: Path, env_name: str) -> list[dict]:
    """A JSONL log the app writes for a test (E-T1 draw log, E-T6 health log)."""
    if not path.exists():
        raise FileNotFoundError(f"log {path} not found: was the app started with {env_name}?")
    lines = [line for line in path.read_text(encoding="utf-8").splitlines() if line.strip()]
    log = []
    for number, line in enumerate(lines, 1):
        try:
            log.append(json.loads(line))
        except json.JSONDecodeError:
            # The app may still be writing the last line while the test reads. Any other broken line is an error.
            if number < len(lines):
                raise
    return log


def check_plot_draws(t, topic: str, draws: list[dict], start_s: float, params: dict) -> None:
    """The E-R1 checks of one plot: draw rate, longest gap, axis width and data span."""
    if not t.check(f"{topic}: plot was redrawn", len(draws) >= 2, f"{len(draws)} draws"):
        return
    times_s = [d["t_s"] for d in draws]
    # N draws leave N - 1 intervals between the first and the last one.
    rate_hz = (len(draws) - 1) / (times_s[-1] - times_s[0])
    # zip(times_s, times_s[1:]) pairs every draw with the next one, so b - a is one gap.
    gap_ms = max(b - a for a, b in zip(times_s, times_s[1:])) * MS_PER_S
    wanted_hz = params["expected_plot_rate_hz"]
    t.check(f"{topic}: mean draw rate", abs(rate_hz - wanted_hz) <= params["plot_rate_tolerance_hz"],
            f"{rate_hz:.1f} Hz, wanted {wanted_hz} ± {params['plot_rate_tolerance_hz']}")
    t.check(f"{topic}: longest gap between draws", gap_ms <= params["max_draw_gap_ms"],
            f"{gap_ms:.0f} ms, at most {params['max_draw_gap_ms']}")

    # The window is full only after plot_window_s of the game; before that it holds less data than the axis shows.
    settled = [d for d in draws if d["t_s"] >= start_s + params["plot_window_s"]]
    if not t.check(f"{topic}: plot still drawn after the first {params['plot_window_s']} s", bool(settled)):
        return
    width_error_s = max(abs(d["x_max_s"] - d["x_min_s"] - params["plot_window_s"]) for d in settled)
    span_s = min(d["x_max_s"] - d["oldest_s"] for d in settled)
    t.check(f"{topic}: time axis width", width_error_s <= params["plot_window_tolerance_s"],
            f"off by {width_error_s:.3f} s, allowed {params['plot_window_tolerance_s']}")
    t.check(f"{topic}: data covers the window", span_s >= params["min_data_span_s"],
            f"{span_s:.1f} s of data, at least {params['min_data_span_s']}")


@suite.test("E-T1", "Plot rate", requirement="E-R1")
def e_t1(t):
    params = t.load_json("params.json")
    log_path = MODULE_DIR / params["draw_log_path"]
    t.checklist([f"App started with ONDOS_DRAW_LOG={log_path} and the Plots tab is open, window visible"])
    if not all(c.ok for c in t.checks):
        return
    start_s, end_s = play_e_t1_fixture(t, params)
    log = read_test_log(log_path, "ONDOS_DRAW_LOG")
    for topic in params["publish_rates_hz"]:
        # Draws with no samples (the empty chart built when the tab opens) are not updates.
        draws = [d for d in log if d["plot"] == topic and d["points"] > 0 and start_s <= d["t_s"] <= end_s]
        check_plot_draws(t, topic, draws, start_s, params)


# E-T2: the "Allowed in" column of the IF-07 cs/command table, for every command with a button on the Start tab or in
# the top bar. Typed in from the design document, not taken from the app, so the app is not checked against itself.
# The replay commands have their own controls and are not part of E-T2.
IF07_ALLOWED_IN = {
    "start": ("ready",),
    "pause": ("playing",),
    "resume": ("paused",),
    "stop": ("playing", "paused"),
    "new_game": ("finished",),
    "set_mode": ("setup", "ready"),
    "e_stop": T.STATE_VALUES,  # "any"; IF-07: E-stop is always enabled
    "clear_e_stop": ("e_stop",),
    "read_maze": ("setup", "ready", "paused"),
    "calibrate_camera": ("setup", "ready"),
    "calibrate_glove": ("setup", "ready", "paused"),
}
NO_GAME_MANAGER_ENABLED = {"e_stop"}  # E.8 "GameManager stops": game buttons disabled, E-stop stays enabled
UI_LOG_ENV = "ONDOS_UI_LOG"  # src/common/uiLog.ts
UI_LOG_PANELS = ("start_tab", "top_bar")  # every part of the window that logs its buttons
STEP_CHECK_MARGIN_S = 0.1  # the buttons of a step are read this long before the next step starts
LOG_POLL_INTERVAL_S = 0.1  # how often the UI log is read again while waiting for a change
STEP_ACTIONS = ("play", "command", "set", "reset", "stop_stream", "start_stream")  # fixtures/E-T2/README.md
COMMAND_ARGS = ("mode", "file", "speed")  # the other cs/command fields (IF-07); a command step may give them


def maze_from_message(msg: dict) -> MazeGrid:
    """vision/maze as a MazeGrid, so the shared route function can plan on it (IF-04)."""
    fields = {field.name: msg[field.name] for field in dataclasses.fields(MazeGrid)}
    fields["walls"] = tuple(tuple(row) for row in msg["walls"])
    fields["start_cell"] = None if msg["start_cell"] is None else (msg["start_cell"]["row"], msg["start_cell"]["col"])
    fields["exit_cell"] = (msg["exit_cell"]["row"], msg["exit_cell"]["col"])
    return MazeGrid(**fields)


def e_t2_maze_fields(t, maze_file: str) -> dict[str, dict]:
    """The stream fields that depend on the maze: the ball lies in the centre of the start cell, and the route is the
    one the shared route function gives for it, so an edited maze needs no other change."""
    messages = {line["topic"]: line["msg"] for line in t.load_jsonl(maze_file)}
    maze = maze_from_message(messages[T.VISION_MAZE])
    if maze.start_cell is None:
        raise ValueError(f"{maze_file}: the maze needs a start_cell, the ball is placed there")
    x_mm, y_mm = maze.cell_centre_mm(*maze.start_cell)
    route = plan_route(maze, messages[T.PLAN_DISTANCE_MAP]["steps"], x_mm, y_mm)
    ball_cell = None if route.ball_cell is None else {"row": route.ball_cell[0], "col": route.ball_cell[1]}
    return {
        T.VISION_BALL: {"x_mm": x_mm, "y_mm": y_mm, "meas_x_mm": x_mm, "meas_y_mm": y_mm},
        T.PLAN_ROUTE: {"maze_id": maze.maze_id, "status": route.status, "ball_cell": ball_cell,
                       "target_points_mm": [list(point) for point in route.target_points_mm],
                       "distance_to_exit_cells": route.distance_to_exit_cells},
        T.VISION_EDIT_STATE: {"maze_id": maze.maze_id},
    }


def e_t2_streams(t) -> dict[str, dict]:
    """The streams of telemetry.json, by topic, with the maze fields filled in from maze.jsonl."""
    maze_fields = e_t2_maze_fields(t, "maze.jsonl")
    streams = {}
    for stream in t.load_json("telemetry.json")["streams"]:
        msg = {**stream["msg"], **maze_fields.get(stream["topic"], {})}
        streams[stream["topic"]] = {"rate_hz": stream["rate_hz"], "msg": msg}
    return streams


def stream_lines(streams: dict[str, dict], current: dict[str, dict], running: set[str],
                 start_s: float, end_s: float) -> list[dict]:
    """The messages of every running stream from start_s to end_s, each stream at its own rate."""
    lines = []
    for topic in running:
        rate_hz = streams[topic]["rate_hz"]
        # Message n of a stream is sent at n / rate_hz, so the streams keep their rate across step boundaries.
        for n in range(math.ceil(start_s * rate_hz), math.ceil(end_s * rate_hz)):
            lines.append({"t_s": n / rate_hz, "topic": topic, "msg": current[topic]})
    return lines


def run_step(t, step: dict, at_s: float, streams: dict[str, dict], current: dict[str, dict],
             running: set[str]) -> list[dict]:
    """Applies one step of steps.json at at_s: changes the streams it names, and returns the messages it sends."""
    actions = [key for key in step if key in STEP_ACTIONS]
    extra = [key for key in step if key not in STEP_ACTIONS and not (key in COMMAND_ARGS and "command" in step)]
    if len(actions) != 1 or extra:
        raise ValueError(f"steps.json: a step has exactly one of {', '.join(STEP_ACTIONS)}, got {step}")
    action, value = actions[0], step[actions[0]]
    if action == "play":
        return [{**line, "t_s": at_s + line["t_s"]} for line in t.load_jsonl(value)]
    if action == "command":
        msg = {"cmd": value, **{arg: step.get(arg) for arg in COMMAND_ARGS}}
        return [{"t_s": at_s, "topic": T.CS_COMMAND, "msg": msg}]
    for topic in (value if action == "set" else [value]):
        if topic not in streams:
            raise ValueError(f"steps.json: {step} names {topic}, which is not a stream in telemetry.json")
    if action == "set":
        for topic, fields in value.items():
            current[topic] = {**current[topic], **fields}
    elif action == "reset":
        current[value] = streams[value]["msg"]
    elif action == "stop_stream":
        running.discard(value)
    elif action == "start_stream":
        running.add(value)
    else:
        raise ValueError(f"steps.json: unknown step {step}")
    return []


def e_t2_timeline(t, streams: dict[str, dict], steps: list[dict], step_s: float) -> tuple[list[dict], list[dict]]:
    """The fixture lines of the whole run, and one interval per step (the time before the first step is interval 0).
    An interval says when it starts and ends on the fixture clock and whether the route was valid during it."""
    current = {topic: stream["msg"] for topic, stream in streams.items()}
    running = set(streams)
    lines, intervals = [], []
    for i in range(len(steps) + 1):
        start_s, end_s = i * step_s, (i + 1) * step_s
        if i > 0:
            lines += run_step(t, steps[i - 1], start_s, streams, current, running)
        lines += stream_lines(streams, current, running, start_s, end_s)
        # ASSUMPTION: the design document gives the app no age limit for plan/route (only GameManager's 300 ms,
        # IF-04), so Resume follows only the status of the last route the app got, also when the route stream
        # stops (rule 9, recorded in #89).
        is_route_valid = current.get(T.PLAN_ROUTE, {}).get("status") == "valid"
        intervals.append({"start_s": start_s, "end_s": end_s, "is_route_valid": is_route_valid})
    return sorted(lines, key=lambda line: line["t_s"]), intervals


def invalid_fixture_messages(lines: list[dict]) -> list[str]:
    """Every distinct message of the run checked against its topic schema, so a bad edit is reported before playing."""
    problems, seen = [], set()
    for line in lines:
        key = (line["topic"], json.dumps(line["msg"], sort_keys=True))
        if key in seen:
            continue
        seen.add(key)
        envelope = {"timestamp_s": time.time(), "seq": 0, "version": 1, "writer": T.topic_info(line["topic"])["writer"]}
        try:
            validate(line["topic"], {**envelope, **line["msg"]})
        except ValidationError as error:
            problems.append(str(error))
    return problems


def play_and_watch(t, lines: list[dict], duration_s: float, patterns: list[str]) -> tuple[float, list]:
    """Play the fixture lines while recording the messages on patterns.
    Returns the wall-clock time of fixture time 0 and the messages received (topic, msg, wall-clock time)."""
    from shared.tools.replay import play_fixture  # needs paho, so not imported for `--list`

    started_s = []
    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder) / "input.jsonl"
        path.write_text("\n".join(json.dumps(line) for line in lines), encoding="utf-8")
        player = threading.Thread(target=play_fixture, args=(path, t.host, t.port), daemon=True)

        def start() -> None:
            started_s.append(time.time())
            player.start()

        received = t.observe(patterns, duration_s, start=start)
        player.join()
    return started_s[0], received


def state_at(states: list[tuple[float, str]], moment_s: float) -> tuple[str | None, float | None]:
    """The game state at moment_s and the wall-clock time it began, from the game/state messages received."""
    state, since_s = None, None
    for received_s, next_state in states:
        if received_s > moment_s:
            break
        if next_state != state:
            state, since_s = next_state, received_s
    return state, since_s


def enabled_at(log: list[dict], moment_s: float) -> set[str] | None:
    """The commands whose button the app showed enabled at moment_s: the latest UI log line of every panel together.
    None while some panel has not logged yet."""
    latest = {}
    for line in log:
        if line.get("kind") == "buttons" and line["t_s"] <= moment_s:
            latest[line["panel"]] = line["enabled"]
    if any(panel not in latest for panel in UI_LOG_PANELS):
        return None
    return set().union(*latest.values())


def expected_buttons(state: str, is_route_valid: bool) -> set[str]:
    enabled = {command for command, states in IF07_ALLOWED_IN.items() if state in states}
    if not is_route_valid:
        enabled.discard("resume")  # section 5.3: resume needs a valid route (see the ASSUMPTION in e_t2_timeline)
    return enabled


def check_buttons(t, name: str, expected: set[str], actual: set[str] | None) -> bool:
    if actual is None:
        return t.check(name, False, "the UI log has no line yet from " + " and ".join(UI_LOG_PANELS))
    missing, extra = sorted(expected - actual), sorted(actual - expected)
    problems = ([f"should be enabled: {', '.join(missing)}"] if missing else []) \
        + ([f"should be disabled: {', '.join(extra)}"] if extra else [])
    return t.check(name, not problems, "; ".join(problems) or ", ".join(sorted(actual)))


def check_step(t, label: str, moment_s: float, is_route_valid: bool, states: list[tuple[float, str]],
               log: list[dict], settle_s: float) -> str | None:
    """The buttons at the end of one step against the IF-07 table for the state GameManager is in. Returns that state."""
    state, since_s = state_at(states, moment_s)
    if state is None:
        t.check(f"{label}: game/state received", False)
        return None
    name = f"{label}: buttons in {state}"
    if moment_s - since_s < settle_s:
        t.check(name, False, f"state began {(moment_s - since_s) * MS_PER_S:.0f} ms before the check, "
                             f"less than ui_settle_ms; make step_s longer")
        return state
    check_buttons(t, name, expected_buttons(state, is_route_valid), enabled_at(log, moment_s))
    return state


def step_label(steps: list[dict], i: int) -> str:
    return "before the first step" if i == 0 else f"step {i} {json.dumps(steps[i - 1])}"


def check_no_game_manager(t, log_path: Path, wait_s: float) -> None:
    """Called right after GameManager stopped: once game/state is missing, only E-stop may be enabled (E.8).
    The app notices a missing GameManager on a timer, so the test waits up to wait_s for the buttons to change.
    How fast the warning comes is E-T6's check, not this one."""
    deadline_s = time.time() + wait_s
    while True:
        enabled = enabled_at(read_test_log(log_path, UI_LOG_ENV), time.time())
        if enabled == NO_GAME_MANAGER_ENABLED or time.time() >= deadline_s:
            break
        time.sleep(LOG_POLL_INTERVAL_S)
    check_buttons(t, "no GameManager: buttons", NO_GAME_MANAGER_ENABLED, enabled)


@suite.test("E-T2", "Button states", requirement="E-R2")
def e_t2(t):
    params = t.load_json("params.json")
    log_path = MODULE_DIR / params["ui_log_path"]
    t.checklist([f"App started with {UI_LOG_ENV}={log_path}; GameManager and the fixture publisher are not running"])
    if not all(c.ok for c in t.checks):
        return
    t.require_broker()
    steps = t.load_json("steps.json")["steps"]
    try:
        lines, intervals = e_t2_timeline(t, e_t2_streams(t), steps, params["step_s"])
    except ValueError as error:
        # A wrong step or maze in an edited fixture: say what is wrong instead of a traceback.
        t.check("the fixture files can be used", False, str(error))
        return
    problems = invalid_fixture_messages(lines)
    if not t.check("every fixture message matches its topic schema", not problems, "; ".join(problems)):
        return
    # A retained game/state would make GameManager restore an old game (section 5.4); an old maze would skip setup.
    for topic in (T.GAME_STATE, T.VISION_MAZE, T.PLAN_DISTANCE_MAP):
        clear_retained(t, topic)
    process = start_game_manager(t)
    output = ""
    try:
        start_s, received = play_and_watch(t, lines, intervals[-1]["end_s"], [T.GAME_STATE])
        states = [(received_s, msg["state"]) for _, msg, received_s in received if isinstance(msg, dict)]
        log = read_test_log(log_path, UI_LOG_ENV)
        reached, e_stop_missing = set(), []
        for i, interval in enumerate(intervals):
            moment_s = start_s + interval["end_s"] - STEP_CHECK_MARGIN_S
            state = check_step(t, step_label(steps, i), moment_s, interval["is_route_valid"], states, log,
                               params["ui_settle_ms"] / MS_PER_S)
            reached.add(state)
            if "e_stop" not in (enabled_at(log, moment_s) or set()):
                e_stop_missing.append(step_label(steps, i))
        not_reached = [state for state in T.STATE_VALUES if state not in reached]
        t.check("every game state was reached", not not_reached, f"not reached: {', '.join(not_reached)}")
        t.check("E-stop enabled at every step", not e_stop_missing, f"disabled: {'; '.join(e_stop_missing)}")
        output = stop_node_program(process)
        check_no_game_manager(t, log_path, params["no_game_manager_wait_s"])
    finally:
        if process.poll() is None:
            output = stop_node_program(process)
        if any(not check.ok for check in t.checks):
            print(output, end="")
        # The next app that starts would show this run's game and maze as if they were live.
        for topic in (T.GAME_STATE, T.VISION_MAZE, T.PLAN_DISTANCE_MAP):
            clear_retained(t, topic)


@suite.test("E-T3", "Commands", requirement="E-R2")
def e_t3(t):
    t.not_implemented()


@suite.test("E-T4", "E-stop not confirmed", requirement="E-R2")
def e_t4(t):
    t.not_implemented()


@suite.test("E-T5", "Variables", requirement="E-R3")
def e_t5(t):
    t.not_implemented()


def e_t6_silences(params: dict) -> list[tuple[str, float, float]]:
    """When each topic is stopped, in turn: (topic, start_s, end_s) on the fixture clock.
    A topic stays silent for its max delay plus the warning window plus a margin, so the warning has time to show."""
    silences = []
    start_s = params["warm_up_s"]
    for topic, spec in params["topics"].items():
        silence_s = spec["max_delay_ms"] / MS_PER_S + params["warning_window_s"] + params["silence_margin_s"]
        silences.append((topic, start_s, start_s + silence_s))
        start_s += silence_s + params["recovery_s"]
    return silences


def e_t6_fixture_lines(params: dict, silences: list[tuple[str, float, float]]) -> list[dict]:
    """Every topic at its rate for the whole run, except while it is silent."""
    end_s = silences[-1][2] + params["recovery_s"]
    silence_by_topic = {topic: (start_s, stop_s) for topic, start_s, stop_s in silences}
    lines = []
    for topic, spec in params["topics"].items():
        payload = example_payload(topic)
        silence_start_s, silence_end_s = silence_by_topic[topic]
        for i in range(int(end_s * spec["rate_hz"])):
            t_s = i / spec["rate_hz"]
            if silence_start_s <= t_s < silence_end_s:
                continue
            lines.append({"t_s": t_s, "topic": topic, "msg": payload})
    return sorted(lines, key=lambda line: line["t_s"])


def play_and_observe(t, lines: list[dict], duration_s: float) -> list[tuple[str, object, float]]:
    """Play the fixture lines and record when each message arrives (wall clock, like the app's log)."""
    from shared.tools.replay import play_fixture  # needs paho, so not imported for `--list`

    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder) / "input.jsonl"
        path.write_text("\n".join(json.dumps(line) for line in lines), encoding="utf-8")
        player = threading.Thread(target=play_fixture, args=(path, t.host, t.port), daemon=True)
        received = t.observe(list({line["topic"] for line in lines}), duration_s, start=player.start)
        player.join()
    return received


def longest_gap_s(arrivals_s: list[float]) -> tuple[float, float]:
    """The last arrival before the longest pause and the first one after it: where the topic was stopped."""
    return max(zip(arrivals_s, arrivals_s[1:]), key=lambda pair: pair[1] - pair[0])


def first_change(log: list[dict], topic: str, is_missing: bool, after_s: float) -> dict | None:
    return next((line for line in log if line["topic"] == topic and line["is_missing"] == is_missing
                 and line["t_s"] > after_s), None)


def check_topic_warning(t, topic: str, spec: dict, gap_s: tuple[float, float], log: list[dict], params: dict) -> None:
    """E-R4 for one topic: the warning turns on after the max delay, within the window, and off when data returns."""
    last_s, back_s = gap_s
    warning = first_change(log, topic, True, last_s)
    if not t.check(f"{topic}: missing-data warning shown", warning is not None and warning["t_s"] <= back_s):
        return
    delay_ms = (warning["t_s"] - last_s) * MS_PER_S
    latest_ms = spec["max_delay_ms"] + params["warning_window_s"] * MS_PER_S
    t.check(f"{topic}: not before its max delay", delay_ms >= spec["max_delay_ms"] - params["early_tolerance_ms"],
            f"{delay_ms:.0f} ms after the last message, max delay {spec['max_delay_ms']} ms")
    t.check(f"{topic}: within 1 s after its max delay", delay_ms <= latest_ms,
            f"{delay_ms:.0f} ms, at most {latest_ms:.0f} ms")
    cleared = first_change(log, topic, False, warning["t_s"])
    t.check(f"{topic}: warning cleared when data returns",
            cleared is not None and cleared["t_s"] - back_s <= params["warning_window_s"])


def check_no_false_warnings(t, gaps_s: dict[str, tuple[float, float]], log: list[dict],
                            warm_s: float, end_s: float) -> None:
    """Between warm_s and end_s every topic keeps coming except in its own gap, so a warning anywhere else is false."""
    false_topics = set()
    for line in log:
        is_in_test = line["topic"] in gaps_s and warm_s <= line["t_s"] <= end_s
        if not line["is_missing"] or not is_in_test:
            continue
        last_s, back_s = gaps_s[line["topic"]]
        if not last_s < line["t_s"] <= back_s:
            false_topics.add(line["topic"])
    t.check("no warning while a topic keeps coming", not false_topics, ", ".join(sorted(false_topics)))


@suite.test("E-T6", "Missing data", requirement="E-R4")
def e_t6(t):
    params = t.load_json("params.json")
    log_path = MODULE_DIR / params["health_log_path"]
    t.checklist([f"App started with ONDOS_HEALTH_LOG={log_path}, window visible"])
    if not all(c.ok for c in t.checks):
        return
    t.require_broker()
    lines = e_t6_fixture_lines(params, e_t6_silences(params))
    try:
        received = play_and_observe(t, lines, lines[-1]["t_s"] + params["warning_window_s"])
        arrivals_s = {topic: [s for got, _, s in received if got == topic] for topic in params["topics"]}
        if not t.check("every topic arrived", all(len(times) > 1 for times in arrivals_s.values())):
            return
        gaps_s = {topic: longest_gap_s(times) for topic, times in arrivals_s.items()}
        log = read_test_log(log_path, "ONDOS_HEALTH_LOG")
        for topic, spec in params["topics"].items():
            check_topic_warning(t, topic, spec, gaps_s[topic], log, params)
        # Before every topic has come once (plus one window for the warning to clear), the app's start-up warnings are still on.
        warm_s = max(times[0] for times in arrivals_s.values()) + params["warning_window_s"]
        end_s = max(times[-1] for times in arrivals_s.values())
        check_no_false_warnings(t, gaps_s, log, warm_s, end_s)
    finally:
        # Retained game/state and vision/status would look fresh to the next app that starts.
        for topic in (T.GAME_STATE, T.VISION_STATUS):
            clear_retained(t, topic)


@suite.test("E-T7", "Recording", requirement="E-R5")
def e_t7(t):
    game_ids = fixture_game_ids(t, "input.jsonl")
    after_close_balls = [(line["msg"]["x_mm"], line["msg"]["y_mm"])
                         for line in t.load_jsonl("after_app_close.jsonl") if line["topic"] == T.VISION_BALL]
    with tempfile.TemporaryDirectory(prefix="ondos-e-t7-") as folder_name:
        folder = Path(folder_name)
        recordings = folder / "recordings"
        process = start_recorder(t, folder)
        # Stands in for the Control Station app: online during the games, then disconnects cleanly.
        app = Bus("cs_app", t.host, t.port)
        app_connected = False
        try:
            app.connect()
            app_connected = True
            t.play_fixture("input.jsonl", background=False)
            files = [recordings / f"{game_id}.jsonl" for game_id in game_ids]
            files_ready = all([wait_for_file(path) for path in files])
            found = sorted(p.name for p in recordings.glob("*.jsonl"))
            t.check("one file was created for each game",
                    len(game_ids) == 2 and files_ready and found == sorted(p.name for p in files),
                    f"expected {sorted(p.name for p in files)}, found {found}")
            if not files_ready:
                return

            rows_per_file = [recording_rows(path) for path in files]
            headers_ok = True
            for rows, game_id in zip(rows_per_file, game_ids):
                try:
                    validate_file("recording_header", rows[0])
                    headers_ok = headers_ok and rows[0].get("game_id") == game_id
                except (ValidationError, IndexError):
                    headers_ok = False
            t.check("each file starts with a valid IF-09 header", headers_ok)
            t.check("every recorded row matches the IF-09 and topic schemas",
                    all(is_valid_recording(rows) for rows in rows_per_file))
            maze_first = all(len(rows) > 1 and rows[1].get("topic") == T.VISION_MAZE for rows in rows_per_file)
            t.check("retained maze data is present near the start of each file", maze_first)

            second_file = files[-1]
            rows_before_app_close = len(recording_rows(second_file))
            app.close()
            app_connected = False
            t.play_fixture("after_app_close.jsonl", background=False)
            deadline = time.monotonic() + 3
            recorded_balls: list[tuple] = []
            while time.monotonic() < deadline:
                new_rows = recording_rows(second_file)[rows_before_app_close:]
                recorded_balls = [(row["msg"].get("x_mm"), row["msg"].get("y_mm")) for row in new_rows
                                  if row.get("topic") == T.VISION_BALL and isinstance(row.get("msg"), dict)]
                # A last sample of the game may land just after the row count above, so compare the tail.
                if recorded_balls[-len(after_close_balls):] == after_close_balls:
                    break
                time.sleep(0.05)
            t.check("live messages are still recorded after the app disconnects",
                    bool(after_close_balls) and recorded_balls[-len(after_close_balls):] == after_close_balls,
                    f"expected ball samples {after_close_balls}, recorded {recorded_balls}")
        finally:
            if app_connected:
                app.close()
            report_log_on_failure(t, RECORDER_PROGRAM, stop_node_program(process))


@suite.test("E-T8", "No replay in the recording", requirement="E-R5")
def e_t8(t):
    game_ids = fixture_game_ids(t, "input.jsonl")
    # Line 1 is the recording header; the replay tool never publishes some topics (e.g. game/state).
    replay_body = [line for line in t.load_jsonl("replay.jsonl")[1:]
                   if Replayer.is_replayable(line["topic"]) and isinstance(line["msg"], dict)]
    replayed_balls = {(line["msg"]["x_mm"], line["msg"]["y_mm"])
                      for line in replay_body if line["topic"] == T.VISION_BALL}
    with tempfile.TemporaryDirectory(prefix="ondos-e-t8-") as folder_name:
        folder = Path(folder_name)
        process = start_recorder(t, folder)
        output = ""
        try:
            if not t.check("input.jsonl starts one game", len(game_ids) == 1, f"game_ids: {game_ids}"):
                return
            t.play_fixture("input.jsonl", background=False)
            t.play_fixture("live.jsonl", background=False)
            replayer = Replayer(t.path("replay.jsonl"), 1, t.host, t.port)
            replayer.run()
            t.play_fixture("live.jsonl", background=False)
            recording = folder / "recordings" / f"{game_ids[0]}.jsonl"
            ready = wait_for_file(recording)
            t.check("recording file was created", ready)
            if not ready:
                return
            rows = recording_rows(recording)[1:]
            replay_rows = [row for row in rows if isinstance(row.get("msg"), dict)
                           and row["msg"].get("writer") == "replay"]
            # Catches replayed samples even if they reached the file without the replay writer tag.
            replayed_ball_rows = [row for row in rows if row.get("topic") == T.VISION_BALL
                                  and isinstance(row.get("msg"), dict)
                                  and (row["msg"].get("x_mm"), row["msg"].get("y_mm")) in replayed_balls]
            live_platform_rows = [row for row in rows if row.get("topic") == T.PLATFORM_STATE
                              and isinstance(row.get("msg"), dict)
                              and row["msg"].get("writer") == "bridge"]
            t.check("replay-tagged messages are excluded", not replay_rows,
                    f"found {len(replay_rows)} replay-tagged rows")
            t.check("replayed ball samples are not in the file", not replayed_ball_rows,
                    f"found {len(replayed_ball_rows)} rows at {sorted(replayed_balls)}")
            t.check("shared replay tool played its fixture", replayer.sent == len(replay_body),
                    f"sent {replayer.sent} of {len(replay_body)}, skipped {replayer.skipped}")
            t.check("live messages remain recorded", len(live_platform_rows) >= 2,
                    f"recorded {len(live_platform_rows)} live platform rows")
        finally:
            report_log_on_failure(t, RECORDER_PROGRAM, stop_node_program(process))


@suite.test("E-T9", "Camera and 3D", requirement="E-R6")
def e_t9(t):
    t.not_implemented()


GAME_WORLD_TOPICS = (T.VISION_BALL, T.VISION_MAZE, T.PLAN_DISTANCE_MAP, T.PLAN_ROUTE, T.VISION_EDIT_STATE,
                     T.PLATFORM_STATE, T.GLOVE_STATE)
# cs/variables/game is retained too: exit_hold_frames of an earlier E-T11 run would change the next game.
GAME_RETAINED_TOPICS = (T.GAME_STATE, T.VISION_MAZE, T.PLAN_DISTANCE_MAP, T.VISION_EDIT_STATE,
                        T.cs_variables("game"), T.variables_spec("game"))
STATE_POLL_S = 0.02
GAME_ID_RESOLUTION_S = 1.0
COMMON_SCHEMA = SCHEMA_DIR / "common.schema.json"
E_T10_DEFAULT_DIR = MODULE_DIR / "fixtures" / "E-T10"


class GameRun(NamedTuple):
    """What an E-T10 or E-T11 step needs: the world GameManager sees, the app's bus, every game/state received
    and the latest game variable values from game/variables_spec."""
    world: GameWorld
    app: Bus
    states: list[dict]
    variables: dict
    params: dict


def send_command(run: GameRun, cmd: str, mode: str | None = None) -> None:
    """cs/command as the app sends it (IF-07): mode only for set_mode, file and speed only for replay."""
    is_replay = cmd == "replay"
    run.app.publish(T.CS_COMMAND, {
        "cmd": cmd,
        "mode": (mode or run.params["set_mode_to"]) if cmd == "set_mode" else None,
        "file": run.params["replay_file"] if is_replay else None,
        "speed": run.params["replay_speed"] if is_replay else None,
    })


def wait_until(is_reached: Callable[[], bool], timeout_s: float) -> bool:
    deadline = time.monotonic() + timeout_s
    while time.monotonic() < deadline:
        if is_reached():
            return True
        time.sleep(STATE_POLL_S)
    return is_reached()


def wait_for_state(states: list[dict], state: str, timeout_s: float, mode: str | None = None) -> bool:
    """Wait until the latest game/state is the given state (and mode, if given)."""
    def is_reached() -> bool:
        return bool(states) and states[-1]["state"] == state and mode in (None, states[-1]["mode"])

    return wait_until(is_reached, timeout_s)


def reach_state(run: GameRun, state: str) -> bool:
    """From any state: a new game in ready (reach_ready), then follow the path of params.json to the state."""
    if not reach_ready(run):
        return False
    for cmd, next_state in run.params["paths"][state]:
        send_command(run, cmd)
        if not wait_for_state(run.states, next_state, run.params["state_timeout_s"]):
            return False
    return True


def reach_ready(run: GameRun) -> bool:
    """From any state: healthy world, E-stop and clear it (e_stop -> setup -> ready), then set the mode."""
    timeout_s = run.params["state_timeout_s"]
    run.world.reset()
    time.sleep(run.params["settle_s"])
    if run.states[-1]["state"] != "e_stop":
        send_command(run, "e_stop")
        if not wait_for_state(run.states, "e_stop", timeout_s):
            return False
    send_command(run, "clear_e_stop")
    # A read_maze of the last case keeps setup waiting for a new scan, as Vision would send it.
    run.world.publish_scan()
    if not wait_for_state(run.states, "ready", timeout_s):
        return False
    send_command(run, "set_mode", run.params["mode"])
    return wait_for_state(run.states, "ready", timeout_s, run.params["mode"])


def perform(run: GameRun, step: dict) -> None:
    if "command" in step:
        send_command(run, step["command"])
    else:
        run.world.change(step["world"])


def state_changes(states: list[dict], since: int) -> list[str]:
    """The states game/state went through after states[since - 1]."""
    changes = []
    previous = states[since - 1]["state"]
    for msg in states[since:]:
        if msg["state"] != previous:
            changes.append(msg["state"])
            previous = msg["state"]
    return changes


def expectation_problems(expected: dict, changes: list[str], before: dict, after: dict) -> list[str]:
    """What differs from a transitions.json entry; an empty list when the step matches it."""
    problems = []
    if changes != expected["states"]:
        problems.append(f"states {changes}, expected {expected['states']}")
    for field in ("result", "mode"):
        if field in expected and after[field] != expected[field]:
            problems.append(f"{field} {after[field]!r}, expected {expected[field]!r}")
    if "game_id" in expected and (after["game_id"] == before["game_id"]) != (expected["game_id"] == "same"):
        problems.append(f"game_id {before['game_id']} -> {after['game_id']}, expected {expected['game_id']}")
    return problems


def check_transition_step(t, name: str, run: GameRun, step: dict) -> bool:
    """Do one command or world change, wait, and compare what game/state did with the step's expect."""
    expected = step["expect"]
    expected = {"states": expected} if isinstance(expected, list) else expected
    if expected.get("game_id") == "new":
        # IF-05: game_id is the second the game entered ready, so a new game in the same second keeps it.
        time.sleep(GAME_ID_RESOLUTION_S)
    since = len(run.states)
    before = run.states[-1]
    perform(run, step)
    time.sleep(step.get("wait_s", run.params["settle_s"]))
    problems = expectation_problems(expected, state_changes(run.states, since), before, run.states[-1])
    return t.check(name, not problems, "; ".join(problems))


def command_enum() -> set[str]:
    """Every cs/command value of IF-07, from the shared schema."""
    schema = json.loads(COMMON_SCHEMA.read_text(encoding="utf-8"))
    return set(schema["$defs"]["command"]["enum"])


def check_table_covers_commands(t, table: dict) -> None:
    """A command added to IF-07 later must also get a row in transitions.json."""
    commands = command_enum()
    gaps = {}
    for state, row in table.items():
        missing = commands - set(row)
        if missing:
            gaps[state] = sorted(missing)
    t.check("transitions.json has every IF-07 command in every state", not gaps, f"missing: {gaps}")


def check_command_table(t, table: dict, run: GameRun) -> None:
    """Every command in every state (E-R7)."""
    for state, commands in table.items():
        for cmd, expected in commands.items():
            name = f"{state} + {cmd}"
            if not reach_state(run, state):
                t.check(name, False, f"could not bring the game to {state}")
                continue
            check_transition_step(t, name, run, {"command": cmd, "expect": expected})


def check_events(t, events: list[dict], run: GameRun) -> None:
    """Pause, rescan and resume driven by what Vision and the platform report (sections 5.2, 5.5)."""
    for event in events:
        if not reach_state(run, event["from"]):
            t.check(event["name"], False, f"could not bring the game to {event['from']}")
            continue
        for number, step in enumerate(event["steps"], start=1):
            if not check_transition_step(t, f"{event['name']}, step {number}", run, step):
                break


def clear_game_topics(t) -> None:
    """Retained game/state and maze data of an earlier run would be taken as this run's."""
    for topic in GAME_RETAINED_TOPICS:
        clear_retained(t, topic)


@contextmanager
def running_game_manager(t, params: dict) -> Iterator[GameRun | None]:
    """GameManager started by the test in a healthy GameWorld; None if it never reaches ready."""
    t.require_broker()
    clear_game_topics(t)
    world = GameWorld(t.host, t.port, {topic: example_payload(topic) for topic in GAME_WORLD_TOPICS},
                      params["world_rate_hz"])
    # Stands in for the Control Station app: sends the commands and reads game/state and the variables.
    app = Bus("cs_app", t.host, t.port)
    states: list[dict] = []
    variables: dict = {}
    app.subscribe(T.GAME_STATE, lambda topic, msg, t_recv_s: states.append(msg))
    app.subscribe(T.variables_spec("game"),
                  lambda topic, msg, t_recv_s: variables.update({v["name"]: v["value"] for v in msg["variables"]}))
    world.start()
    app.connect()
    game_manager_output = tempfile.TemporaryFile(mode="w+", encoding="utf-8")
    process = start_game_manager(t, game_manager_output)
    try:
        is_ready = t.check("GameManager reaches ready with the maze",
                           wait_for_state(states, "ready", NODE_STARTUP_TIMEOUT_S))
        yield GameRun(world, app, states, variables, params) if is_ready else None
    finally:
        stop_node_program(process)
        app.close()
        world.close()
        clear_game_topics(t)
        game_manager_output.seek(0)
        report_log_on_failure(t, GAME_MANAGER_PROGRAM, game_manager_output.read())
        game_manager_output.close()


@suite.test("E-T10", "Game states", requirement="E-R7")
def e_t10(t):
    params = t.load_json("params.json")
    transitions = t.load_json("transitions.json")
    # A shorter --input folder (the Dec 4 demo) has only some commands on purpose.
    if t.fixture_dir == E_T10_DEFAULT_DIR.resolve():
        check_table_covers_commands(t, transitions["commands"])
    with running_game_manager(t, params) as run:
        if run is None:
            return
        check_command_table(t, transitions["commands"], run)
        check_events(t, transitions["events"], run)


FRAME_LABELS = {"on": True, "near": False}  # fixtures/E-T11/README.md: the is_on_exit value of each frame
STREAM_STOP_FRAMES = 2  # a frame the GameWorld thread already took arrives before the test's own frames


def frames_of(runs: list[list]) -> list[bool]:
    """[["near", 20], ["on", 15]] -> one is_on_exit value per camera frame."""
    frames = []
    for label, count in runs:
        if label not in FRAME_LABELS:
            raise ValueError(f"unknown frame label {label!r}, use one of {sorted(FRAME_LABELS)}")
        frames += [FRAME_LABELS[label]] * count
    return frames


def expected_finish_frame(frames: list[bool], hold_frames: int) -> int | None:
    """Reference (IF-05 finish rule): the frame number at which hold_frames frames in a row are on the exit."""
    on_exit_in_a_row = 0
    for number, is_on_exit in enumerate(frames, start=1):
        on_exit_in_a_row = on_exit_in_a_row + 1 if is_on_exit else 0
        if on_exit_in_a_row == hold_frames:
            return number
    return None


def set_exit_hold_frames(run: GameRun, hold_frames: int) -> bool:
    """exit_hold_frames is fixed when a game starts (E.7), so it is set in ready. True once GameManager reports
    the value back; a value outside its limits comes back clamped and gives False."""
    run.app.publish(T.cs_variables("game"), {"exit_hold_frames": hold_frames})
    return wait_until(lambda: run.variables.get("exit_hold_frames") == hold_frames, run.params["state_timeout_s"])


def publish_frames(run: GameRun, frames: list[bool]) -> None:
    period_s = 1.0 / run.params["world_rate_hz"]
    for is_on_exit in frames:
        run.world.publish_ball_frame(is_on_exit)
        time.sleep(period_s)


def start_game_with_frames(run: GameRun, game: dict, hold_frames: int) -> bool:
    """A new game with its exit_hold_frames. From here on only the test sends vision/ball, beginning with the
    game's ready_frames, which must not count because they come before start."""
    if not reach_ready(run) or not set_exit_hold_frames(run, hold_frames):
        return False
    run.world.change({"is_ball_publishing": False})
    time.sleep(STREAM_STOP_FRAMES / run.params["world_rate_hz"])
    publish_frames(run, frames_of(game.get("ready_frames", [])))
    send_command(run, "start")
    return wait_for_state(run.states, "playing", run.params["state_timeout_s"])


def state_text(run: GameRun) -> str:
    latest = run.states[-1]
    return f"state {latest['state']}, result {latest['result']}"


def check_finish_game(t, run: GameRun, game: dict) -> None:
    """No finish before the reference frame; finished with result completed on it (E-R8)."""
    name = game["name"]
    hold_frames = game.get("exit_hold_frames", run.params["exit_hold_frames"])
    frames = frames_of(game["frames"])
    finish_frame = expected_finish_frame(frames, hold_frames)
    if not start_game_with_frames(run, game, hold_frames):
        t.check(name, False, f"could not start the game with exit_hold_frames {hold_frames} ({state_text(run)})")
        return
    frames_before = frames if finish_frame is None else frames[:finish_frame - 1]
    publish_frames(run, frames_before)
    time.sleep(run.params["settle_s"])
    if not t.check(f"{name}: still playing after {len(frames_before)} frames",
                   run.states[-1]["state"] == "playing", state_text(run)):
        return
    if finish_frame is None:
        return
    run.world.publish_ball_frame(True)
    is_finished = wait_for_state(run.states, "finished", run.params["state_timeout_s"])
    t.check(f"{name}: finished at frame {finish_frame}",
            is_finished and run.states[-1]["result"] == "completed", state_text(run))


@suite.test("E-T11", "Finish", requirement="E-R8")
def e_t11(t):
    params = t.load_json("params.json")
    games = t.load_json("games.json")["games"]
    with running_game_manager(t, params) as run:
        if run is None:
            return
        for game in games:
            check_finish_game(t, run, game)


@suite.test("E-T12", "Heartbeat", requirement="E-R9")
def e_t12(t):
    t.not_implemented()


@suite.test("E-T13", "Warnings", requirement="E-R10")
def e_t13(t):
    t.not_implemented()


@suite.test("E-T14", "3D Twin", requirement="E-R6")
def e_t14(t):
    t.not_implemented()


@suite.test("E-T15", "Safe replay", requirement="E-R11")
def e_t15(t):
    t.not_implemented()


@suite.test("E-T16", "Windows and Linux", requirement="E-R12")
def e_t16(t):
    t.not_implemented()


if __name__ == "__main__":
    suite.main()
