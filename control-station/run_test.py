"""Tests of E · Control Station (design document E.9).

    python run_test.py --list
    python run_test.py <TEST-ID> [--input DIR]

Inputs are in fixtures/<TEST-ID>/. Each test prints PASS or FAIL for every check;
see shared/testing/runner.py for the helpers (check, load_json, play_fixture, observe, checklist).
"""
import contextlib
import dataclasses
import json
import math
import os
import platform as host_platform  # "platform" names the pretend platform in E-T4
import re
import shutil
import signal
import socket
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
from shared.bus import Bus, now_s  # noqa: E402
from shared.interfaces import SCHEMA_DIR, ValidationError, validate, validate_file  # noqa: E402
from shared.mazes import MazeGrid, plan_route  # noqa: E402
from shared.testing import TestSuite  # noqa: E402
from shared.tools.replay import Replayer  # noqa: E402
from fixtures.pretend_platform import LIVE_WRITER, REPLAY_WRITER, PretendPlatform  # noqa: E402

from fixtures.game_world import GameWorld  # noqa: E402

suite = TestSuite(__file__)

MODULE_DIR = Path(__file__).resolve().parent
EXAMPLE_MESSAGES = MODULE_DIR.parent / "shared" / "interfaces" / "examples" / "messages.json"
ENVELOPE_FIELDS = ("timestamp_s", "seq", "version", "writer")  # filled in by the playback tool
MS_PER_S = 1000

# E-T1: the fields the fixture moves (the plotted ones, from params.json) swing this far around the example value.
FIXTURE_AMPLITUDE = 20.0
FIXTURE_PERIOD_S = 8.0
PROGRAM_STARTUP_TIMEOUT_S = 15
RECORDER_PROGRAM = "recorder"  # program ids, as in sys/online/<program> (IF-03)
GAME_MANAGER_PROGRAM = "game_manager"
APP_PROGRAM = "cs_app"
REPLAY_PROGRAM = "replay"
REPLAY_TIMEOUT_S = 120  # the longest recording a test replays takes about 15 s (E-T9)
REPLAY_SUMMARY = re.compile(r"^replayed (\d+) messages, skipped (\d+)", re.MULTILINE)  # what the replay tool prints
# Folder of the C++ programs, relative to the repository like cpp_folder of the launcher; the variable names another.
CPP_FOLDER_ENV = "ONDOS_CPP_FOLDER"
DEFAULT_CPP_FOLDER = f"build/{'windows-msvc' if os.name == 'nt' else 'linux-gcc-release'}/bin/Release"

# Tests that read the app's log start the broker and the app themselves when they are not running (app_session).
MOSQUITTO_CONF = MODULE_DIR.parent / "shared" / "bus" / "mosquitto.conf"
BROKER_CONF = MODULE_DIR / "out" / "test-broker.conf"  # MOSQUITTO_CONF plus logging, for a broker the test starts
BROKER_OUTPUT = MODULE_DIR / "out" / "test-broker-output.txt"  # log of a broker the test started
BROKER_LOG_TYPES = ("notice", "information")  # client connects and disconnects
MOSQUITTO_WINDOWS_PATH = Path(r"C:\Program Files\mosquitto\mosquitto.exe")  # the Windows installer's default folder
LOCAL_HOSTS = ("127.0.0.1", "localhost")  # a broker is started only on this computer
BROKER_STARTUP_TIMEOUT_S = 5
APP_STARTUP_TIMEOUT_S = 90  # electron-vite builds the app before its window opens, slow on a cold machine
APP_LOG_PROBE_S = 3  # how long a running app has to show that it writes the test's log
ELECTRON_ARGS_ENV = "ELECTRON_CLI_ARGS"  # electron-vite's own variable for extra Electron switches
RETAINED_WAIT_S = 0.5  # time for the broker to deliver the retained sys/online flags
PROGRAMS_NOT_ALLOWED = ("game_manager", "bridge", "vision", "auto_controller")  # GameManager, fixture publisher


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
    return start_program(t, RECORDER_PROGRAM, [str(cpp_program(RECORDER_PROGRAM)), broker_url(t)], recording_folder)


def start_game_manager(t, output=subprocess.PIPE) -> subprocess.Popen:
    """Start GameManager against the test broker and wait until it reports online."""
    # A variables file of its own, removed before the start: GameManager starts with the E.7 defaults, and the values a
    # test sends do not reach the station's file (IF-07).
    variables_file = MODULE_DIR / "out" / f"{t.test_id}-game-manager-config.json"
    variables_file.parent.mkdir(parents=True, exist_ok=True)
    variables_file.unlink(missing_ok=True)
    command = [str(cpp_program(GAME_MANAGER_PROGRAM)), broker_url(t), "--config", str(variables_file)]
    return start_program(t, GAME_MANAGER_PROGRAM, command, MODULE_DIR, output)


def cpp_program(program: str) -> Path:
    """The built C++ program, in ONDOS_CPP_FOLDER or the Release folder of this system."""
    folder = MODULE_DIR.parent / (os.environ.get(CPP_FOLDER_ENV) or DEFAULT_CPP_FOLDER)
    executable = folder / (f"{program}.exe" if os.name == "nt" else program)
    if not executable.is_file():
        raise AssertionError(f"{executable} is missing: build the C++ programs (control-station/README.md), "
                             f"or set {CPP_FOLDER_ENV} to their folder")
    return executable


class ReplayCount(NamedTuple):
    sent: int
    skipped: int  # the real writer of the topic was online


def replay_file(t, path: Path, speed: float = 1) -> ReplayCount:
    """Play a recording with the station's replay tool, as the app's Play does, and wait until it has ended."""
    t.require_broker()
    command = [str(cpp_program(REPLAY_PROGRAM)), "--host", t.host, "--port", str(t.port),
               "replay", str(path), "--speed", f"{speed:g}"]
    result = subprocess.run(command, cwd=MODULE_DIR, capture_output=True, text=True, encoding="utf-8",
                            errors="replace", timeout=REPLAY_TIMEOUT_S, check=False)
    summary = REPLAY_SUMMARY.search(result.stdout)
    if result.returncode != 0 or summary is None:
        raise AssertionError(f"the replay tool failed (exit code {result.returncode}): "
                             f"{(result.stdout + result.stderr).strip()}")
    return ReplayCount(int(summary[1]), int(summary[2]))


def broker_url(t) -> str:
    return f"mqtt://{t.host}:{t.port}"


def start_program(t, program: str, command: list[str], cwd: Path, output=subprocess.PIPE,
                  env: dict | None = None) -> subprocess.Popen:
    """Start one of E's programs and wait until sys/online/<program> is true.
    A program that logs a lot needs a file as output: a full pipe that nobody reads blocks it."""
    t.require_broker()
    # A retained `true` left by an earlier run would make the wait below return before this program is online.
    clear_retained(t, T.sys_online(program))
    process = subprocess.Popen(
        command,
        cwd=cwd,
        env=env,
        stdout=output,
        stderr=subprocess.STDOUT,
        text=True,
        # Own process group, so that the CTRL_BREAK of stop_program() does not reach the test itself.
        creationflags=subprocess.CREATE_NEW_PROCESS_GROUP if os.name == "nt" else 0,
        start_new_session=os.name != "nt",
    )
    online = wait_for_online(t, program, process, PROGRAM_STARTUP_TIMEOUT_S)
    if online is True:
        time.sleep(0.5)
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
    """Kill a program and the processes it started (electron-vite runs the TypeScript app in a child)."""
    if os.name == "nt":
        # process.kill() would end only electron-vite; /T also ends the child holding the MQTT connection.
        subprocess.run(["taskkill", "/T", "/F", "/PID", str(process.pid)],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False)
    else:
        os.killpg(process.pid, signal.SIGKILL)


def stop_program(process: subprocess.Popen) -> str:
    """Stop a program from start_program() without leaving its MQTT client running after a test.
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


def is_broker_running(t) -> bool:
    try:
        socket.create_connection((t.host, t.port), timeout=1).close()
        return True
    except OSError:
        return False


def mosquitto_path() -> str | None:
    """mosquitto on the PATH, else the Windows installer's default folder."""
    return shutil.which("mosquitto") or (str(MOSQUITTO_WINDOWS_PATH) if MOSQUITTO_WINDOWS_PATH.exists() else None)


def start_broker_if_needed(t) -> subprocess.Popen | None:
    """Start the local broker with the project's config unless one is running. Returns it if this test started it."""
    if is_broker_running(t):
        return None
    executable = mosquitto_path()
    # The project's config listens on the default port of this computer only.
    if t.host not in LOCAL_HOSTS or t.port != T.BROKER_TCP_PORT or executable is None:
        raise AssertionError(f"no MQTT broker at {t.host}:{t.port}, and the test cannot start one there "
                             f"(mosquitto not found, or not the default broker of this computer)")
    # The project's config plus logging: Mosquitto logs nothing without log_type, and with these it logs every client
    # connect and disconnect with an epoch time stamp, so a dropped connection of the app or a listener can be matched
    # with the test's times. The broker gets its own handle to its output, as the app does.
    BROKER_OUTPUT.parent.mkdir(parents=True, exist_ok=True)
    log_lines = "".join(f"log_type {kind}\n" for kind in BROKER_LOG_TYPES)
    BROKER_CONF.write_text(MOSQUITTO_CONF.read_text(encoding="utf-8") + "\n" + log_lines, encoding="utf-8")
    with BROKER_OUTPUT.open("w", encoding="utf-8") as output:
        process = start_own_process_group([executable, "-c", str(BROKER_CONF)], MODULE_DIR.parent, output)
    deadline_s = time.time() + BROKER_STARTUP_TIMEOUT_S
    while not is_broker_running(t):
        if time.time() > deadline_s or process.poll() is not None:
            kill_process_tree(process)
            raise AssertionError(f"started mosquitto, but no broker came up at {t.host}:{t.port}")
        time.sleep(LOG_POLL_INTERVAL_S)
    print("  (started the MQTT broker; it stops again after the test)", flush=True)
    return process


def is_app_running() -> bool:
    """True if this checkout's Control Station app runs. Its sys/online/cs_app flag cannot tell: a test that plays
    cs_app (E-T2's commands) sets it to false when it disconnects, although the app still runs."""
    if os.name == "nt":
        query = "Get-CimInstance Win32_Process -Filter \"Name='electron.exe'\" | ForEach-Object CommandLine"
        command_lines = subprocess.run(["powershell", "-NoProfile", "-Command", query],
                                       capture_output=True, text=True, check=False).stdout
    else:
        command_lines = subprocess.run(["ps", "-eo", "args"], capture_output=True, text=True, check=False).stdout
    return str(MODULE_DIR / "node_modules" / "electron").lower() in command_lines.lower()


def electron_args_from_env() -> list[str]:
    """Extra Electron switches from ELECTRON_CLI_ARGS (a JSON list), e.g. to start the app in a virtual machine
    without a real graphics card (fixtures/E-T16/README.md). electron-vite reads this variable itself, but it
    replaces it with the arguments after "--", which is an empty list when there is no "--", so they are given
    after "--" here. Nothing is added when the variable is not set."""
    text = os.environ.get(ELECTRON_ARGS_ENV)
    if not text:
        return []
    try:
        args = json.loads(text)
    except json.JSONDecodeError as error:
        raise AssertionError(f"{ELECTRON_ARGS_ENV} is not JSON: {error}") from error
    if not isinstance(args, list) or not all(isinstance(arg, str) for arg in args):
        raise AssertionError(f'{ELECTRON_ARGS_ENV} must be a JSON list of strings, e.g. ["--ignore-gpu-blocklist"]')
    return ["--", *args]


def start_app_if_needed(t, log_env: str, log_path: Path) -> subprocess.Popen | None:
    """Start the app with its test log on unless it already runs. Returns it if this test started it.
    An app that already runs is used as it is; app_writes_log() later checks that it writes log_path."""
    if is_app_running():
        return None
    log_path.parent.mkdir(parents=True, exist_ok=True)
    started_s = time.time()
    command = ["node", str(MODULE_DIR / "node_modules" / "electron-vite" / "bin" / "electron-vite.js"), "dev",
               *electron_args_from_env()]
    # The app gets its own handle to the output file, so the test's handle is closed right after the start.
    with (MODULE_DIR / "out" / "test-app-output.txt").open("w", encoding="utf-8") as output:
        process = start_own_process_group(command, MODULE_DIR, output, env={**os.environ, log_env: str(log_path)})
    print("  (starting the app; it closes again after the test)", flush=True)
    if not wait_for_app_connected(log_path, started_s, process):
        kill_process_tree(process)
        raise AssertionError(f"the app did not connect to the bus within {APP_STARTUP_TIMEOUT_S} s; "
                             f"its output is in out/test-app-output.txt")
    return process


def wait_for_app_connected(log_path: Path, after_s: float, process: subprocess.Popen) -> bool:
    """True once the app logs its E-stop enabled, which it does when its bus connects (TopBar)."""
    deadline_s = time.time() + APP_STARTUP_TIMEOUT_S
    while time.time() < deadline_s and process.poll() is None:
        if log_path.exists() and any(line.get("panel") == "top_bar" and line.get("enabled") == ["e_stop"]
                                     and line["t_s"] >= after_s for line in read_test_log(log_path, "")):
            return True
        time.sleep(LOG_POLL_INTERVAL_S)
    return False


def app_writes_log(log_path: Path, after_s: float) -> bool:
    """True if the app wrote a UI log line after after_s; called once the test has changed the game state, which
    changes the buttons. False when a running app was started without this log, or with another path."""
    deadline_s = time.time() + APP_LOG_PROBE_S
    while time.time() < deadline_s:
        if log_path.exists() and any(line["t_s"] > after_s for line in read_test_log(log_path, UI_LOG_ENV)):
            return True
        time.sleep(LOG_POLL_INTERVAL_S)
    return False


def programs_online(t, programs: tuple[str, ...]) -> list[str]:
    """Which of programs report sys/online = true (retained), e.g. a GameManager the test must not run beside."""
    import paho.mqtt.client as mqtt  # needs paho, so not imported for `--list`
    online = set()

    def on_message(client, userdata, message):
        program = message.topic.rsplit("/", 1)[1]
        if message.payload == b"true":
            online.add(program)
        else:
            online.discard(program)

    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=f"ondos-test-online-{id(t):x}")
    client.on_connect = lambda c, *args: c.subscribe([(T.sys_online(program), 1) for program in programs])
    client.on_message = on_message
    client.connect(t.host, t.port)
    client.loop_start()
    time.sleep(RETAINED_WAIT_S)
    client.loop_stop()
    client.disconnect()
    return [program for program in programs if program in online]


def start_own_process_group(command: list[str], cwd: Path, output, env: dict | None = None) -> subprocess.Popen:
    """Start a program in its own process group, so kill_process_tree() also ends the children it starts."""
    return subprocess.Popen(command, cwd=cwd, stdout=output, stderr=subprocess.STDOUT, env=env,
                            creationflags=subprocess.CREATE_NEW_PROCESS_GROUP if os.name == "nt" else 0,
                            start_new_session=os.name != "nt")


@contextlib.contextmanager
def app_session(t, log_env: str, log_path: Path, clear_first: tuple[str, ...] = ()):
    """The broker and the app for a test that reads the app's log: whatever is not running yet is started here,
    and only that is stopped again at the end. Programs of other modules must not run. Yields whether the test
    can go on. The retained topics in clear_first are cleared before the app starts, so it does not load them.
    ASSUMPTION: not in the design document (rule 9, recorded in #90): the tests start these themselves, so they
    run with one command."""
    broker = start_broker_if_needed(t)
    app = None
    try:
        # Checked before the app starts, which takes a while.
        running = programs_online(t, PROGRAMS_NOT_ALLOWED)
        if not t.check("no GameManager, fixture publisher or other module program is running", not running,
                       f"stop first: {', '.join(running)}" if running else ""):
            yield False
            return
        for topic in clear_first:
            clear_retained(t, topic)
        app = start_app_if_needed(t, log_env, log_path)
        yield True
    finally:
        for process in (app, broker):  # the app first, so it does not keep reconnecting to a stopped broker
            if process is not None:
                kill_process_tree(process)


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


