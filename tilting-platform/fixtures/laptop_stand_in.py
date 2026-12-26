"""Stands in for the laptop around the platform bridge in the A tests.

The test starts the real bridge (BridgeProcess) on the board's serial port, or on tools/pretend_esp32.py with
socket://127.0.0.1:7000. LaptopStandIn then plays the programs the bridge listens to: GameManager (game/state at a
fixed rate, with any state, mode, maze_id and age) and the controller (target tilts, live or as replay). It records
every platform/state with the time it arrived, and the bridge's platform/variables_spec.

GameManager and the controllers must not run during the test: the stand-in is their only writer.

The bridge started is the C++ one (platform_bridge), from the Release folder of the build. ONDOS_CPP_FOLDER names
another folder, relative to the repository like cpp_folder of the launcher. Each test gives the bridge a variables file
of its own in the temp folder, so it starts with the defaults and does not touch the station's values.

ONDOS_BRIDGE_CMD replaces the whole command, for example in PowerShell:

    $env:ONDOS_BRIDGE_CMD = '"C:/path/platform_bridge.exe" --config "C:/path/test_config.json"'

The text is split like a shell would (quotes for a path with spaces; write the path with a forward slash, because the
split reads a backslash as an escape). The test adds --port, --broker-host and --broker-port (and --inject) to either.
"""
import os
import shlex
import subprocess
import tempfile
import threading
import time
from pathlib import Path

from shared import topics as T
from shared.bus import Bus

MODULE_DIR = Path(__file__).resolve().parents[1]
BRIDGE_CMD_ENV = "ONDOS_BRIDGE_CMD"  # replaces the whole command of the bridge
# Folder of the C++ programs, relative to the repository like cpp_folder of the launcher; the variable names another.
CPP_FOLDER_ENV = "ONDOS_CPP_FOLDER"
DEFAULT_CPP_FOLDER = f"build/{'windows-msvc' if os.name == 'nt' else 'linux-gcc-release'}/bin/Release"

GAME_MANAGER, CONTROLLER, REPLAY = "game_manager", "auto_controller", "replay"
GAME_ID = "20261204-140500"
MODEL_VERSION = "a-t3"  # ai/target_tilt needs one; the bridge does not read it


def bridge_program() -> Path:
    """The built C++ bridge, in ONDOS_CPP_FOLDER or the Release folder of this system."""
    folder = MODULE_DIR.parent / (os.environ.get(CPP_FOLDER_ENV) or DEFAULT_CPP_FOLDER)
    executable = folder / ("platform_bridge.exe" if os.name == "nt" else "platform_bridge")
    if not executable.is_file():
        raise AssertionError(f"{executable} is missing: build the C++ programs (tilting-platform/README.md), "
                             f"or set {CPP_FOLDER_ENV} to their folder")
    return executable


def bridge_command(test_id: str) -> list[str]:
    """ONDOS_BRIDGE_CMD split into words, or the C++ bridge with a fresh variables file when it is not set or empty."""
    text = os.environ.get(BRIDGE_CMD_ENV, "").strip()
    if text:
        return shlex.split(text)
    variables_file = Path(tempfile.gettempdir()) / f"ondos-{test_id}-bridge-config.json"
    variables_file.unlink(missing_ok=True)  # values left by an earlier run
    return [str(bridge_program()), "--config", str(variables_file)]


class BridgeProcess:
    """The real bridge as a child process (platform_bridge, or ONDOS_BRIDGE_CMD); its log goes to the temp folder."""

    def __init__(self, serial_port: str, host: str, port: int, test_id: str, inject_path: Path | None = None) -> None:
        self.args = [*bridge_command(test_id), "--port", serial_port, "--broker-host", host, "--broker-port", str(port)]
        if inject_path is not None:
            self.args += ["--inject", str(inject_path)]
        self.log_path = Path(tempfile.gettempdir()) / f"ondos-{test_id}-bridge.log"
        self.process = None
        self._log = None

    def start(self) -> None:
        self._log = open(self.log_path, "w", encoding="utf-8")
        repo_root = str(MODULE_DIR.parent)  # for `import shared` in the child
        env = {**os.environ, "PYTHONPATH": os.pathsep.join(filter(None, [repo_root, os.environ.get("PYTHONPATH")]))}
        self.process = subprocess.Popen(self.args, cwd=MODULE_DIR, env=env, stdout=self._log, stderr=subprocess.STDOUT)

    def has_exited(self) -> bool:
        return self.process is not None and self.process.poll() is not None

    def stop(self) -> None:
        if self.process is not None and self.process.poll() is None:
            self.process.terminate()
            try:
                self.process.wait(5)
            except subprocess.TimeoutExpired:
                self.process.kill()
        if self._log is not None:
            self._log.close()


