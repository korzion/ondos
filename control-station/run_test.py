"""Tests of E · Control Station (design document E.9).

    python run_test.py --list
    python run_test.py <TEST-ID> [--input DIR]

Inputs are in fixtures/<TEST-ID>/. Each test prints PASS or FAIL for every check;
see shared/testing/runner.py for the helpers (check, load_json, play_fixture, observe, checklist).
"""
import json
import math
import os
import signal
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path
from typing import NamedTuple

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))  # repo root, for `import shared`

from shared import topics as T  # noqa: E402
from shared.bus import Bus  # noqa: E402
from shared.interfaces import SCHEMA_DIR, ValidationError, validate, validate_file  # noqa: E402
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
TSX_STARTUP_TIMEOUT_S = 15  # tsx compiles the program on first start, slow on a cold machine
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
    process = start_ts_program(t, RECORDER_PROGRAM, MODULE_DIR / "recorder.ts", recording_folder)
    time.sleep(0.5)
    return process


def start_ts_program(t, program: str, script: Path, cwd: Path, output=subprocess.PIPE) -> subprocess.Popen:
    """Start a TypeScript program of E (Recorder, GameManager) against the test broker; wait until it is online.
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
        # Own process group, so stop_program() reaches the node child that tsx starts.
        creationflags=subprocess.CREATE_NEW_PROCESS_GROUP if os.name == "nt" else 0,
        start_new_session=os.name != "nt",
    )
    online = wait_for_online(t, program, process, TSX_STARTUP_TIMEOUT_S)
    if online is True:
        return process
    if online is None:
        output = process.stdout.read() if process.stdout else ""
        raise AssertionError(f"{program} exited during startup: {output}")
    output = stop_program(process)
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


def stop_program(process: subprocess.Popen) -> str:
    """Stop a program started by start_ts_program without leaving its MQTT client running after a test."""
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
    return output or ""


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


@suite.test("E-T2", "Button states", requirement="E-R2")
def e_t2(t):
    t.not_implemented()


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
            report_log_on_failure(t, RECORDER_PROGRAM, stop_program(process))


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
            report_log_on_failure(t, RECORDER_PROGRAM, stop_program(process))


@suite.test("E-T9", "Camera and 3D", requirement="E-R6")
def e_t9(t):
    t.not_implemented()


GAME_MANAGER_SCRIPT = MODULE_DIR / "game-manager" / "main.ts"
GAME_WORLD_TOPICS = (T.VISION_BALL, T.VISION_MAZE, T.PLAN_DISTANCE_MAP, T.PLAN_ROUTE, T.VISION_EDIT_STATE,
                     T.PLATFORM_STATE, T.GLOVE_STATE)
GAME_RETAINED_TOPICS = (T.GAME_STATE, T.VISION_MAZE, T.PLAN_DISTANCE_MAP, T.VISION_EDIT_STATE)
STATE_POLL_S = 0.02
GAME_ID_RESOLUTION_S = 1.0
COMMON_SCHEMA = SCHEMA_DIR / "common.schema.json"
E_T10_DEFAULT_DIR = MODULE_DIR / "fixtures" / "E-T10"


class GameRun(NamedTuple):
    """What an E-T10 step needs: the world GameManager sees, the app's bus and every game/state received."""
    world: GameWorld
    app: Bus
    states: list[dict]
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


def wait_for_state(states: list[dict], state: str, timeout_s: float, mode: str | None = None) -> bool:
    """Wait until the latest game/state is the given state (and mode, if given)."""
    def is_reached() -> bool:
        return bool(states) and states[-1]["state"] == state and mode in (None, states[-1]["mode"])

    deadline = time.monotonic() + timeout_s
    while time.monotonic() < deadline:
        if is_reached():
            return True
        time.sleep(STATE_POLL_S)
    return is_reached()


def reach_state(run: GameRun, state: str) -> bool:
    """From any state: healthy world, E-stop and clear it (e_stop -> setup -> ready), set the mode, then follow
    the path of params.json to the state."""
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
    if not wait_for_state(run.states, "ready", timeout_s, run.params["mode"]):
        return False
    for cmd, next_state in run.params["paths"][state]:
        send_command(run, cmd)
        if not wait_for_state(run.states, next_state, timeout_s):
            return False
    return True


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


def check_step(t, name: str, run: GameRun, step: dict) -> bool:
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
            check_step(t, name, run, {"command": cmd, "expect": expected})


def check_events(t, events: list[dict], run: GameRun) -> None:
    """Pause, rescan and resume driven by what Vision and the platform report (sections 5.2, 5.5)."""
    for event in events:
        if not reach_state(run, event["from"]):
            t.check(event["name"], False, f"could not bring the game to {event['from']}")
            continue
        for number, step in enumerate(event["steps"], start=1):
            if not check_step(t, f"{event['name']}, step {number}", run, step):
                break


def clear_game_topics(t) -> None:
    """Retained game/state and maze data of an earlier run would be taken as this run's."""
    for topic in GAME_RETAINED_TOPICS:
        clear_retained(t, topic)


@suite.test("E-T10", "Game states", requirement="E-R7")
def e_t10(t):
    params = t.load_json("params.json")
    transitions = t.load_json("transitions.json")
    # A shorter --input folder (the Dec 4 demo) has only some commands on purpose.
    if t.fixture_dir == E_T10_DEFAULT_DIR.resolve():
        check_table_covers_commands(t, transitions["commands"])
    t.require_broker()
    clear_game_topics(t)
    world = GameWorld(t.host, t.port, {topic: example_payload(topic) for topic in GAME_WORLD_TOPICS},
                      params["world_rate_hz"])
    # Stands in for the Control Station app: sends the commands and reads game/state.
    app = Bus("cs_app", t.host, t.port)
    states: list[dict] = []
    app.subscribe(T.GAME_STATE, lambda topic, msg, t_recv_s: states.append(msg))
    world.start()
    app.connect()
    game_manager_output = tempfile.TemporaryFile(mode="w+", encoding="utf-8")
    process = start_ts_program(t, GAME_MANAGER_PROGRAM, GAME_MANAGER_SCRIPT, MODULE_DIR.parent, game_manager_output)
    try:
        run = GameRun(world, app, states, params)
        if not t.check("GameManager reaches ready with the maze",
                       wait_for_state(states, "ready", TSX_STARTUP_TIMEOUT_S)):
            return
        check_command_table(t, transitions["commands"], run)
        check_events(t, transitions["events"], run)
    finally:
        stop_program(process)
        app.close()
        world.close()
        clear_game_topics(t)
        game_manager_output.seek(0)
        report_log_on_failure(t, GAME_MANAGER_PROGRAM, game_manager_output.read())
        game_manager_output.close()


@suite.test("E-T11", "Finish", requirement="E-R8")
def e_t11(t):
    t.not_implemented()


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