def plotted_fields(params: dict, topic: str) -> list[str]:
    """Every field of a topic that one of the E-T1 plots shows."""
    return [field for plot in params["plots"] if plot["topic"] == topic for field in plot["fields"]]


def e_t1_fixture_lines(params: dict) -> list[dict]:
    """Fixture lines for the playback tool: every plotted field moves on a slow wave."""
    lines = []
    for topic, rate_hz in params["publish_rates_hz"].items():
        fields = plotted_fields(params, topic)
        payload = example_payload(topic)
        for i in range(int(params["play_duration_s"] * rate_hz)):
            t_s = i / rate_hz  # one message every 1 / rate_hz seconds
            # Each field runs a quarter turn behind the one before (x on sin, y on cos), so a pair runs on a
            # circle and every plotted line keeps moving. The wave swings around the example value, which
            # keeps fps_hz positive as its schema wants. One turn takes FIXTURE_PERIOD_S.
            phase = 2 * math.pi * t_s / FIXTURE_PERIOD_S
            moved = {field: payload[field] + FIXTURE_AMPLITUDE * math.sin(phase + index * math.pi / 2)
                     for index, field in enumerate(fields)}
            lines.append({"t_s": t_s, "topic": topic, "msg": {**payload, **moved}})
    return lines


def play_e_t1_fixture(t, params: dict) -> tuple[float, float]:
    """Play the generated game on the broker. Returns the wall-clock start and end (epoch s)."""
    return play_lines(t, e_t1_fixture_lines(params))


def play_lines(t, lines: list[dict]) -> tuple[float, float]:
    """Play generated fixture lines on the broker. Returns the wall-clock start and end (epoch s)."""
    from shared.tools.replay import play_fixture  # needs paho, so not imported for `--list`

    t.require_broker()
    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder) / "input.jsonl"
        path.write_text("\n".join(json.dumps(line) for line in lines), encoding="utf-8")
        start_s = time.time()
        play_fixture(path, t.host, t.port)
    return start_s, time.time()


def read_test_log(path: Path, env_name: str) -> list[dict]:
    """A JSONL log the app writes for a test (E-T1 draw log, E-T6 health log, E-T9 camera log, E-T14 twin log)."""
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


def check_plot_draws(t, plot: dict, draws: list[dict], start_s: float, params: dict) -> None:
    """The E-R1 checks of one plot: draw rate, longest gap, axis width and data span."""
    name = plot["name"]
    if not t.check(f"{name}: plot was redrawn", len(draws) >= 2, f"{len(draws)} draws"):
        return
    times_s = [d["t_s"] for d in draws]
    # N draws leave N - 1 intervals between the first and the last one.
    rate_hz = (len(draws) - 1) / (times_s[-1] - times_s[0])
    # zip(times_s, times_s[1:]) pairs every draw with the next one, so b - a is one gap.
    gap_ms = max(b - a for a, b in zip(times_s, times_s[1:])) * MS_PER_S
    wanted_hz = plot["draw_rate_hz"]
    t.check(f"{name}: mean draw rate", abs(rate_hz - wanted_hz) <= plot["rate_tolerance_hz"],
            f"{rate_hz:.2f} Hz, wanted {wanted_hz} ± {plot['rate_tolerance_hz']}")
    t.check(f"{name}: longest gap between draws", gap_ms <= plot["max_draw_gap_ms"],
            f"{gap_ms:.0f} ms, at most {plot['max_draw_gap_ms']}")

    # The window is full only after plot_window_s of the game; before that it holds less data than the axis shows.
    settled = [d for d in draws if d["t_s"] >= start_s + params["plot_window_s"]]
    if not t.check(f"{name}: plot still drawn after the first {params['plot_window_s']} s", bool(settled)):
        return
    width_error_s = max(abs(d["x_max_s"] - d["x_min_s"] - params["plot_window_s"]) for d in settled)
    span_s = min(d["x_max_s"] - d["oldest_s"] for d in settled)
    t.check(f"{name}: time axis width", width_error_s <= params["plot_window_tolerance_s"],
            f"off by {width_error_s:.3f} s, allowed {params['plot_window_tolerance_s']}")
    t.check(f"{name}: data covers the window", span_s >= plot["min_data_span_s"],
            f"{span_s:.1f} s of data, at least {plot['min_data_span_s']}")


@suite.test("E-T1", "Plot rate", requirement="E-R1")
def e_t1(t):
    params = t.load_json("params.json")
    log_path = MODULE_DIR / params["draw_log_path"]
    t.checklist([f"App started with ONDOS_DRAW_LOG={log_path} and the Plots panel is shown, window visible"])
    if not all(c.ok for c in t.checks):
        return
    start_s, end_s = play_e_t1_fixture(t, params)
    log = read_test_log(log_path, "ONDOS_DRAW_LOG")
    for plot in params["plots"]:
        # Draws with no samples (the empty chart built when the tab opens) are not updates.
        draws = [d for d in log if d["plot"] == plot["name"] and d["points"] > 0 and start_s <= d["t_s"] <= end_s]
        check_plot_draws(t, plot, draws, start_s, params)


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
        T.PLAN_ROUTE: {"maze_id": maze.maze_id, "target_cell": messages[T.VISION_MAZE]["target_cell"],
                       "status": route.status, "ball_cell": ball_cell,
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
        # section 5.3), so Resume follows only the status of the last route the app got, also when the route stream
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
    return list(dict.fromkeys(problems))  # one mistake in a template is repeated in many messages: report it once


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


def check_app_writes_log(t, log_path: Path, after_s: float) -> bool:
    writes = app_writes_log(log_path, after_s)
    return t.check("the app writes its UI log", writes,
                   "" if writes else f"the running app does not write {log_path}: close it, and the test starts "
                                     f"it with that log")


@suite.test("E-T2", "Button states", requirement="E-R2")
def e_t2(t):
    params = t.load_json("params.json")
    log_path = MODULE_DIR / params["ui_log_path"]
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
    with app_session(t, UI_LOG_ENV, log_path) as ready:
        if ready:
            run_e_t2(t, params, log_path, steps, lines, intervals)


def run_e_t2(t, params: dict, log_path: Path, steps: list[dict], lines: list[dict], intervals: list[dict]) -> None:
    # A retained game/state would make GameManager restore an old game (section 5.4); an old maze would skip setup.
    for topic in (T.GAME_STATE, T.VISION_MAZE, T.PLAN_DISTANCE_MAP):
        clear_retained(t, topic)
    before_s = time.time()
    process = start_game_manager(t)
    output = ""
    try:
        # GameManager's first game/state changes the app's buttons, so the app logs a line if it logs at all.
        if not check_app_writes_log(t, log_path, before_s):
            return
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
        output = stop_program(process)
        check_no_game_manager(t, log_path, params["no_game_manager_wait_s"])
    finally:
        if process.poll() is None:
            output = stop_program(process)
        report_log_on_failure(t, GAME_MANAGER_PROGRAM, output)
        # The next app that starts would show this run's game and maze as if they were live.
        for topic in (T.GAME_STATE, T.VISION_MAZE, T.PLAN_DISTANCE_MAP):
            clear_retained(t, topic)


# E-T3: the button text the person is asked to press, for each command (src/renderer/startTab.ts, topBar.ts).
# ASSUMPTION: the replay buttons are not part of E-T3 (rule 9, recorded in #90): they need the replay tool and a
# recording, and the app also sends replay_stop without a click.
BUTTON_LABELS = {
    "set_mode": "Set mode", "start": "Start", "pause": "Pause", "resume": "Resume", "stop": "Stop",
    "new_game": "New game", "clear_e_stop": "Clear E-stop", "read_maze": "Read maze",
    "calibrate_camera": "Calibrate camera", "calibrate_glove": "Calibrate glove", "e_stop": "E-STOP",
}
COMMAND_WAIT_S = 1.0  # after a click, commands are collected this long, so a late one is reported with its delay
# The app's Date.now() and the test's time.time() can differ by a few ms (seen up to 3 ms), so a command may look
# up to this much earlier than its click. One earlier still belongs to another click and fails the delay check.
CLOCK_SKEW_MS = 20
PROMPT_SEPARATOR = "  " + "-" * 60  # printed before every prompt, so the person sees where a new press starts


class PretendGameManager:
    """Publishes game/state at a steady rate in place of GameManager, in whatever state the test sets.
    ASSUMPTION: E-T3 runs without the real GameManager (rule 9, recorded in #90). A press then changes nothing, so
    every press can set its own state; E-R2 is about what the app sends, and GameManager with the app is E-T2."""

    def __init__(self, t, msg: dict, rate_hz: float):
        self._msg = dict(msg)
        self._period_s = 1 / rate_hz
        self._bus = Bus("game_manager", t.host, t.port)
        self._stop = threading.Event()
        self._thread = threading.Thread(target=self._publish_until_stopped, daemon=True)

    def start(self) -> None:
        self._bus.connect()
        self._thread.start()

    def set_state(self, state: str) -> None:
        self._msg = {**self._msg, "state": state}  # a new dict, so the publishing thread never sees half a change

    def stop(self) -> None:
        self._stop.set()
        self._thread.join()
        self._bus.close()

    def _publish_until_stopped(self) -> None:
        while not self._stop.wait(self._period_s):
            self._bus.publish_raw(T.GAME_STATE, {**self._bus.envelope(T.GAME_STATE), **self._msg})


class CommandListener:
    """Records every cs/command and when it arrived (wall clock), in place of mosquitto_sub.
    ASSUMPTION: the E-T3 method compares click times with mosquitto_sub output; the test reads cs/command itself, so
    it can time each command against its click (rule 9, recorded in #90)."""

    def __init__(self, t):
        import paho.mqtt.client as mqtt  # needs paho, so not imported for `--list`
        self._received: list[tuple[float, dict]] = []
        # (time, what): the listener's own connects and disconnects. paho reconnects with a clean session, so a
        # command sent while it is away is lost; these tell that apart from a command the app never sent.
        self._connection_events: list[tuple[float, str]] = []
        self._lock = threading.Lock()
        self._client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=f"ondos-test-e-t3-{id(self):x}")
        self._client.on_connect = self._on_connect
        self._client.on_disconnect = self._on_disconnect
        self._client.on_message = self._on_message
        self._host, self._port = t.host, t.port

    def start(self) -> None:
        self._client.connect(self._host, self._port)
        self._client.loop_start()

    def stop(self) -> None:
        self._client.loop_stop()
        self._client.disconnect()

    def between(self, start_s: float, end_s: float) -> list[tuple[float, dict]]:
        with self._lock:
            return [(received_s, msg) for received_s, msg in self._received if start_s <= received_s <= end_s]

    def connection_events_between(self, start_s: float, end_s: float) -> list[tuple[float, str]]:
        with self._lock:
            return [(event_s, what) for event_s, what in self._connection_events if start_s <= event_s <= end_s]

    def _on_connect(self, client, userdata, flags, reason_code, properties) -> None:
        client.subscribe(T.CS_COMMAND, qos=1)
        with self._lock:
            self._connection_events.append((time.time(), f"connected ({reason_code})"))

    def _on_disconnect(self, client, userdata, flags, reason_code, properties) -> None:
        with self._lock:
            self._connection_events.append((time.time(), f"disconnected ({reason_code})"))

    def _on_message(self, client, userdata, message) -> None:
        received_s = time.time()
        with self._lock:
            self._received.append((received_s, json.loads(message.payload)))


def presses_not_allowed(presses: list[dict]) -> list[str]:
    """Presses whose button the IF-07 table greys out in their state, so the person could not press them."""
    return [f"press {i} {press['press']} in {press['state']}"
            for i, press in enumerate(presses, 1) if press["state"] not in IF07_ALLOWED_IN.get(press["press"], ())]


def e_t3_inputs(t) -> tuple[list[dict], dict]:
    """The lines of maze.jsonl and the game/state template, with maze_id taken from the maze."""
    lines = t.load_jsonl("maze.jsonl")
    maze_id = next(line["msg"]["maze_id"] for line in lines if line["topic"] == T.VISION_MAZE)
    lines = [{**line, "msg": {**line["msg"], "maze_id": maze_id}} for line in lines]
    game_state = t.load_json("game_state.json")
    game_state["msg"] = {**game_state["msg"], "maze_id": maze_id}
    return lines, game_state


def button_label(command: str) -> str:
    return BUTTON_LABELS.get(command, command)


def ask_for_press(i: int, count: int, press: dict) -> None:
    first = f"select \"{press['mode']}\" in the mode list, then " if press.get("mode") else ""
    print(PROMPT_SEPARATOR, flush=True)
    print(f"  >>> {i}/{count}: {first}press {button_label(press['press'])}", flush=True)


def wait_for_press(log_path: Path, after_s: float, timeout_s: float, command: str) -> dict | None:
    """The first click on the button of command after after_s, or None if it was not pressed within timeout_s.
    A click on another button is reported and skipped, so a slip of the person does not fail the app's test.
    ASSUMPTION: not in the design document (rule 9, recorded in #90)."""
    deadline_s = time.time() + timeout_s
    reported = 0
    while time.time() < deadline_s:
        clicks = [line for line in read_test_log(log_path, UI_LOG_ENV)
                  if line.get("kind") == "click" and line["t_s"] > after_s]
        for click in clicks[reported:]:
            if click["command"] == command:
                print(f"      OK, got {button_label(command)}", flush=True)
                return click
            print(f"      that was {button_label(click['command'])}, still waiting for {button_label(command)}",
                  flush=True)
        reported = len(clicks)
        time.sleep(LOG_POLL_INTERVAL_S)
    print(f"      {button_label(command)} was not pressed within {timeout_s} s, going on", flush=True)
    return None


def expected_command(press: dict) -> dict:
    """The cs/command fields a press must send (IF-07): mode only for set_mode, file and speed only for replay."""
    return {"cmd": press["press"], "mode": press.get("mode"), "file": None, "speed": None, "writer": "cs_app"}


def check_press(t, label: str, press: dict, asked_s: float, click: dict | None, listener: CommandListener,
                log_path: Path, max_delay_ms: float, timeout_s: float) -> None:
    """E-R2 for one press: one correct command for every click, each within max_delay_ms of its click."""
    if not t.check(f"{label}: button pressed", click is not None, "" if click else f"not pressed within {timeout_s} s"):
        return
    time.sleep(COMMAND_WAIT_S)
    window_end_s = click["t_s"] + COMMAND_WAIT_S
    # Clicks and commands are collected from the prompt, not from the click: the click time comes from the app's
    # clock (Date.now()) and the command's from the test's (time.time()), and these can differ by a few ms, so a
    # command sent right after the click can look a little earlier. Clicks on other buttons before the named one
    # (skipped by wait_for_press) are counted too, and their commands come first.
    # ASSUMPTION: not in the design document (rule 9, recorded in #90).
    clicks = [line for line in read_test_log(log_path, UI_LOG_ENV)
              if line.get("kind") == "click" and asked_s <= line["t_s"] <= window_end_s]
    commands = listener.between(asked_s, window_end_s)
    t.check(f"{label}: one command per click", len(commands) == len(clicks),
            f"{len(clicks)} click(s), {len(commands)} command(s): {[msg['cmd'] for _, msg in commands]}")
    clicks_before = sum(1 for line in clicks if line["t_s"] < click["t_s"])
    if len(commands) <= clicks_before:
        return
    received_s, msg = commands[clicks_before]  # one command per click, in click order
    expected = expected_command(press)
    wrong = {field: msg.get(field) for field, value in expected.items() if msg.get(field) != value}
    t.check(f"{label}: correct command", not wrong, f"wrong fields {wrong}, expected {expected}" if wrong else msg["cmd"])
    delay_ms = round((received_s - click["t_s"]) * MS_PER_S, 1) + 0.0  # + 0.0 turns -0.0 into 0.0
    if delay_ms < -CLOCK_SKEW_MS:
        note = f": more than {CLOCK_SKEW_MS} ms before the click, so it belongs to another click"
    elif delay_ms < 0:
        note = ": the app's and the test's clocks differ by a few ms"
    else:
        note = ""
    t.check(f"{label}: on the bus within {max_delay_ms} ms", -CLOCK_SKEW_MS <= delay_ms <= max_delay_ms,
            f"{delay_ms:.1f} ms{note}")