class LaptopStandIn:
    def __init__(self, host: str, port: int, game_state_rate_hz: float) -> None:
        self.game_manager = Bus(GAME_MANAGER, host, port)
        self.controller = Bus(CONTROLLER, host, port)
        self.replay = Bus(REPLAY, host, port)
        self.period_s = 1.0 / game_state_rate_hz

        self.lock = threading.Lock()
        self.platform_states = []  # (time it arrived, message)
        self.variables_spec = None
        self.game = None           # game/state fields, None = send nothing
        self.game_age_s = 0.0
        self.ball_seq = 0
        self._stop = threading.Event()
        self._heartbeat = threading.Thread(target=self._send_game_state, daemon=True)

    # ---- set up / tear down
    def start(self) -> None:
        for bus in (self.game_manager, self.controller, self.replay):
            bus.connect()
        self.game_manager.subscribe(T.PLATFORM_STATE, self._on_platform_state)
        self.game_manager.subscribe(T.variables_spec("platform"), self._on_variables_spec)
        self._heartbeat.start()

    def close(self) -> None:
        """Also safe after a start() that failed halfway."""
        self._stop.set()
        if self._heartbeat.is_alive():
            self._heartbeat.join(1.0)
        if self.game_manager.is_connected():
            self.game_manager.clear_retained(T.GAME_STATE)  # leave no retained playing behind
        for bus in (self.game_manager, self.controller, self.replay):
            bus.close()

    # ---- GameManager
    def set_game(self, state: str, mode: str, maze_id: str, age_ms: float = 0.0) -> None:
        """From the next heartbeat on, game/state has these values and a timestamp_s age_ms in the past."""
        with self.lock:
            self.game = {
                "state": state, "mode": mode, "game_id": GAME_ID, "maze_id": maze_id, "elapsed_s": 0.0,
                "cell": {"row": 0, "col": 0}, "distance_to_exit_cells": 4, "progress_pct": 0.0, "result": "none",
            }
            self.game_age_s = age_ms / 1000

    def _send_game_state(self) -> None:
        next_s = time.monotonic()
        while not self._stop.is_set():
            with self.lock:
                game, age_s = self.game, self.game_age_s
            if game is not None:
                msg = {**self.game_manager.envelope(T.GAME_STATE), **game}
                msg["timestamp_s"] -= age_s  # an outdated game/state: sent now, stamped in the past
                self.game_manager.publish_raw(T.GAME_STATE, msg)
            next_s += self.period_s
            self._stop.wait(max(0.0, next_s - time.monotonic()))

    # ---- the controller
    def send_target(self, topic: str, x_deg: float, y_deg: float, maze_id: str, writer: str) -> None:
        fields = {"target_tilt_x_deg": x_deg, "target_tilt_y_deg": y_deg, "ball_seq": self.ball_seq, "maze_id": maze_id}
        if topic == T.AI_TARGET_TILT:
            fields["model_version"] = MODEL_VERSION
        self.ball_seq += 1
        bus = self.replay if writer == REPLAY else self.controller
        bus.publish(topic, fields)

    # ---- what the bridge publishes
    def _on_platform_state(self, topic: str, msg: dict, t_recv: float) -> None:
        with self.lock:
            self.platform_states.append((t_recv, msg))

    def _on_variables_spec(self, topic: str, msg: dict, t_recv: float) -> None:
        with self.lock:
            self.variables_spec = msg

    def platform_states_between(self, t0: float, t1: float) -> list[dict]:
        with self.lock:
            return [m for t, m in self.platform_states if t0 <= t <= t1]

    def latest_platform_state(self) -> dict | None:
        with self.lock:
            return self.platform_states[-1][1] if self.platform_states else None

    def platform_variable(self, name: str):
        """The value the bridge reports in platform/variables_spec (the value it sent to the board)."""
        with self.lock:
            spec = self.variables_spec
        if spec is None:
            return None
        return next((v["value"] for v in spec["variables"] if v["name"] == name), None)

    def wait_for(self, condition, timeout_s: float) -> bool:
        """Wait until condition(latest platform/state) is true."""
        end = time.monotonic() + timeout_s
        while time.monotonic() < end:
            msg = self.latest_platform_state()
            if msg is not None and condition(msg):
                return True
            time.sleep(0.02)
        return False