@suite.test("E-T3", "Commands", requirement="E-R2")
def e_t3(t):
    params = t.load_json("params.json")
    log_path = MODULE_DIR / params["ui_log_path"]
    presses = t.load_json("presses.json")["presses"]
    wrong = presses_not_allowed(presses)
    if not t.check("every press is allowed in its state by IF-07", not wrong, "; ".join(wrong)):
        return
    lines, game_state = e_t3_inputs(t)
    state_lines = [{"topic": T.GAME_STATE, "msg": {**game_state["msg"], "state": press["state"]}} for press in presses]
    problems = invalid_fixture_messages(lines + state_lines)
    if not t.check("every fixture message matches its topic schema", not problems, "; ".join(problems)):
        return
    with app_session(t, UI_LOG_ENV, log_path) as ready:
        if ready:
            run_e_t3(t, params, log_path, presses, lines, game_state)


def run_e_t3(t, params: dict, log_path: Path, presses: list[dict], lines: list[dict], game_state: dict) -> None:
    for topic in (T.GAME_STATE, T.VISION_MAZE, T.PLAN_DISTANCE_MAP):
        clear_retained(t, topic)
    referee = PretendGameManager(t, game_state["msg"], game_state["rate_hz"])
    listener = CommandListener(t)
    before_s = time.time()
    referee.start()
    listener.start()
    try:
        # The pretend game/state changes the app's buttons, so the app logs a line if it logs at all.
        if not check_app_writes_log(t, log_path, before_s):
            return
        play_lines(t, lines)
        for i, press in enumerate(presses, 1):
            referee.set_state(press["state"])
            time.sleep(params["state_settle_ms"] / MS_PER_S)
            asked_s = time.time()
            ask_for_press(i, len(presses), press)
            click = wait_for_press(log_path, asked_s, params["press_timeout_s"], press["press"])
            check_press(t, f"press {i} {press['press']} in {press['state']}", press, asked_s, click, listener,
                        log_path, params["max_delay_ms"], params["press_timeout_s"])
    finally:
        listener.stop()
        referee.stop()
        # The next app that starts would show this run's game and maze as if they were live.
        for topic in (T.GAME_STATE, T.VISION_MAZE, T.PLAN_DISTANCE_MAP):
            clear_retained(t, topic)


# E-T4: the TopBar banner of the warning (src/renderer/topBar.ts, E.8).
E_STOP_BANNER = "e_stop_not_confirmed"
E_STOP_COMMAND_WAIT_S = 1.0  # the e_stop command must be on the bus within this long after the click
RESET_PHASES = 2  # reset_ms is split into confirmed and released
COMMAND_LOOKBACK_S = 2.0  # a missing e_stop command is reported with what the listener saw from this long before


def e_t4_case_problems(cases: list[dict], params: dict, rate_hz: float) -> list[str]:
    """Edits of cases.json the test cannot run, named before anyone is asked to press."""
    problems = []
    # A confirmation goes out with the next platform/state, up to one period after answer_after_ms, so a live
    # answer this close to confirm_timeout_ms may come before or after the app's timer: the result would be random.
    unclear_ms = MS_PER_S / rate_hz
    for i, case in enumerate(cases, 1):
        answer_ms = case.get("answer_after_ms", "missing")
        if answer_ms is not None and (not isinstance(answer_ms, (int, float)) or answer_ms < 0):
            problems.append(f"case {i}: answer_after_ms must be null or a time in ms, got {answer_ms}")
        elif answer_ms is not None and answer_ms >= params["watch_s"] * MS_PER_S:
            problems.append(f"case {i}: answer_after_ms {answer_ms} is not inside watch_s {params['watch_s']} s")
        elif (answer_ms is not None and case.get("writer", LIVE_WRITER) == LIVE_WRITER
              and abs(answer_ms - params["confirm_timeout_ms"]) < unclear_ms):
            problems.append(f"case {i}: answer_after_ms {answer_ms} is within {unclear_ms:.0f} ms (one platform/state "
                            f"period) of confirm_timeout_ms {params['confirm_timeout_ms']}, so the result would be random")
        if case.get("writer", LIVE_WRITER) not in (LIVE_WRITER, REPLAY_WRITER):
            problems.append(f"case {i}: writer must be {LIVE_WRITER} or {REPLAY_WRITER}, got {case.get('writer')}")
    latest_warning_s = (params["confirm_timeout_ms"] + params["late_tolerance_ms"]) / MS_PER_S
    if params["watch_s"] <= latest_warning_s:
        problems.append(f"watch_s {params['watch_s']} s must be longer than the latest warning at {latest_warning_s} s")
    return problems


def case_label(i: int, case: dict) -> str:
    answer_ms = case["answer_after_ms"]
    if answer_ms is None:
        return f"case {i} (no answer)"
    replayed = "replayed " if case.get("writer") == REPLAY_WRITER else ""
    return f"case {i} ({replayed}answer at {answer_ms} ms)"


def reset_platform(platform: PretendPlatform, reset_ms: float) -> None:
    """A live confirmation clears the warning of the last case; then the platform is back to is_e_stop = false.
    The reset is two equal halves: confirmed, then released."""
    half_s = reset_ms / RESET_PHASES / MS_PER_S
    platform.confirm(LIVE_WRITER)
    time.sleep(half_s)
    platform.release()
    time.sleep(half_s)


def answer_case(platform: PretendPlatform, case: dict, click_s: float, watch_end_s: float) -> float | None:
    """Confirms the E-stop as the case says, then waits until watch_end_s. Returns when it answered (wall clock)."""
    answered_s = None
    if case["answer_after_ms"] is not None:
        time.sleep(max(0.0, click_s + case["answer_after_ms"] / MS_PER_S - time.time()))
        platform.confirm(case.get("writer", LIVE_WRITER))
        answered_s = time.time()
    time.sleep(max(0.0, watch_end_s - time.time()))
    return answered_s


def command_delay_detail(received_s: float, click_s: float) -> str:
    """When the e_stop command came, from the click. Below 0 only because the app's and the test's clocks differ."""
    delay_ms = (received_s - click_s) * MS_PER_S
    if delay_ms < 0:
        return f"{delay_ms:+.0f} ms: the app's and the test's clocks differ by a few ms"
    return f"{delay_ms:+.0f} ms after the click"


def missing_command_detail(listener: CommandListener, click_s: float, watch_end_s: float) -> str:
    """What the listener saw around a click whose e_stop command it did not get in time: every cs/command and its
    own connects and disconnects, from COMMAND_LOOKBACK_S before the click to the end of the watch, as offsets from
    the click. A late command or a gap in the connection points to a dropped connection."""
    start_s = click_s - COMMAND_LOOKBACK_S
    seen = [(received_s, msg.get("cmd")) for received_s, msg in listener.between(start_s, watch_end_s)]
    seen += listener.connection_events_between(start_s, watch_end_s)
    if not seen:
        return f"no cs/command from {-COMMAND_LOOKBACK_S * MS_PER_S:.0f} ms to the end of the watch"
    listed = ", ".join(f"{what} at {(event_s - click_s) * MS_PER_S:+.0f} ms" for event_s, what in sorted(seen))
    return f"not within {E_STOP_COMMAND_WAIT_S * MS_PER_S:.0f} ms; seen: {listed}"


def e_stop_clicks(log_path: Path, after_s: float, until_s: float) -> list[float]:
    """Times of the E-STOP clicks after after_s and up to until_s, from the UI log."""
    return [line["t_s"] for line in read_test_log(log_path, UI_LOG_ENV)
            if line.get("kind") == "click" and line.get("command") == "e_stop" and after_s < line["t_s"] <= until_s]


def wait_out_unasked_presses(platform: PretendPlatform, log_path: Path, after_s: float, params: dict) -> float:
    """An E-STOP press the test did not ask for (after after_s) starts the app's timer again, and its warning would
    be blamed on the next case. Waits until that warning is due, then resets again; repeats while more such presses
    come. Returns the time up to which the clicks are checked."""
    warning_due_s = (params["confirm_timeout_ms"] + params["late_tolerance_ms"]) / MS_PER_S
    checked_s = after_s
    while True:
        now_s = time.time()
        clicks = e_stop_clicks(log_path, checked_s, now_s)
        if not clicks:
            return now_s
        print("      E-STOP was pressed without being asked: waiting for its warning, then resetting", flush=True)
        checked_s = now_s
        time.sleep(max(0.0, clicks[-1] + warning_due_s - time.time()))
        reset_platform(platform, params["reset_ms"])


def warning_changes(log_path: Path, start_s: float, end_s: float) -> list[tuple[float, bool]]:
    """(time, is_on) of every change of the E-stop warning between start_s and end_s, from the UI log."""
    return [(line["t_s"], line["is_on"]) for line in read_test_log(log_path, UI_LOG_ENV)
            if line.get("kind") == "banner" and line.get("banner") == E_STOP_BANNER and start_s <= line["t_s"] <= end_s]


def is_warning_on(log_path: Path, at_s: float) -> bool:
    """Whether the E-stop warning was on at at_s: its last change before then, off if it never changed."""
    changes = warning_changes(log_path, 0.0, at_s)
    return bool(changes) and changes[-1][1]


def check_case(t, label: str, case: dict, click_s: float, answered_s: float | None,
               changes: list[tuple[float, bool]], params: dict) -> None:
    """E-R2 for one press: the warning after confirm_timeout_ms unless a live confirmation came first."""
    timeout_ms = params["confirm_timeout_ms"]
    is_live_answer = answered_s is not None and case.get("writer", LIVE_WRITER) == LIVE_WRITER
    answer_ms = (answered_s - click_s) * MS_PER_S if answered_s is not None else None
    turned_on = [(changed_s - click_s) * MS_PER_S for changed_s, is_on in changes if is_on]
    if is_live_answer and answer_ms < timeout_ms:
        t.check(f"{label}: no warning after a confirmation in time", not turned_on,
                f"warning at {turned_on[0]:.0f} ms" if turned_on else f"confirmed at {answer_ms:.0f} ms")
        return
    earliest_ms, latest_ms = timeout_ms - params["early_tolerance_ms"], timeout_ms + params["late_tolerance_ms"]
    # Both times are whole ms from Date.now() in the app, so rounding only undoes the float error of t_s: an exact
    # 1000 ms must not come out as 999.9999 and fail with early_tolerance_ms = 0.
    on_ms = round(turned_on[0]) if turned_on else None
    t.check(f"{label}: warning after {timeout_ms} ms", on_ms is not None and earliest_ms <= on_ms <= latest_ms,
            f"{on_ms:.0f} ms, allowed {earliest_ms}..{latest_ms}" if on_ms is not None else "no warning")
    if on_ms is not None:
        check_warning_stays_on(t, label, click_s, answered_s if is_live_answer else None, changes)
    if is_live_answer and on_ms is not None:  # a warning that never came cannot be cleared
        turned_off = [changed_s for changed_s, is_on in changes if not is_on and changed_s >= answered_s]
        off_ms = (turned_off[0] - answered_s) * MS_PER_S if turned_off else None
        t.check(f"{label}: warning cleared by the late confirmation",
                off_ms is not None and off_ms <= params["late_tolerance_ms"],
                f"{off_ms:.0f} ms after it" if off_ms is not None else "still on")


def check_warning_stays_on(t, label: str, click_s: float, live_answer_s: float | None,
                           changes: list[tuple[float, bool]]) -> None:
    """Once on, the warning stays on until the live confirmation, or to the end of the watch if none comes:
    a replayed confirmation must not clear it either."""
    on_s = next(changed_s for changed_s, is_on in changes if is_on)
    end_s = live_answer_s if live_answer_s is not None else math.inf
    early_off = [changed_s for changed_s, is_on in changes if not is_on and on_s < changed_s < end_s]
    until = "the live confirmation" if live_answer_s is not None else "the end of the watch"
    t.check(f"{label}: warning stays on until {until}", not early_off,
            f"off at {(early_off[0] - click_s) * MS_PER_S:.0f} ms" if early_off else "")


@suite.test("E-T4", "E-stop not confirmed", requirement="E-R2")
def e_t4(t):
    params = t.load_json("params.json")
    log_path = MODULE_DIR / params["ui_log_path"]
    cases = t.load_json("cases.json")["cases"]
    platform_state = t.load_json("platform_state.json")
    problems = e_t4_case_problems(cases, params, platform_state["rate_hz"])
    if not t.check("the cases can be used", not problems, "; ".join(problems)):
        return
    messages = [{"topic": T.PLATFORM_STATE, "msg": {**platform_state["msg"], "is_e_stop": False}},
                {"topic": T.PLATFORM_STATE, "msg": {**platform_state["msg"], "is_e_stop": True}}]
    problems = invalid_fixture_messages(messages)
    if not t.check("every fixture message matches its topic schema", not problems, "; ".join(problems)):
        return
    with app_session(t, UI_LOG_ENV, log_path) as ready:
        if ready:
            run_e_t4(t, params, log_path, cases, platform_state)


def run_e_t4(t, params: dict, log_path: Path, cases: list[dict], platform_state: dict) -> None:
    platform = PretendPlatform(t.host, t.port, platform_state["msg"], platform_state["rate_hz"])
    listener = CommandListener(t)
    before_s = time.time()
    platform.start()
    listener.start()
    try:
        # The first platform/state turns the app's "Platform not connected" banner off, so the app logs a line.
        if not check_app_writes_log(t, log_path, before_s):
            return
        checked_s = before_s  # E-STOP clicks up to here are accounted for
        for i, case in enumerate(cases, 1):
            label = case_label(i, case)
            reset_platform(platform, params["reset_ms"])
            checked_s = wait_out_unasked_presses(platform, log_path, checked_s, params)
            # A warning left on would hide this case's own warning, which the log shows only as a change.
            is_left_on = is_warning_on(log_path, checked_s)
            if not t.check(f"{label}: warning off before the press", not is_left_on,
                           "still on: the live confirmation of the reset did not clear it" if is_left_on else ""):
                continue
            asked_s = time.time()
            ask_for_press(i, len(cases), {"press": "e_stop"})
            click = wait_for_press(log_path, asked_s, params["press_timeout_s"], "e_stop")
            if not t.check(f"{label}: E-STOP pressed", click is not None,
                           "" if click else f"not pressed within {params['press_timeout_s']} s"):
                continue
            watch_end_s = click["t_s"] + params["watch_s"]
            answered_s = answer_case(platform, case, click["t_s"], watch_end_s)
            # A second press starts the app's timer again, so this case's warning times would mean nothing.
            extra = [s for s in e_stop_clicks(log_path, checked_s, watch_end_s) if s != click["t_s"]]
            checked_s = watch_end_s
            if not t.check(f"{label}: E-STOP pressed only once", not extra,
                           f"pressed again at {(extra[0] - click['t_s']) * MS_PER_S:.0f} ms: press once per prompt, "
                           f"and run the test again" if extra else ""):
                continue
            # The command is looked for from the prompt, not from the click: the click time comes from the app's
            # clock (Date.now()) and the command's from the test's (time.time()), and these can differ by a few ms,
            # so a command sent right after the click can look a little earlier. "Pressed only once" above already
            # makes sure that any e_stop command since the prompt is this press's.
            # ASSUMPTION: not in the design document (rule 9, recorded in #91).
            commands = listener.between(asked_s, click["t_s"] + E_STOP_COMMAND_WAIT_S)
            sent = [received_s for received_s, msg in commands if msg.get("cmd") == "e_stop"]
            t.check(f"{label}: e_stop command sent", bool(sent),
                    command_delay_detail(sent[0], click["t_s"]) if sent
                    else missing_command_detail(listener, click["t_s"], watch_end_s))
            changes = warning_changes(log_path, click["t_s"], click["t_s"] + params["watch_s"])
            check_case(t, label, case, click["t_s"], answered_s, changes, params)
    finally:
        listener.stop()
        platform.stop()


# E-T5: a spec for a made-up module, played by the test on an existing config key (fixtures/E-T5/README.md).
# ASSUMPTION: the made-up module uses an existing key and its variable names from variables.json, because the shared
# bus drops a key or a name it does not know (rule 9, recorded in #92). Everything else in the spec is made up.
APPLY_ANSWER, NO_ANSWER = "apply", "none"  # cases.json: how the module answers; any other answer is a fixed value
# The app puts the confirmed value back when the module has not answered within this long
# (MODULE_ANSWER_TIMEOUT_MS in src/renderer/variablesTab.ts, #78). The test reads the panel only after it.
APP_ANSWER_WAIT_MS = 1000
ANSWER_MARGIN_MS = 500  # time between a module answer and the test reading the panel
EMPTY_SPEC_WAIT_S = 0.5  # time for the app to remove the rows of an earlier run


def as_json(value) -> str:
    """A value as the spec files write it: true, 25, "low"."""
    return json.dumps(value)


def variable_control(spec: dict) -> str | None:
    """The control IF-07 asks for: a choice, a switch for a bool, a slider for a number. None for anything else."""
    if spec.get("choices") is not None:
        return "choice"
    if isinstance(spec.get("value"), bool):
        return "switch"
    if isinstance(spec.get("value"), (int, float)):
        return "slider"
    return None


def value_problem(spec: dict, value) -> str | None:
    """Why value cannot be a value of the variable (and be shown by its control), or None."""
    control = variable_control(spec)
    if control == "choice":
        return None if value in spec["choices"] else f"{as_json(value)} is not one of {as_json(spec['choices'])}"
    if control == "switch":
        return None if isinstance(value, bool) else f"{as_json(value)} is not true or false"
    if not isinstance(value, (int, float)) or isinstance(value, bool):
        return f"{as_json(value)} is not a number"
    if not spec["min"] <= value <= spec["max"]:
        return f"{value} is outside {spec['min']}..{spec['max']}"
    steps = (value - spec["min"]) / spec["step"] if spec.get("step") else 0
    # A slider can only stand on min + n * step: the browser moves any other value to the nearest one.
    if not math.isclose(steps, round(steps), abs_tol=1e-9):
        return f"{value} is not on the slider's steps ({spec['min']} + n * {spec['step']})"
    return None


def variable_problems(spec: dict) -> list[str]:
    """What IF-07 and the test need of one variable beyond its schema."""
    name, control = spec["name"], variable_control(spec)
    if control is None:
        return [f"{name}: neither a number, a bool nor a choice (a text needs choices)"]
    if control == "slider":
        if not isinstance(spec["min"], (int, float)) or not isinstance(spec["max"], (int, float)):
            return [f"{name}: a number needs min and max"]
        if spec["min"] >= spec["max"]:
            return [f"{name}: min {spec['min']} is not below max {spec['max']}"]
        if spec.get("step") is not None and spec["step"] <= 0:
            return [f"{name}: step {spec['step']} is not above 0"]
    elif spec["min"] is not None or spec["max"] is not None:
        return [f"{name}: min and max must be null for a {control}"]
    elif control == "choice" and not spec["choices"]:
        return [f"{name}: choices is empty"]
    problems = []
    for field in ("value", "default"):
        problem = value_problem(spec, spec[field])
        if problem:
            problems.append(f"{name}: {field} {problem}")
    return problems


def spec_problems(key: str, variables: list[dict], file: str) -> list[str]:
    """Edits of a spec file the test cannot use, named before the app is started."""
    try:
        validate(T.variables_spec(key), {"timestamp_s": time.time(), "seq": 0, "version": 1,
                                         "writer": T.KEY_OWNER[key], "variables": variables})
    except ValidationError as error:
        return [f"{file}: {error}"]
    names = [spec["name"] for spec in variables]
    problems = [f"{file}: {name} is listed twice" for name in sorted({n for n in names if names.count(n) > 1})]
    return problems + [f"{file}: {problem}" for spec in variables for problem in variable_problems(spec)]


def e_t5_input_problems(key: str, spec: list[dict], changed_spec: list[dict], cases: list[dict],
                        params: dict) -> list[str]:
    owner = T.KEY_OWNER.get(key)
    if owner is None:
        return [f"spec.json: unknown key {as_json(key)}; allowed: {sorted(T.KEY_OWNER)}"]
    if owner == "cs_app":
        return [f"spec.json: key {as_json(key)} is the app's own; pick the key of another module"]
    problems = spec_problems(key, spec, "spec.json") + spec_problems(key, changed_spec, "changed_spec.json")
    if problems:
        return problems
    missing = {"slider", "switch", "choice"} - {variable_control(variable) for variable in spec}
    if missing:
        problems.append(f"spec.json: E-T5 needs a number, a bool and a choice variable; "
                        f"no {', '.join(sorted(missing))}")
    if variable_to_change_after(spec, changed_spec) is None:
        problems.append("changed_spec.json: E-T5 needs a variable that keeps its control (switch, slider or choice), "
                        "for the person to change after the changed spec")
    by_name = {variable["name"]: variable for variable in spec}
    for i, case in enumerate(cases, 1):
        if not isinstance(case, dict) or "answer" not in case:
            problems.append(f"case {i}: needs a variable and an answer")
            continue
        variable, answer = by_name.get(case.get("variable")), case["answer"]
        if variable is None:
            problems.append(f"case {i}: variable {as_json(case.get('variable'))} is not in spec.json")
            continue
        if answer not in (APPLY_ANSWER, NO_ANSWER):
            problem = value_problem(variable, answer)
            if problem:
                problems.append(f"case {i}: answer must be {as_json(APPLY_ANSWER)}, {as_json(NO_ANSWER)} or a value "
                                f"of {variable['name']}: {problem}")
        after_ms = case.get("answer_after_ms", 0)
        if not isinstance(after_ms, (int, float)) or isinstance(after_ms, bool) or after_ms < 0:
            problems.append(f"case {i}: answer_after_ms must be a time in ms, got {as_json(after_ms)}")
        elif after_ms + ANSWER_MARGIN_MS > params["settle_ms"]:
            problems.append(f"case {i}: answer_after_ms {after_ms} leaves less than {ANSWER_MARGIN_MS} ms "
                            f"before the panel is read at settle_ms {params['settle_ms']}")
    if params["settle_ms"] < APP_ANSWER_WAIT_MS + ANSWER_MARGIN_MS:
        problems.append(f"settle_ms {params['settle_ms']} must be at least {APP_ANSWER_WAIT_MS + ANSWER_MARGIN_MS}: "
                        f"the app waits {APP_ANSWER_WAIT_MS} ms for an answer before it shows the old value again")
    return problems


def checked_value(spec: dict, value):
    """What a module does with a value it receives (IF-07): a number is clamped to min..max; a wrong type, or a
    choice that is not in the list, is refused and the old value kept."""
    control = variable_control(spec)
    if control == "slider" and isinstance(value, (int, float)) and not isinstance(value, bool):
        return min(max(value, spec["min"]), spec["max"])
    if control == "switch" and isinstance(value, bool):
        return value
    if control == "choice" and value in spec["choices"]:
        return value
    return spec["value"]


class PretendModule:
    """Plays the owner of a config key: publishes its variables_spec and answers cs/variables/<key> as each variable's
    rule says: apply (IF-07's check and clamp), a fixed value of its own, or no answer; at once or after a delay.
    Every cs/variables/<key> it receives is kept with its time, so the test can see what the app sent.
    ASSUMPTION: E-T5 plays the module itself instead of the fixture publisher (rule 9, recorded in #92), so it decides
    per case how the module answers."""

    def __init__(self, t, key: str, variables: list[dict]):
        self._key = key
        self._spec_topic = T.variables_spec(key)
        self._variables = [dict(variable) for variable in variables]
        self._rules: dict[str, tuple[object, float]] = {}  # name: (answer, answer_after_ms); none means apply at once
        self._received: list[tuple[float, dict]] = []
        self._timers: list[threading.Timer] = []
        self._lock = threading.Lock()
        self._bus = Bus(T.KEY_OWNER[key], t.host, t.port)

    def start(self) -> None:
        self._bus.connect()
        self._bus.subscribe(T.cs_variables(self._key), self._on_values)

    def stop(self) -> None:
        with self._lock:
            for timer in self._timers:
                timer.cancel()
        self._bus.close()

    def publish_spec(self, variables: list[dict]) -> float:
        """Publishes a new spec, as the module does after a change of its own. Returns when (wall clock)."""
        with self._lock:
            self._variables = [dict(variable) for variable in variables]
            self._publish()
        return time.time()

    def set_rule(self, name: str, answer, answer_after_ms: float) -> None:
        with self._lock:
            self._rules[name] = (answer, answer_after_ms)

    def value(self, name: str):
        """The value the module reports now."""
        with self._lock:
            return next(variable["value"] for variable in self._variables if variable["name"] == name)

    def received_since(self, start_s: float) -> list[tuple[float, dict]]:
        with self._lock:
            return [(received_s, msg) for received_s, msg in self._received if received_s >= start_s]

    def _on_values(self, topic: str, msg: dict, t_recv_s: float) -> None:
        with self._lock:
            self._received.append((time.time(), msg))
            now = {}
            for name, value in msg.items():
                if name in ENVELOPE_FIELDS:
                    continue
                answer, after_ms = self._rules.get(name, (APPLY_ANSWER, 0))
                if answer == NO_ANSWER:
                    continue
                if after_ms:
                    timer = threading.Timer(after_ms / MS_PER_S, self._answer_later, (name, answer, value))
                    self._timers.append(timer)
                    timer.start()
                else:
                    now[name] = (answer, value)
            for name, (answer, value) in now.items():
                self._set_value(name, answer, value)
            if now:
                self._publish()

    def _answer_later(self, name: str, answer, value) -> None:
        with self._lock:
            self._set_value(name, answer, value)
            self._publish()

    def _set_value(self, name: str, answer, value) -> None:
        for variable in self._variables:
            if variable["name"] == name:
                variable["value"] = checked_value(variable, value) if answer == APPLY_ANSWER else answer

    def _publish(self) -> None:
        self._bus.publish(self._spec_topic, {"variables": [dict(variable) for variable in self._variables]})


def variable_lines(log_path: Path, key: str) -> list[dict]:
    return [line for line in read_test_log(log_path, UI_LOG_ENV)
            if line.get("kind", "").startswith("variable_") and line.get("key") == key]


def shown_value(lines: list[dict], name: str, until_s: float):
    """The value the variable's control showed at until_s; None when it had no row, or a new row showed nothing yet."""
    shown = None
    for line in lines:
        if line["name"] != name or line["t_s"] > until_s:
            continue
        shown = line["value"] if line["kind"] == "variable_value" else None
    return shown


def is_same_value(shown, expected) -> bool:
    """A switch shows true or false, a slider a number, a choice its option text."""
    if isinstance(expected, bool) or isinstance(shown, bool):
        return shown is expected
    if isinstance(expected, (int, float)) and isinstance(shown, (int, float)):
        return math.isclose(shown, expected, abs_tol=1e-9)
    return shown == option_text(expected)


def option_text(choice) -> str:
    """A choice as the app writes it on its option (JavaScript's String()): 1.0 is "1"."""
    if isinstance(choice, float) and choice.is_integer():
        return str(int(choice))
    return str(choice)


def layout(spec: dict) -> dict:
    """What a row offers, in the UI log's terms: everything but the value."""
    control = variable_control(spec)
    return {"control": control,
            "min": spec["min"] if control == "slider" else None,
            "max": spec["max"] if control == "slider" else None,
            "step": spec.get("step") if control == "slider" else None,
            "choices": [option_text(choice) for choice in spec["choices"]] if control == "choice" else None,
            "is_live": spec["is_live"],
            "description": spec["description"]}


def layout_differences(spec: dict, built: dict) -> dict:
    """Fields of the built row that do not match the spec. A slider without step may use any step (IF-07)."""
    expected = layout(spec)
    expected.pop("control")  # checked on its own
    if expected["step"] is None:
        expected.pop("step")
    return {field: (built.get(field), value) for field, value in expected.items() if built.get(field) != value}


def check_spec_shown(t, label: str, log_path: Path, key: str, variables: list[dict], old: list[dict],
                     published_s: float, params: dict) -> None:
    """After a spec was published: a row of the right kind for each variable showing the module's value, built again
    if its layout changed, and no row for a variable that is not in the spec."""
    deadline_s = published_s + params["appear_timeout_ms"] / MS_PER_S
    time.sleep(max(0.0, deadline_s - time.time()))
    lines = variable_lines(log_path, key)
    # The app's clock may be up to CLOCK_SKEW_MS behind the test's, and rows come a few ms after the spec. Specs are
    # at least EMPTY_SPEC_WAIT_S apart, so no line of the one before gets in.
    earliest_s = published_s - CLOCK_SKEW_MS / MS_PER_S
    new_lines = [line for line in lines if earliest_s <= line["t_s"] <= deadline_s]
    old_layouts = {variable["name"]: layout(variable) for variable in old}
    for variable in variables:
        name, control = variable["name"], variable_control(variable)
        built = [line for line in new_lines if line["kind"] == "variable_built" and line["name"] == name]
        if old_layouts.get(name) != layout(variable):
            shown_control = built[-1]["control"] if built else None
            if not t.check(f"{label}: {name} appears as a {control}", shown_control == control,
                           f"a {shown_control} was built" if built
                           else f"no row built within {params['appear_timeout_ms']} ms"):
                continue
            differences = layout_differences(variable, built[-1])
            t.check(f"{label}: {name} offers what the spec says", not differences,
                    "; ".join(f"{field} is {as_json(shown)}, spec says {as_json(wanted)}"
                              for field, (shown, wanted) in differences.items())
                    if differences else f"built after {(built[0]['t_s'] - published_s) * MS_PER_S:.0f} ms")
        else:
            t.check(f"{label}: {name} keeps its row (same layout)", not built,
                    "built again although nothing but the value changed" if built else "")
        shown = shown_value(lines, name, deadline_s)
        t.check(f"{label}: {name} shows the module's value {as_json(variable['value'])}",
                is_same_value(shown, variable["value"]), f"shows {as_json(shown)}")
    names = {variable["name"] for variable in variables}
    for name in sorted({line["name"] for line in lines if line["t_s"] <= deadline_s} - names):
        removed = [line for line in new_lines if line["kind"] == "variable_removed" and line["name"] == name]
        shown = shown_value(lines, name, deadline_s)
        if removed or old_layouts.get(name) is not None:
            t.check(f"{label}: {name} (not in the spec) has no row", bool(removed),
                    "" if removed else "its row is still there")
        else:
            t.check(f"{label}: no row for {name} (not in the spec)", shown is None, f"shows {as_json(shown)}")


def describe_answer(answer, after_ms: float) -> str:
    if answer == NO_ANSWER:
        return "no answer"
    text = "module applies it" if answer == APPLY_ANSWER else f"module answers {as_json(answer)}"
    return f"{text} after {after_ms:.0f} ms" if after_ms else text


def on_off(value: bool) -> str:
    return "on" if value else "off"


def ask_for_change(i: int, count: int, spec: dict, current, answer) -> None:
    """The prompt of a case. With a fixed answer the person must set another value, so the answer can be told from
    what was set."""
    name, control = spec["name"], variable_control(spec)
    is_fixed = answer not in (APPLY_ANSWER, NO_ANSWER)
    if control == "switch":
        target = not answer if is_fixed else not current
        what = (f"switch {name} {on_off(not current)} and back {on_off(target)}" if current == target
                else f"switch {name} {on_off(target)}")
    elif control == "choice":
        what = f"pick another {name} (now {option_text(current)})"
        what += f", not {option_text(answer)}" if is_fixed else ""
    else:
        what = f"move the {name} slider (now {option_text(current)})"
        what += f" to anything but {option_text(answer)}" if is_fixed else ""
    print(PROMPT_SEPARATOR, flush=True)
    print(f"  >>> {i}/{count}: on the Variables tab, {what}, then wait", flush=True)


def wait_for_change(log_path: Path, key: str, name: str, answer, after_s: float, params: dict) -> dict | None:
    """The person's last change of the variable, once they have left it alone for settle_ms; None if they did not
    change it within press_timeout_s. Changes of other variables are reported and skipped. With a fixed answer,
    a change to that same value does not count, since the panel would then show it whatever the app does."""
    settle_s = params["settle_ms"] / MS_PER_S
    deadline_s = time.time() + params["press_timeout_s"]
    reported, last = 0, None
    while True:
        now_s = time.time()
        changes = [line for line in variable_lines(log_path, key)
                   if line["kind"] == "variable_value" and line["by"] == "user" and line["t_s"] > after_s]
        for change in changes[reported:]:
            if change["name"] != name:
                print(f"      that was {change['name']}, still waiting for {name}", flush=True)
                continue
            last = change
            if answer not in (APPLY_ANSWER, NO_ANSWER) and is_same_value(change["value"], answer):
                print(f"      {as_json(change['value'])} is what the module will answer: set another value",
                      flush=True)
                last = None
                deadline_s = now_s + params["press_timeout_s"]
        reported = len(changes)
        if last is not None and now_s >= last["t_s"] + settle_s:
            print(f"      OK, set to {as_json(last['value'])}", flush=True)
            return last
        if last is None and now_s > deadline_s:
            print(f"      {name} was not changed within {params['press_timeout_s']} s, going on", flush=True)
            return None
        time.sleep(LOG_POLL_INTERVAL_S)


def check_variable_case(t, label: str, module: PretendModule, log_path: Path, key: str, spec: dict, answer,
                        asked_s: float, change: dict | None, params: dict) -> None:
    """E-R3 for one change: the app sends what the person set, and the panel ends on the value the module reports."""
    name = spec["name"]
    if not t.check(f"{label}: changed", change is not None,
                   "" if change else f"not changed within {params['press_timeout_s']} s"):
        return
    sent = [msg for _, msg in module.received_since(asked_s) if name in msg]
    sent_value = sent[-1][name] if sent else None
    t.check(f"{label}: app sent the value that was set on cs/variables/{key}",
            bool(sent) and is_same_value(change["value"], sent_value),
            f"set {as_json(change['value'])}, sent {as_json(sent_value)}" if sent else "nothing sent")
    reported = module.value(name)
    shown = shown_value(variable_lines(log_path, key), name, time.time())
    detail = f"shows {as_json(shown)}, module reports {as_json(reported)}"
    if answer not in (APPLY_ANSWER, NO_ANSWER) or not is_same_value(change["value"], reported):
        detail += f", person set {as_json(change['value'])}"
    t.check(f"{label}: panel shows the module's value", is_same_value(shown, reported), detail)


def variable_to_change_after(spec: list[dict], changed_spec: list[dict]) -> dict | None:
    """The variable of the changed spec the person changes after it: the first one that keeps its control. A variable
    whose control changed would hide its own stale value, since the person's new value replaces it."""
    controls = {variable["name"]: variable_control(variable) for variable in spec}
    return next((variable for variable in changed_spec
                 if controls.get(variable["name"]) == variable_control(variable)), None)


def fit_problem(spec: dict, value) -> str | None:
    """Why the app must not send value for this variable any more (#78): a wrong type, a choice not in the list, or a
    number outside min..max. Steps are not checked: the app sends a number within the limits as the person set it,
    and the module checks it (IF-07)."""
    if variable_control(spec) == "slider" and isinstance(value, (int, float)) and not isinstance(value, bool):
        return None if spec["min"] <= value <= spec["max"] else f"{value} is outside {spec['min']}..{spec['max']}"
    return value_problem(spec, value)


def check_no_stale_values(t, module: PretendModule, key: str, changed_spec: list[dict], asked_s: float,
                          change: dict | None) -> None:
    """After the changed spec (#78, #191 review): cs/variables/<key> is retained, so every send carries all the values
    the person set. A value set for the old spec (a choice of a variable that is now a number, a number outside its
    new limits, a variable left out) must not go out again with the next change."""
    sent = [msg for _, msg in module.received_since(asked_s)]
    if change is None or not sent:
        return  # check_variable_case() already failed for this change
    by_name = {variable["name"]: variable for variable in changed_spec}
    problems = set()
    for msg in sent:
        for name, value in msg.items():
            if name in ENVELOPE_FIELDS:
                continue
            spec = by_name.get(name)
            problem = "not in the changed spec" if spec is None else fit_problem(spec, value)
            if problem:
                problems.add(f"{name} {as_json(value)}: {problem}")
    last = {name: value for name, value in sent[-1].items() if name not in ENVELOPE_FIELDS}
    t.check(f"after the changed spec: no value from the old spec sent on cs/variables/{key}", not problems,
            "; ".join(sorted(problems)) if problems else f"sent {as_json(last)}")


@suite.test("E-T5", "Variables", requirement="E-R3")
def e_t5(t):
    params = t.load_json("params.json")
    log_path = MODULE_DIR / params["ui_log_path"]
    spec_file, changed_file = t.load_json("spec.json"), t.load_json("changed_spec.json")
    cases_file = t.load_json("cases.json")
    key, spec = spec_file.get("key"), spec_file.get("variables")
    changed_spec, cases = changed_file.get("variables"), cases_file.get("cases")
    problems = [f"{file}: {field} must be a list" for file, field, value in
                (("spec.json", "variables", spec), ("changed_spec.json", "variables", changed_spec),
                 ("cases.json", "cases", cases)) if not isinstance(value, list)]
    problems = problems or e_t5_input_problems(key, spec, changed_spec, cases, params)
    if not t.check("the spec files and the cases can be used", not problems, "; ".join(problems)):
        return
    # What the app sent in an earlier run would come back to it as values the person set.
    with app_session(t, UI_LOG_ENV, log_path, clear_first=(T.cs_variables(key),)) as ready:
        if ready:
            run_e_t5(t, params, log_path, key, spec, changed_spec, cases)


def run_e_t5(t, params: dict, log_path: Path, key: str, spec: list[dict], changed_spec: list[dict],
             cases: list[dict]) -> None:
    module = PretendModule(t, key, spec)
    module.start()
    try:
        before_s = module.publish_spec([])  # removes the rows of an earlier run, so every row is built anew
        time.sleep(EMPTY_SPEC_WAIT_S)
        published_s = module.publish_spec(spec)
        if not check_app_writes_log(t, log_path, before_s):
            return
        check_spec_shown(t, "spec", log_path, key, spec, [], published_s, params)
        by_name = {variable["name"]: variable for variable in spec}
        changes = len(cases) + 1  # the cases, then one change after the changed spec
        for i, case in enumerate(cases, 1):
            variable, answer, after_ms = by_name[case["variable"]], case["answer"], case.get("answer_after_ms", 0)
            label = f"case {i} ({variable['name']}, {describe_answer(answer, after_ms)})"
            module.set_rule(variable["name"], answer, after_ms)
            asked_s = time.time()
            ask_for_change(i, changes, variable, module.value(variable["name"]), answer)
            change = wait_for_change(log_path, key, variable["name"], answer, asked_s, params)
            check_variable_case(t, label, module, log_path, key, variable, answer, asked_s, change, params)
        old = [{**variable, "value": module.value(variable["name"])} for variable in spec]
        published_s = module.publish_spec(changed_spec)
        check_spec_shown(t, "changed spec", log_path, key, changed_spec, old, published_s, params)
        # One more change, of another variable, carries every value the app still keeps for this key.
        variable = variable_to_change_after(spec, changed_spec)
        label = f"after the changed spec ({variable['name']}, {describe_answer(APPLY_ANSWER, 0)})"
        module.set_rule(variable["name"], APPLY_ANSWER, 0)
        asked_s = time.time()
        ask_for_change(changes, changes, variable, module.value(variable["name"]), APPLY_ANSWER)
        change = wait_for_change(log_path, key, variable["name"], APPLY_ANSWER, asked_s, params)
        check_variable_case(t, label, module, log_path, key, variable, APPLY_ANSWER, asked_s, change, params)
        check_no_stale_values(t, module, key, changed_spec, asked_s, change)
    finally:
        # The running app must not keep the made-up controls, nor a later app or module get this run's values.
        module.publish_spec([])
        module.stop()
        clear_retained(t, T.variables_spec(key))
        clear_retained(t, T.cs_variables(key))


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
            replayed = replay_file(t, t.path("replay.jsonl"))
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
            t.check("replay tool played its recording", replayed.sent == len(replay_body),
                    f"sent {replayed.sent} of {len(replay_body)}, skipped {replayed.skipped}")
            t.check("live messages remain recorded", len(live_platform_rows) >= 2,
                    f"recorded {len(live_platform_rows)} live platform rows")
        finally:
            report_log_on_failure(t, RECORDER_PROGRAM, stop_program(process))


E_T9_GAME_ID_FORMAT = "%Y%m%d-%H%M%S"  # IF-09 game_id: time the game entered ready (D4)
E_T9_RECORDING_MODE = "glove"  # any IF-09 mode; the Twin does not use it


def e_t9_image_lines(t, params: dict) -> list[dict]:
    """The test JPEGs in turn on vision/image at image_rate_hz. The paths are absolute, so the playback tool finds the
    files from the temporary fixture file."""
    files = [str(t.path(name)) for name in params["image_files"]]
    rate_hz = params["image_rate_hz"]
    count = int(params["image_duration_s"] * rate_hz)
    return [{"t_s": i / rate_hz, "topic": T.VISION_IMAGE, "msg": files[i % len(files)]} for i in range(count)]


def check_camera_images(t, log: list[dict], sent: int, start_s: float, end_s: float, params: dict) -> None:
    """The camera part of E-R6: the Camera tab shows the images as fast as they are published."""
    # An image published just before end_s is shown a moment later, so the count takes tail_s more.
    shown_s = [line["t_s"] for line in log if start_s <= line["t_s"] <= end_s + params["tail_s"]]
    if not t.check("Camera tab showed images", len(shown_s) >= 2, f"{len(shown_s)} images"):
        return
    fraction = len(shown_s) / sent
    t.check("images shown of those published", fraction >= params["min_shown_fraction"],
            f"{len(shown_s)} of {sent} ({fraction:.0%}), at least {params['min_shown_fraction']:.0%}")
    # N images leave N - 1 intervals between the first and the last one.
    rate_hz = (len(shown_s) - 1) / (shown_s[-1] - shown_s[0])
    t.check("mean image rate", rate_hz >= params["min_image_rate_hz"],
            f"{rate_hz:.1f} Hz, at least {params['min_image_rate_hz']}")
    gap_ms = max(b - a for a, b in zip(shown_s, shown_s[1:])) * MS_PER_S
    t.check("longest gap between images", gap_ms <= params["max_image_gap_ms"],
            f"{gap_ms:.0f} ms, at most {params['max_image_gap_ms']}")


def e_t9_recording(params: dict) -> list[dict]:
    """A recording (IF-09) of a short game: the E-T14 fixture (example maze, moving ball and tilt) with envelopes."""
    lines = e_t14_fixture_lines({"play_duration_s": params["replay_duration_s"],
                                 "publish_rates_hz": params["replay_rates_hz"],
                                 "circle_radius": params["circle_radius"]})
    # A recording is in time order and the replay tool plays it line by line; the fixture lines come topic by topic.
    # sorted() keeps the maze (t_s 0) first.
    lines = sorted(lines, key=lambda line: line["t_s"])
    start_s = time.time()
    header = {"type": "header", "format_version": 1,
              "game_id": time.strftime(E_T9_GAME_ID_FORMAT, time.localtime(start_s)),
              "maze_id": lines[0]["msg"]["maze_id"], "mode": E_T9_RECORDING_MODE,
              "start_time_s": start_s, "git_commit": None}
    seq_by_topic: dict[str, int] = {}
    rows = [header]
    for line in lines:
        topic = line["topic"]
        seq_by_topic[topic] = seq_by_topic.get(topic, 0) + 1
        info = T.topic_info(topic)
        envelope = {"timestamp_s": start_s + line["t_s"], "seq": seq_by_topic[topic],
                    "version": info["version"], "writer": info["writer"]}
        rows.append({"t_recv_s": start_s + line["t_s"], "topic": topic, "msg": {**envelope, **line["msg"]}})
    return rows


def replay_recording(t, rows: list[dict]) -> tuple[float, float, ReplayCount]:
    """Replay the rows with the replay tool (writer = replay), as E-T8 does. Returns the wall-clock start and
    end (epoch s) and what the tool counted."""
    with tempfile.TemporaryDirectory(prefix="ondos-e-t9-") as folder:
        path = Path(folder) / f"{rows[0]['game_id']}.jsonl"
        path.write_text("\n".join(json.dumps(row) for row in rows), encoding="utf-8")
        start_s = time.time()
        replayed = replay_file(t, path)
    return start_s, time.time(), replayed


def check_twin_replay(t, log: list[dict], rows: list[dict], start_s: float, end_s: float,
                      replayed: ReplayCount, params: dict) -> None:
    """The 3D part of E-R6 during a replay: the replay tool sent the game and the Twin drew its messages."""
    body = [row for row in rows[1:] if Replayer.is_replayable(row["topic"])]
    t.check("replay tool played the recording", replayed.sent == len(body),
            f"sent {replayed.sent} of {len(body)}, skipped {replayed.skipped}")
    # The Twin logs the send time of every vision/ball and platform/state message it draws (not of the maze).
    expected = sum(row["topic"] in params["replay_rates_hz"] for row in body)
    drawn = sum(len(line["sent_s"]) for line in log
                if "sent_s" in line and start_s <= line["t_s"] <= end_s + params["tail_s"])
    fraction = drawn / expected
    t.check("Twin drew the replayed messages", fraction >= params["min_drawn_fraction"],
            f"{drawn} of {expected} ({fraction:.0%}), at least {params['min_drawn_fraction']:.0%}")


@suite.test("E-T9", "Camera and 3D", requirement="E-R6")
def e_t9(t):
    params = t.load_json("params.json")
    camera_log_path = MODULE_DIR / params["camera_log_path"]
    twin_log_path = MODULE_DIR / params["twin_log_path"]
    t.checklist([f"App started with ONDOS_CAMERA_LOG={camera_log_path} and ONDOS_TWIN_LOG={twin_log_path}, "
                 "the Camera panel is open (View > Camera), window visible"])
    if not all(c.ok for c in t.checks):
        return
    image_lines = e_t9_image_lines(t, params)
    start_s, end_s = play_lines(t, image_lines)
    check_camera_images(t, read_test_log(camera_log_path, "ONDOS_CAMERA_LOG"), len(image_lines), start_s, end_s,
                        params)
    t.checklist(["Bring the Twin panel to the front now and keep the window visible (answer y when it is shown)"])
    if not t.checks[-1].ok:
        return
    rows = e_t9_recording(params)
    start_s, end_s, replayed = replay_recording(t, rows)
    check_twin_replay(t, read_test_log(twin_log_path, "ONDOS_TWIN_LOG"), rows, start_s, end_s, replayed, params)
    t.checklist(["The Twin showed the replayed game: the maze, the ball circling in its start cell, the plate tilting"])


GAME_WORLD_TOPICS = (T.VISION_BALL, T.VISION_MAZE, T.PLAN_DISTANCE_MAP, T.PLAN_ROUTE, T.VISION_EDIT_STATE,
                     T.PLATFORM_STATE, T.GLOVE_STATE)
# cs/variables/game is retained too: exit_hold_frames of an earlier E-T11 run would change the next game.
GAME_RETAINED_TOPICS = (T.GAME_STATE, T.VISION_MAZE, T.PLAN_DISTANCE_MAP, T.VISION_EDIT_STATE,
                        T.cs_variables("game"), T.variables_spec("game"))
STATE_POLL_S = 0.02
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
    """cs/command as the app sends it (IF-07): mode only for set_mode, file and speed only for replay, position_s
    only for replay_seek, target_cell only for set_target."""
    is_replay = cmd == "replay"
    run.app.publish(T.CS_COMMAND, {
        "cmd": cmd,
        "mode": (mode or run.params["set_mode_to"]) if cmd == "set_mode" else None,
        "file": run.params["replay_file"] if is_replay else None,
        "speed": run.params["replay_speed"] if is_replay else None,
        "position_s": run.params["replay_seek_to_s"] if cmd == "replay_seek" else None,
        "target_cell": run.params["set_target_to"] if cmd == "set_target" else None,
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
                           wait_for_state(states, "ready", PROGRAM_STARTUP_TIMEOUT_S))
        yield GameRun(world, app, states, variables, params) if is_ready else None
    finally:
        stop_program(process)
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
COMMAND_STATES = {"pause": "paused", "resume": "playing"}  # E-T11 and E-T13 README: commands between frames
STREAM_STOP_FRAMES = 2  # a frame the GameWorld thread already took arrives before the test's own frames


def steps_of(runs: list[list]) -> list[bool | str]:
    """[["near", 20], ["pause"], ["resume"], ["on", 15]] -> one is_on_exit value per camera frame, with the
    commands in their place."""
    steps: list[bool | str] = []
    for label, *count in runs:
        if label in COMMAND_STATES:
            steps.append(label)
        elif label in FRAME_LABELS:
            steps += [FRAME_LABELS[label]] * count[0]
        else:
            raise ValueError(f"unknown label {label!r}, use one of {sorted(FRAME_LABELS) + sorted(COMMAND_STATES)}")
    return steps


def frames_in(steps: list[bool | str]) -> list[bool]:
    return [step for step in steps if step not in COMMAND_STATES]


def expected_finish_step(steps: list[bool | str], hold_frames: int) -> int | None:
    """Reference (IF-05 finish rule): the step at which hold_frames frames in a row are on the exit, counted only
    in playing. ASSUMPTION (#98): pause and resume start the count again."""
    on_exit_in_a_row = 0
    is_playing = True
    for number, step in enumerate(steps, start=1):
        if step in COMMAND_STATES:
            is_playing = step == "resume"
            on_exit_in_a_row = 0
        elif is_playing:
            on_exit_in_a_row = on_exit_in_a_row + 1 if step else 0
            if on_exit_in_a_row == hold_frames:
                return number
    return None


def state_after(steps: list[bool | str]) -> str:
    """The state the game must be in after these steps if it has not finished: the state of the last command."""
    commands = [step for step in steps if step in COMMAND_STATES]
    return COMMAND_STATES[commands[-1]] if commands else "playing"


def set_game_variables(run: GameRun, values: dict) -> bool:
    """Send game variables on cs/variables/game. True once GameManager reports every value back; a value outside
    its limits comes back clamped and gives False."""
    run.app.publish(T.cs_variables("game"), values)
    return wait_until(lambda: all(run.variables.get(name) == value for name, value in values.items()),
                      run.params["state_timeout_s"])


def set_exit_hold_frames(run: GameRun, hold_frames: int) -> bool:
    """exit_hold_frames is fixed when a game starts (E.7), so it is set in ready."""
    return set_game_variables(run, {"exit_hold_frames": hold_frames})


def publish_steps(run: GameRun, steps: list[bool | str]) -> bool:
    """Frames at world_rate_hz; a command waits for its state. False if GameManager does not follow a command."""
    period_s = 1.0 / run.params["world_rate_hz"]
    for step in steps:
        if step in COMMAND_STATES:
            send_command(run, step)
            if not wait_for_state(run.states, COMMAND_STATES[step], run.params["state_timeout_s"]):
                return False
            continue
        run.world.publish_ball_frame(step)
        time.sleep(period_s)
    return True


def start_game(run: GameRun) -> bool:
    """ready -> playing; the start cell and the other start conditions come from the world."""
    send_command(run, "start")
    return wait_for_state(run.states, "playing", run.params["state_timeout_s"])


def start_game_with_frames(run: GameRun, game: dict, hold_frames: int) -> bool:
    """A new game with its exit_hold_frames. From here on only the test sends vision/ball, beginning with the
    game's ready_frames, which must not count because they come before start."""
    if not reach_ready(run) or not set_exit_hold_frames(run, hold_frames):
        return False
    run.world.change({"is_ball_publishing": False})
    time.sleep(STREAM_STOP_FRAMES / run.params["world_rate_hz"])
    publish_steps(run, frames_in(steps_of(game.get("ready_frames", []))))
    return start_game(run)


def state_text(run: GameRun) -> str:
    latest = run.states[-1]
    return f"state {latest['state']}, result {latest['result']}"


def is_finished_completed(run: GameRun) -> bool:
    latest = run.states[-1]
    return latest["state"] == "finished" and latest["result"] == "completed"


def check_before_finish(t, run: GameRun, name: str, steps: list[bool | str]) -> bool:
    """Every step before the reference finish frame: the game must not finish on any of them."""
    if not publish_steps(run, steps):
        return t.check(f"{name}: GameManager follows pause and resume", False, state_text(run))
    time.sleep(run.params["settle_s"])
    state = state_after(steps)
    return t.check(f"{name}: still {state} after {len(frames_in(steps))} frames",
                   run.states[-1]["state"] == state, state_text(run))


def check_after_finish(t, run: GameRun, name: str, steps: list[bool | str]) -> None:
    """The frames after the finish frame must not change the result. Commands there are not sent: the game is
    over."""
    frames = frames_in(steps)
    if not frames:
        return
    publish_steps(run, frames)
    time.sleep(run.params["settle_s"])
    t.check(f"{name}: still finished with result completed after {len(frames)} more frames",
            is_finished_completed(run), state_text(run))


def check_finish_game(t, run: GameRun, game: dict) -> None:
    """No finish before the reference frame; finished with result completed on it and after it (E-R8)."""
    name = game["name"]
    hold_frames = game.get("exit_hold_frames", run.params["exit_hold_frames"])
    steps = steps_of(game["frames"])
    finish_step = expected_finish_step(steps, hold_frames)
    if not start_game_with_frames(run, game, hold_frames):
        t.check(name, False, f"could not start the game with exit_hold_frames {hold_frames} ({state_text(run)})")
        return
    steps_before = steps if finish_step is None else steps[:finish_step - 1]
    if not check_before_finish(t, run, name, steps_before) or finish_step is None:
        return
    run.world.publish_ball_frame(True)
    wait_for_state(run.states, "finished", run.params["state_timeout_s"])
    if t.check(f"{name}: finished at frame {len(frames_in(steps[:finish_step]))}",
               is_finished_completed(run), state_text(run)):
        check_after_finish(t, run, name, steps[finish_step:])


@suite.test("E-T11", "Finish", requirement="E-R8")
def e_t11(t):
    params = t.load_json("params.json")
    games = t.load_json("games.json")["games"]
    with running_game_manager(t, params) as run:
        if run is None:
            return
        for game in games:
            check_finish_game(t, run, game)


HEARTBEAT_RATE_HZ = 10  # E-R9, IF-05: game/state at 10 Hz
HEARTBEAT_MAX_GAP_S = 0.2  # E-R9: no gap above 200 ms
# ASSUMPTION (#99): the document gives no tolerance for "10 Hz" (fixtures/E-T12/README.md).
HEARTBEAT_RATE_TOLERANCE_HZ = 0.5
HEARTBEAT_LOG_NAME = "ondos-E-T12-game_state.csv"


class StateArrival(NamedTuple):
    received_s: float  # when the test got the message (Bus clock)
    sent_s: float  # timestamp_s of the message, set by GameManager
    state: str


def log_game_states(run: GameRun, duration_s: float) -> tuple[list[StateArrival], float, float]:
    """Every game/state that arrives in the next duration_s, and the start and end of that window. The retained
    game/state the broker resends on subscribe comes before the window and is left out."""
    arrivals: list[StateArrival] = []
    run.app.subscribe(T.GAME_STATE, lambda topic, msg, t_recv_s:
                      arrivals.append(StateArrival(t_recv_s, msg["timestamp_s"], msg["state"])))
    time.sleep(run.params["settle_s"])
    window_start_s = now_s()
    time.sleep(duration_s)
    window_end_s = now_s()
    in_window = [arrival for arrival in list(arrivals) if window_start_s <= arrival.received_s <= window_end_s]
    return in_window, window_start_s, window_end_s


def write_heartbeat_log(arrivals: list[StateArrival]) -> Path:
    """E-T12 method: the logged timestamps, one row per game/state, kept in the temp folder."""
    log_path = Path(tempfile.gettempdir()) / HEARTBEAT_LOG_NAME
    rows = ["received_s,timestamp_s,state"] + [f"{a.received_s:.6f},{a.sent_s:.6f},{a.state}" for a in arrivals]
    log_path.write_text("\n".join(rows) + "\n", encoding="utf-8")
    return log_path


def largest_gap_s(times_s: list[float]) -> float:
    return max((later - earlier for earlier, later in zip(times_s, times_s[1:])), default=math.inf)


def check_heartbeat(t, arrivals: list[StateArrival], window_start_s: float, window_end_s: float) -> None:
    """E-R9: 10 Hz, and no gap above 200 ms, both as the readers see it (arrival, with the window edges) and in
    GameManager's own timestamps."""
    duration_s = window_end_s - window_start_s
    rate_hz = len(arrivals) / duration_s
    t.check(f"rate {HEARTBEAT_RATE_HZ} Hz ± {HEARTBEAT_RATE_TOLERANCE_HZ}",
            abs(rate_hz - HEARTBEAT_RATE_HZ) <= HEARTBEAT_RATE_TOLERANCE_HZ,
            f"{len(arrivals)} messages in {duration_s:.1f} s = {rate_hz:.2f} Hz")
    received_gap_s = largest_gap_s([window_start_s] + [a.received_s for a in arrivals] + [window_end_s])
    t.check(f"no gap above {HEARTBEAT_MAX_GAP_S * MS_PER_S:.0f} ms on arrival",
            received_gap_s <= HEARTBEAT_MAX_GAP_S, f"largest {received_gap_s * MS_PER_S:.0f} ms")
    sent_gap_s = largest_gap_s([a.sent_s for a in arrivals])
    t.check(f"no gap above {HEARTBEAT_MAX_GAP_S * MS_PER_S:.0f} ms in timestamp_s",
            sent_gap_s <= HEARTBEAT_MAX_GAP_S, f"largest {sent_gap_s * MS_PER_S:.0f} ms")


@suite.test("E-T12", "Heartbeat", requirement="E-R9")
def e_t12(t):
    params = t.load_json("params.json")
    with running_game_manager(t, params) as run:
        if run is None:
            return
        # ASSUMPTION (#99): the game stays in playing while game/state is logged, so every message is a
        # heartbeat under a normal load.
        if not t.check("game playing", reach_ready(run) and start_game(run), state_text(run)):
            return
        arrivals, window_start_s, window_end_s = log_game_states(run, params["duration_s"])
        print(f"game/state log: {write_heartbeat_log(arrivals)}")
        t.check("stays playing while logged", {a.state for a in arrivals} == {"playing"},
                f"states {sorted({a.state for a in arrivals})}")
        check_heartbeat(t, arrivals, window_start_s, window_end_s)


WARNING_MAX_DELAY_S = 0.5  # E-R10: a warning within 0.5 s of its threshold
# ASSUMPTION (#100): the test sees a warning a few ms after GameManager sends it, so a repeat (previous warning +
# cooldown) can come just before the test's own previous arrival + cooldown.
WARNING_EARLY_S = 0.05
# ASSUMPTION (#100): GameManager checks the warnings on every message and at 10 Hz, so a threshold this close to
# the end of a hold may or may not give a warning; there the test accepts both.
WARNING_EDGE_S = 0.15
INTENSITY_START_PCT = 50  # IF-05: intensity_pct = 50 + 50 × min(1, time over the threshold / threshold time)
INTENSITY_RAMP_PCT = 50
# GameManager computes intensity_pct when it sends the warning and the test when it arrives, a few ms later.
INTENSITY_TIME_TOLERANCE_S = 0.1


class Frame(NamedTuple):
    position_mm: tuple[float, float]
    distance_to_exit_cells: int | None  # None: unknown (IF-04)
    is_visible: bool = True


GameItem = Frame | str  # a camera frame, or a command between frames (COMMAND_STATES)


class WarningGamePlay(NamedTuple):
    """What happened in one E-T13 game, in the test's clock (time.monotonic)."""
    start_s: float  # start command sent
    sent_s: list[float]  # each frame or command, just before it was sent
    stop_s: float  # stop command sent
    warnings: list[tuple[str, float, float]]  # (kind, intensity_pct, arrival)
    state_changes: list[str]


class WarningMatch(NamedTuple):
    arrival_s: float
    since_s: float  # start of the hold that gave this warning


def step_frames(start_mm: tuple[float, float], end_mm: tuple[float, float], distance_to_exit_cells: int | None,
                is_visible: bool, duration_s: float, rate_hz: float) -> list[Frame]:
    """The ball moves on a straight line from start_mm to end_mm in duration_s (stays when they are equal)."""
    count = max(1, round(duration_s * rate_hz))
    frames = []
    for number in range(1, count + 1):
        fraction = number / count
        position_mm = (start_mm[0] + (end_mm[0] - start_mm[0]) * fraction,
                       start_mm[1] + (end_mm[1] - start_mm[1]) * fraction)
        frames.append(Frame(position_mm, distance_to_exit_cells, is_visible))
    return frames


def game_items(game: dict, rate_hz: float) -> list[GameItem]:
    """The frames and commands of a games.json game: first the ball at start_mm, then each step moves to to_mm (or
    stays) with its distance (or the last one; null = unknown), visible or not, or sends a command.
    GameManager opens the first still window on its first check after start, at the last ball it has; with the
    first frame at start_mm that ball is start_mm whichever message comes first."""
    position_mm = tuple(game["start_mm"])
    distance = game["start_distance"]
    items: list[GameItem] = [Frame(position_mm, distance)]
    for step in game["steps"]:
        if "command" in step:
            if step["command"] not in COMMAND_STATES:
                raise ValueError(f"unknown command {step['command']!r}, use one of {sorted(COMMAND_STATES)}")
            items.append(step["command"])
            continue
        end_mm = tuple(step.get("to_mm", position_mm))
        distance = step.get("distance", distance)
        items += step_frames(position_mm, end_mm, distance, step.get("visible", True), step["s"], rate_hz)
        position_mm = end_mm
    return items


def publish_items_on_time(run: GameRun, items: list[GameItem]) -> list[float]:
    """Each frame at its planned time (first frame + n / world_rate_hz), not after a fixed sleep, so a step lasts
    as long as in games.json. A command goes at the planned time of the next frame and takes no frame time.
    Returns the send times; it ends one frame period after the last frame."""
    period_s = 1.0 / run.params["world_rate_hz"]
    first_s = time.monotonic()
    sent_s = []
    frame_count = 0
    for item in items:
        time.sleep(max(0.0, first_s + frame_count * period_s - time.monotonic()))
        sent_s.append(time.monotonic())
        if isinstance(item, str):
            send_command(run, item)
            continue
        run.world.publish_ball_frame(position_mm=item.position_mm, distance_to_exit_cells=item.distance_to_exit_cells,
                                     is_visible=item.is_visible)
        frame_count += 1
    end_s = first_s + frame_count * period_s
    time.sleep(max(0.0, end_s - time.monotonic()))
    return sent_s


def play_warning_game(run: GameRun, game: dict, items: list[GameItem], warnings: list) -> WarningGamePlay | None:
    """A new game: the start frame in ready for ready_s, start, the frames and commands, stop. None if ready is
    not reached."""
    if not reach_ready(run):
        return None
    rate_hz = run.params["world_rate_hz"]
    run.world.change({"is_ball_publishing": False})
    time.sleep(STREAM_STOP_FRAMES / rate_hz)
    first_warning = len(warnings)
    first_state = len(run.states)
    start_frame = Frame(tuple(game["start_mm"]), game["start_distance"])
    publish_items_on_time(run, [start_frame] * max(1, round(game.get("ready_s", 0) * rate_hz)))
    start_s = time.monotonic()
    send_command(run, "start")
    sent_s = publish_items_on_time(run, items)
    stop_s = time.monotonic()
    send_command(run, "stop")
    wait_for_state(run.states, "finished", run.params["state_timeout_s"])
    time.sleep(run.params["settle_s"])
    return WarningGamePlay(start_s, sent_s, stop_s, warnings[first_warning:], state_changes(run.states, first_state))


def close_hold(holds: list[tuple[float, float]], since_s: float | None, until_s: float) -> None:
    if since_s is not None:
        holds.append((since_s, until_s))


def still_holds(play: WarningGamePlay, start_mm: tuple[float, float], items: list[GameItem],
                radius_mm: float) -> list[tuple[float, float]]:
    """Reference (IF-05 not_moving): the (since, until) times the ball stays within radius_mm of the position at
    the start of its window. A frame outside the radius starts a new window. The first window starts at start_mm
    (see game_items). No window in paused (IF-05) or while the ball is hidden (IF-04, GameManager reader).
    ASSUMPTION (#188): after resume and after a hidden ball the window starts again; it does not go on."""
    holds = []
    since_s, anchor_mm = play.start_s, start_mm
    last_mm = start_mm
    is_paused = False
    for item, sent_s in zip(items, play.sent_s):
        if isinstance(item, str):
            is_paused = item == "pause"
            close_hold(holds, since_s, sent_s)
            since_s, anchor_mm = (None, anchor_mm) if is_paused else (sent_s, last_mm)
            continue
        last_mm = item.position_mm
        if is_paused:
            continue
        if not item.is_visible:
            close_hold(holds, since_s, sent_s)
            since_s = None
        elif since_s is None:
            since_s, anchor_mm = sent_s, item.position_mm
        elif math.dist(item.position_mm, anchor_mm) > radius_mm:
            holds.append((since_s, sent_s))
            since_s, anchor_mm = sent_s, item.position_mm
    close_hold(holds, since_s, play.stop_s)
    return holds


def is_away(frame: Frame, best: int) -> bool:
    return frame.is_visible and frame.distance_to_exit_cells is not None and frame.distance_to_exit_cells > best


def away_holds(play: WarningGamePlay, start_distance: int, items: list[GameItem]) -> list[tuple[float, float]]:
    """Reference (IF-05 away_from_exit): the (since, until) times distance_to_exit_cells stays larger than the
    best (smallest) distance of the game so far. An unknown distance or a hidden ball ends the hold; no hold in
    paused. ASSUMPTION (#188): after resume the hold starts again."""
    holds = []
    best = start_distance
    since_s = None
    last_frame = Frame((0.0, 0.0), start_distance)
    is_paused = False
    for item, sent_s in zip(items, play.sent_s):
        if isinstance(item, str):
            is_paused = item == "pause"
            close_hold(holds, since_s, sent_s)
            since_s = sent_s if not is_paused and is_away(last_frame, best) else None
            continue
        last_frame = item
        if is_paused:
            continue
        if not is_away(item, best):
            close_hold(holds, since_s, sent_s)
            since_s = None
            if item.is_visible and item.distance_to_exit_cells is not None:
                best = item.distance_to_exit_cells
        elif since_s is None:
            since_s = sent_s
    close_hold(holds, since_s, play.stop_s)
    return holds


def take_arrival(arrivals: list[float], expected_s: float) -> float | None:
    """The first unused warning in [expected - WARNING_EARLY_S, expected + WARNING_MAX_DELAY_S], removed."""
    for arrival_s in arrivals:
        if expected_s - WARNING_EARLY_S <= arrival_s <= expected_s + WARNING_MAX_DELAY_S:
            arrivals.remove(arrival_s)
            return arrival_s
    return None


def match_warnings(holds: list[tuple[float, float]], threshold_s: float, cooldown_s: float,
                   arrivals: list[float], start_s: float) -> tuple[list[WarningMatch], list[str]]:
    """Reference: a warning is due threshold_s into a hold, again every cooldown_s while it lasts (IF-05). Returns
    the matched warnings and what is missing or unexpected, as times from the start command.
    ASSUMPTION (#100): IF-05 says "repeated at most every warning_cooldown_s"; a warning repeats each cooldown
    while the hold lasts."""
    unused = sorted(arrivals)
    matches, problems = [], []
    last_s = None
    for since_s, until_s in holds:
        while True:
            expected_s = since_s + threshold_s if last_s is None else max(since_s + threshold_s, last_s + cooldown_s)
            if expected_s >= until_s + WARNING_EARLY_S:
                break
            arrival_s = take_arrival(unused, expected_s)
            if arrival_s is not None:
                matches.append(WarningMatch(arrival_s, since_s))
                last_s = arrival_s
                continue
            if expected_s >= until_s - WARNING_EDGE_S:
                break
            problems.append(f"none within {WARNING_MAX_DELAY_S} s of {expected_s - start_s:.2f} s")
            last_s = expected_s
    problems += [f"unexpected at {arrival_s - start_s:.2f} s" for arrival_s in unused]
    return matches, problems


def intensity_problems(matches: list[WarningMatch], intensities: dict[float, float], threshold_s: float) -> list[str]:
    """IF-05 intensity_pct from the hold time at arrival, within INTENSITY_TIME_TOLERANCE_S of the ramp."""
    tolerance_pct = INTENSITY_RAMP_PCT * INTENSITY_TIME_TOLERANCE_S / threshold_s
    problems = []
    for match in matches:
        time_over_s = max(0.0, match.arrival_s - match.since_s - threshold_s)
        expected_pct = INTENSITY_START_PCT + INTENSITY_RAMP_PCT * min(1.0, time_over_s / threshold_s)
        actual_pct = intensities[match.arrival_s]
        if abs(actual_pct - expected_pct) > tolerance_pct:
            problems.append(f"{actual_pct:.0f} %, expected {expected_pct:.0f} % ± {tolerance_pct:.0f}")
    return problems


def check_warning_kind(t, name: str, kind: str, play: WarningGamePlay, holds: list[tuple[float, float]],
                       threshold_s: float, cooldown_s: float) -> None:
    received = [(arrival_s, intensity) for got_kind, intensity, arrival_s in play.warnings if got_kind == kind]
    intensities = dict(received)
    matches, problems = match_warnings(holds, threshold_s, cooldown_s, list(intensities), play.start_s)
    delays = ", ".join(f"{m.arrival_s - play.start_s:.2f} s" for m in matches) or "none"
    t.check(f"{name}: {kind} ({len(matches)} on time)", not problems, "; ".join([f"at {delays}"] + problems))
    if matches:
        problems = intensity_problems(matches, intensities, threshold_s)
        t.check(f"{name}: {kind} intensity_pct", not problems, "; ".join(problems))


def check_warning_game(t, run: GameRun, game: dict, warnings: list) -> None:
    """Every warning within 0.5 s of its threshold, and no other warning (E-R10)."""
    name = game["name"]
    variables = run.params["variables"]
    items = game_items(game, run.params["world_rate_hz"])
    play = play_warning_game(run, game, items, warnings)
    if play is None:
        t.check(name, False, "could not bring the game to ready")
        return
    expected_states = ["playing"] + [COMMAND_STATES[item] for item in items if isinstance(item, str)] + ["finished"]
    if not t.check(f"{name}: states until stop", play.state_changes == expected_states,
                   f"states {play.state_changes}, expected {expected_states}"):
        return
    still = still_holds(play, tuple(game["start_mm"]), items, variables["not_moving_radius_mm"])
    away = away_holds(play, game["start_distance"], items)
    cooldown_s = variables["warning_cooldown_s"]
    check_warning_kind(t, name, "not_moving", play, still, variables["not_moving_time_s"], cooldown_s)
    check_warning_kind(t, name, "away_from_exit", play, away, variables["away_hold_time_s"], cooldown_s)


@suite.test("E-T13", "Warnings", requirement="E-R10")
def e_t13(t):
    params = t.load_json("params.json")
    games = t.load_json("games.json")["games"]
    with running_game_manager(t, params) as run:
        if run is None:
            return
        warnings: list[tuple[str, float, float]] = []
        run.app.subscribe(T.GAME_WARNING, lambda topic, msg, t_recv_s:
                          warnings.append((msg["kind"], msg["intensity_pct"], time.monotonic())))
        if not t.check("GameManager takes the warning variables", set_game_variables(run, params["variables"]),
                       f"reported {run.variables}"):
            return
        for game in games:
            check_warning_game(t, run, game, warnings)


# E-T14: the two fields of each topic the Twin draws from, moved on a circle by the fixture.
E_T14_MOVING_FIELDS = {
    T.VISION_BALL: ("x_mm", "y_mm"),
    T.PLATFORM_STATE: ("tilt_x_deg", "tilt_y_deg"),
}


def e_t14_fixture_lines(params: dict) -> list[dict]:
    """The example maze first, so the Twin can draw the ball, then vision/ball and platform/state on slow circles of
    circle_radius. The ball circles around the centre of the maze's start cell, so it does not run through a wall;
    the plate tilts around level."""
    maze = example_payload(T.VISION_MAZE)
    centres = {
        T.VISION_BALL: (maze["origin_x_mm"] + (maze["start_cell"]["col"] + 0.5) * maze["cell_size_mm"],
                        maze["origin_y_mm"] + (maze["start_cell"]["row"] + 0.5) * maze["cell_size_mm"]),
        T.PLATFORM_STATE: (0.0, 0.0),
    }
    lines = [{"t_s": 0.0, "topic": T.VISION_MAZE, "msg": maze}]
    for topic, rate_hz in params["publish_rates_hz"].items():
        x_field, y_field = E_T14_MOVING_FIELDS[topic]
        centre_x, centre_y = centres[topic]
        radius = params["circle_radius"][topic]
        payload = example_payload(topic)
        for i in range(int(params["play_duration_s"] * rate_hz)):
            t_s = i / rate_hz  # one message every 1 / rate_hz seconds
            # x follows sin and y follows cos of the same phase, so the point runs on a circle. One turn takes
            # FIXTURE_PERIOD_S.
            phase = 2 * math.pi * t_s / FIXTURE_PERIOD_S
            msg = {**payload, x_field: centre_x + radius * math.sin(phase), y_field: centre_y + radius * math.cos(phase)}
            lines.append({"t_s": t_s, "topic": topic, "msg": msg})
    return lines


def nearest_rank_percentile(values: list[float], percent: float) -> float:
    """The smallest value that at least `percent` % of the values are not above (nearest-rank method)."""
    ordered = sorted(values)
    rank = max(math.ceil(percent / 100 * len(ordered)), 1)
    return ordered[rank - 1]


def frame_delays_ms(frame: dict) -> list[float]:
    """The message-to-screen delay of each message a frame drew first: its end (drawn_s) minus the message's
    envelope timestamp_s (sent_s). Both are on the bus clock, as ageS uses it."""
    return [(frame["drawn_s"] - sent_s) * MS_PER_S for sent_s in frame["sent_s"]]


def worst_delay_per_second(frames: list[dict], start_s: float) -> list[float]:
    """The largest delay of each whole second of the run, as the Twin shows it in its corner."""
    worst: dict[int, float] = {}
    for frame in frames:
        delays_ms = frame_delays_ms(frame)
        if not delays_ms:
            continue
        second = int(frame["t_s"] - start_s)
        worst[second] = max(worst.get(second, 0.0), *delays_ms)
    return list(worst.values())


def print_display_hz(log: list[dict]) -> None:
    """The refresh rate of the screen the window was on last (written by the main process): it limits the frame rate."""
    rates_hz = [line["display_hz"] for line in log if "display_hz" in line]
    known = bool(rates_hz) and rates_hz[-1] > 0
    print(f"  INFO  screen refresh rate {rates_hz[-1]:g} Hz" if known else "  INFO  screen refresh rate unknown")


def check_twin_frames(t, frames: list[dict], start_s: float, end_s: float, params: dict) -> None:
    """The E-R6 checks of the Twin: frame rate and message-to-screen delay."""
    if not t.check("Twin drew frames while the fixture played", bool(frames), f"{len(frames)} frames"):
        return
    # Over the whole measured time, so a pause in the drawing (another tab, a hidden window) lowers the rate.
    fps = len(frames) / (end_s - start_s - params["settle_s"])
    t.check("mean frame rate", fps >= params["min_fps"], f"{fps:.1f} FPS, at least {params['min_fps']}")
    delays_ms = [delay_ms for frame in frames for delay_ms in frame_delays_ms(frame)]
    if not t.check("frames drew new messages", bool(delays_ms), f"{len(delays_ms)} delays measured"):
        return
    percent = params["delay_percentile"]
    delay_ms = nearest_rank_percentile(delays_ms, percent)
    worst_ms = worst_delay_per_second(frames, start_s)
    # ASSUMPTION (agreed in #101): "<= 20 ms" of E-R6 is checked on this percentile of all delays, not the worst one.
    t.check(f"message-to-screen delay, {percent}th percentile", delay_ms <= params["max_delay_ms"],
            f"{delay_ms:.1f} ms, at most {params['max_delay_ms']}; worst per second "
            f"{min(worst_ms):.0f}-{max(worst_ms):.0f} ms, {len(delays_ms)} delays")


@suite.test("E-T14", "3D Twin", requirement="E-R6")
def e_t14(t):
    params = t.load_json("params.json")
    log_path = MODULE_DIR / params["twin_log_path"]
    t.checklist([f"App started with ONDOS_TWIN_LOG={log_path} and the Twin panel is shown, window visible"])
    if not all(c.ok for c in t.checks):
        return
    lines = e_t14_fixture_lines(params)
    start_s, end_s = play_lines(t, lines)
    time.sleep(params["tail_s"])  # the last messages are drawn a moment after they were played
    log = read_test_log(log_path, "ONDOS_TWIN_LOG")
    print_display_hz(log)
    all_frames = [line for line in log if "sent_s" in line and start_s <= line["t_s"] <= end_s + params["tail_s"]]
    # The maze is not a Twin message with a delay; every other fixture line is one.
    played = sum(1 for line in lines if line["topic"] != T.VISION_MAZE)
    drawn = sum(len(frame["sent_s"]) for frame in all_frames)
    t.check("every played message was drawn", drawn >= played, f"{drawn} of {played} drawn")
    # The first settle_s are left out: the maze is built and the first messages arrive (see README).
    frames = [frame for frame in all_frames if start_s + params["settle_s"] <= frame["t_s"] <= end_s]
    check_twin_frames(t, frames, start_s, end_s, params)


# Topics the platform bridge turns into serial packets (IF-02): game/state -> HostState, game/warning -> Warning,
# ai|control/target_tilt -> TargetTilt. E-T15 checks what reaches them; the bridge itself is A's (A-R3, A-T3).
E_T15_BRIDGE_INPUTS = (T.GAME_STATE, T.GAME_WARNING, T.AI_TARGET_TILT, T.CONTROL_TARGET_TILT)
# game/state fields a replayed message could change if GameManager took it (elapsed_s and progress_pct move on alone).
E_T15_GAME_FIELDS = ("state", "mode", "game_id", "maze_id", "result", "cell", "distance_to_exit_cells")
# The programs the test runs in each phase, as sys/online/<program> shows them to the replay tool.
E_T15_LIVE_PROGRAMS = {"vision", "bridge", GAME_MANAGER_PROGRAM, RECORDER_PROGRAM, "cs_app"}
E_T15_OFFLINE_IN_PHASE_2 = {"vision", "bridge"}  # GameWorld stands in for both and goes offline together


class ReplayPhase(NamedTuple):
    name: str
    online: set[str]


def expected_replay_counts(lines: list[dict], online: set[str]) -> tuple[dict[str, int], int]:
    """Reference (design document, playback tool): which recorded lines the replay tool publishes. It never plays
    game/state, cs/* or sys/online/*, and skips a topic while its real writer is online. Returns the published count
    per topic and the number skipped."""
    sent: dict[str, int] = {}
    skipped = 0
    for line in lines[1:]:  # line 1 is the IF-09 header
        topic = line["topic"]
        if not Replayer.is_replayable(topic):
            continue
        if T.topic_info(topic)["writer"] in online:
            skipped += 1
        else:
            sent[topic] = sent.get(topic, 0) + 1
    return sent, skipped


def watch_bridge_inputs(app: Bus) -> list[tuple[str, dict]]:
    """Every message on the bridge's input topics, replayed ones included, as (topic, msg)."""
    seen: list[tuple[str, dict]] = []
    for topic in E_T15_BRIDGE_INPUTS:
        app.subscribe(topic, lambda topic, msg, t_recv_s: seen.append((topic, msg)), accept_replay=True)
    return seen


def game_fields(msg: dict) -> dict:
    return {field: msg.get(field) for field in E_T15_GAME_FIELDS}


def check_bridge_inputs(t, label: str, seen: list[tuple[str, dict]], expected_sent: dict[str, int]) -> None:
    """E-R11, bridge side: everything replayed that reaches the bridge's topics says writer = replay, so the bridge
    drops it (A-R3); nothing else on these topics comes from anyone but the topic's real writer."""
    replayed: dict[str, int] = {}
    others = []
    for topic, msg in seen:
        if msg.get("writer") == REPLAY_WRITER:
            replayed[topic] = replayed.get(topic, 0) + 1
        elif msg.get("writer") != T.topic_info(topic)["writer"]:
            others.append(f"{topic} from {msg.get('writer')}")
    expected = {topic: count for topic, count in expected_sent.items() if topic in E_T15_BRIDGE_INPUTS}
    t.check(f"{label}: replayed messages on the bridge's topics all say writer = replay", replayed == expected,
            f"writer = replay per topic {replayed}, expected {expected}")
    t.check(f"{label}: no other writer on the bridge's topics", not others, "; ".join(others[:5]))


def check_game_unchanged(t, label: str, before: dict, states: list[dict]) -> None:
    """E-R11, GameManager side: no game/state during the replay differs from the one before it."""
    changed = [game_fields(msg) for msg in states if game_fields(msg) != game_fields(before)]
    if changed:
        detail = f"before {game_fields(before)}, then {changed[0]}"
    else:
        detail = f"{len(states)} game/state compared" if states else "no game/state received"
    t.check(f"{label}: GameManager's game/state did not change", bool(states) and not changed, detail)


def run_replay_phase(t, run: GameRun, seen: list[tuple[str, dict]], phase: ReplayPhase) -> None:
    """Replay the recording with the replay tool while the live game goes on, then compare."""
    lines = t.load_jsonl("replay.jsonl")
    expected_sent, expected_skipped = expected_replay_counts(lines, phase.online)
    states_from, seen_from = len(run.states), len(seen)
    before = run.states[-1]
    replayed = replay_file(t, t.path("replay.jsonl"), run.params["replay_speed"])
    time.sleep(run.params["settle_s"])  # the last replayed messages and the game/state after them arrive
    t.check(f"{phase.name}: replay tool published the lines whose writer is offline",
            replayed.sent == sum(expected_sent.values()) and replayed.skipped == expected_skipped,
            f"sent {replayed.sent}, skipped {replayed.skipped}; "
            f"expected {sum(expected_sent.values())} and {expected_skipped}")
    check_bridge_inputs(t, phase.name, seen[seen_from:], expected_sent)
    check_game_unchanged(t, phase.name, before, run.states[states_from:])


def start_playing(t, run: GameRun) -> bool:
    """ready (after startup) -> set_mode -> start: a live game the replayed target tilts would match."""
    timeout_s = run.params["state_timeout_s"]
    send_command(run, "set_mode", run.params["mode"])
    is_playing = wait_for_state(run.states, "ready", timeout_s, run.params["mode"])
    if is_playing:
        send_command(run, "start")
        is_playing = wait_for_state(run.states, "playing", timeout_s)
    return t.check(f"GameManager plays in {run.params['mode']} mode", is_playing,
                   f"game/state is {game_fields(run.states[-1]) if run.states else None}")


def check_live_recording(t, recordings: Path, states: list[dict], replay_lines: list[dict]) -> None:
    """E-R11, live recording: one file per live game only, and no replayed row or replayed maze in it."""
    live_games = {msg["game_id"] for msg in states if msg["game_id"]}
    files = {path.stem for path in recordings.glob("*.jsonl")}
    t.check("recording files belong to the live games only", bool(files) and files <= live_games,
            f"files {sorted(files)}, live games {sorted(live_games)}")
    replay_mazes = {line["msg"]["maze_id"] for line in replay_lines[1:] if line["topic"] == T.VISION_MAZE}
    live_mazes = {msg["maze_id"] for msg in states}
    foreign = []
    for path in recordings.glob("*.jsonl"):
        for row in recording_rows(path)[1:]:
            msg = row.get("msg") if isinstance(row.get("msg"), dict) else {}
            if msg.get("writer") == REPLAY_WRITER or msg.get("maze_id") in replay_mazes - live_mazes:
                foreign.append(f"{path.name}: {row.get('topic')} from {msg.get('writer')}")
    t.check("no replayed row in the live recording", not foreign, "; ".join(foreign[:5]))


@suite.test("E-T15", "Safe replay", requirement="E-R11")
def e_t15(t):
    params = t.load_json("params.json")
    replay_lines = t.load_jsonl("replay.jsonl")
    with tempfile.TemporaryDirectory(prefix="ondos-e-t15-") as folder_name:
        folder = Path(folder_name)
        clear_game_topics(t)  # before Recorder starts, so it opens no file for a game of an earlier run
        recorder = start_recorder(t, folder)
        try:
            with running_game_manager(t, params) as run:
                if run is None:
                    return
                seen = watch_bridge_inputs(run.app)
                if not start_playing(t, run):
                    return
                time.sleep(params["settle_s"])
                run_replay_phase(t, run, seen, ReplayPhase("phase 1 (live game)", E_T15_LIVE_PROGRAMS))
                run.world.close()  # Vision and the platform stop: the replay tool now plays their topics too
                if not t.check("GameManager pauses when Vision and the platform stop",
                               wait_for_state(run.states, "paused", params["state_timeout_s"])):
                    return
                time.sleep(params["settle_s"])  # cell and distance become unknown once the last ball sample is old
                run_replay_phase(t, run, seen, ReplayPhase("phase 2 (Vision and platform offline)",
                                                           E_T15_LIVE_PROGRAMS - E_T15_OFFLINE_IN_PHASE_2))
                check_live_recording(t, folder / "recordings", run.states, replay_lines)
        finally:
            report_log_on_failure(t, RECORDER_PROGRAM, stop_program(recorder))


# E-T16 builds the programs it starts with the presets of CMakePresets.json, in the folders where the tests look.
E_T16_CONFIGURE_PRESET = "windows-msvc" if os.name == "nt" else "linux-gcc-release"
E_T16_BUILD_PRESET = "windows-release" if os.name == "nt" else "linux-gcc-release"
E_T16_CPP_TESTS_TARGET = "control_station_run_test"
E_T16_BUILD_TARGETS = (APP_PROGRAM, GAME_MANAGER_PROGRAM, RECORDER_PROGRAM, REPLAY_PROGRAM, E_T16_CPP_TESTS_TARGET)
E_T16_CPP_RUN_TEST = (MODULE_DIR.parent / "build" / E_T16_CONFIGURE_PRESET / "control-station" / "cpp"
                      / ("Release/run_test.exe" if os.name == "nt" else "run_test"))
E_T16_CPP_TESTS = ("E-T2", "E-T3", "E-T4", "E-T5")  # their Python versions test the TypeScript app
E_T16_OUTPUT_TAIL_LINES = 15  # how much of a failed build's output the FAIL line shows


def run_build_step(t, name: str, command: list[str], timeout_s: float) -> bool:
    try:
        result = subprocess.run(command, cwd=MODULE_DIR.parent, capture_output=True, text=True,
                                encoding="utf-8", errors="replace", timeout=timeout_s, check=False)
    except subprocess.TimeoutExpired:
        return t.check(name, False, f"not done after {timeout_s} s")
    tail = "\n".join((result.stdout + result.stderr).strip().splitlines()[-E_T16_OUTPUT_TAIL_LINES:])
    return t.check(name, result.returncode == 0,
                   "" if result.returncode == 0 else f"exit code {result.returncode}:\n{tail}")


def check_build(t, timeout_s: float) -> bool:
    """E-T16 step 1: the app and the programs the tests start build on this system."""
    other_folder = os.environ.get(CPP_FOLDER_ENV)
    if not t.check(f"{CPP_FOLDER_ENV} is not set", not other_folder,
                   f"it is {other_folder}: the tests would not start the programs this test builds"
                   if other_folder else ""):
        return False
    cmake = shutil.which("cmake")
    if not t.check("cmake is found", cmake is not None,
                   "" if cmake else "install CMake; on Windows, use the Developer PowerShell for VS 2022"):
        return False
    return (run_build_step(t, "the build is configured", [cmake, "--preset", E_T16_CONFIGURE_PRESET], timeout_s)
            and run_build_step(t, "the programs build", [cmake, "--build", "--preset", E_T16_BUILD_PRESET, "--target",
                                                         *E_T16_BUILD_TARGETS], timeout_s))


def wait_for_layout(log_path: Path, after_s: float) -> dict | None:
    """The layout line the app logged after after_s. The app logs it before its bus connects, so it is there once
    the app is online."""
    deadline_s = time.time() + APP_LOG_PROBE_S
    while time.time() < deadline_s:
        if log_path.exists():
            lines = [line for line in read_test_log(log_path, UI_LOG_ENV)
                     if line.get("kind") == "layout" and line["t_s"] >= after_s]
            if lines:
                return lines[-1]
        time.sleep(LOG_POLL_INTERVAL_S)
    return None


def check_controls(t, name: str, expected: list[str], shown: list[str]) -> None:
    t.check(name, shown == expected, "" if shown == expected else f"expected {expected}, the app shows {shown}")


def check_layout(t, log_path: Path, expected: dict) -> None:
    """E-T16 step 2: the app shows the panels and controls of layout.json, in the same order."""
    running = programs_online(t, (APP_PROGRAM, *PROGRAMS_NOT_ALLOWED))
    if not t.check("no other station program is running", not running,
                   f"close first: {', '.join(running)}" if running else ""):
        return
    log_path.parent.mkdir(parents=True, exist_ok=True)
    started_s = time.time()
    app = start_program(t, APP_PROGRAM, [str(cpp_program(APP_PROGRAM)), broker_url(t)], MODULE_DIR,
                        env={**os.environ, UI_LOG_ENV: str(log_path)})
    try:
        layout = wait_for_layout(log_path, started_s)
    finally:
        report_log_on_failure(t, APP_PROGRAM, stop_program(app))
    if not t.check("the app logs its panels and controls", layout is not None,
                   "" if layout else f"no layout line in {log_path}"):
        return
    check_controls(t, "top bar controls", expected["top_bar"], layout["top_bar"])
    # Lists, not a dict by title, so two panels with the same title stay two panels.
    shown_panels = layout["panels"]
    check_controls(t, "panels, in order", [panel["title"] for panel in expected["panels"]],
                   [panel["title"] for panel in shown_panels])
    for i, panel in enumerate(expected["panels"]):
        is_same_panel = i < len(shown_panels) and shown_panels[i]["title"] == panel["title"]
        check_controls(t, f"{panel['title']} panel controls", panel["controls"],
                       shown_panels[i]["controls"] if is_same_panel else [])


def module_test_command(t, test_id: str) -> list[str]:
    python_runner = [sys.executable, "-u", str(MODULE_DIR / "run_test.py")]
    program = [str(E_T16_CPP_RUN_TEST)] if test_id in E_T16_CPP_TESTS else python_runner
    return [*program, test_id, "--host", t.host, "--port", str(t.port)]


def run_module_tests(t, test_ids: list[str]) -> None:
    """E-T16 step 3: the other tests of the module, each in its own process, as a person runs it. Their output goes
    straight to this window, so the manual checks of some of them can still be answered."""
    for test_id in test_ids:
        if test_id == t.test_id or test_id not in suite.tests:
            t.check(f"{test_id} passes", False, "not a test E-T16 can run: see params.json")
            continue
        print(f"\n----- {test_id} -----", flush=True)
        result = subprocess.run(module_test_command(t, test_id), cwd=MODULE_DIR, check=False)
        print(f"----- end of {test_id} -----\n", flush=True)
        t.check(f"{test_id} passes", result.returncode == 0,
                "" if result.returncode == 0 else "not implemented" if result.returncode == 2 else "it failed: see above")


def e_t16_params_problems(params: dict) -> list[str]:
    """What is missing or wrong in E-T16's params.json, so the test ends with a FAIL line, not a traceback."""
    problems = []
    tests = params.get("tests")
    if not (isinstance(tests, list) and tests and all(isinstance(test_id, str) for test_id in tests)):
        problems.append("tests must be a list of test ids")
    if not isinstance(params.get("ui_log_path"), str):
        problems.append("ui_log_path must be a path")
    timeout_s = params.get("build_timeout_s")
    if isinstance(timeout_s, bool) or not isinstance(timeout_s, (int, float)) or timeout_s <= 0:
        problems.append("build_timeout_s must be a number of seconds above 0")
    return problems


@suite.test("E-T16", "Windows and Linux", requirement="E-R12")
def e_t16(t):
    params = t.load_json("params.json")
    expected_layout = t.load_json("layout.json")
    problems = e_t16_params_problems(params)
    if not t.check("params.json can be used", not problems, "; ".join(problems)):
        return
    tests = params["tests"]
    # The same fixture files on both systems: when each system matches them, the two match each other (E-R12).
    print(f"  system: {host_platform.system()} {host_platform.release()}, Python {host_platform.python_version()}")
    if not check_build(t, params["build_timeout_s"]):
        return
    # One broker for the whole run: some of the tests need one and do not start it themselves (E-T10).
    broker = start_broker_if_needed(t)
    try:
        check_layout(t, MODULE_DIR / params["ui_log_path"], expected_layout)
        run_module_tests(t, tests)
    finally:
        if broker is not None:
            kill_process_tree(broker)


if __name__ == "__main__":
    suite.main()
