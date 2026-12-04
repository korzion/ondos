"""Maze demo of A · Tilting Platform, through the bridge (IF-02 over MQTT).

    python demo_maze.py                      # bridge is already running
    python demo_maze.py --bridge-port COM4   # starts the bridge itself on COM4

What you need: the MQTT broker (mosquitto -c shared/bus/mosquitto.conf, from the repository root) and
the bridge (python -m bridge --port COM4, from tilting-platform/). GameManager, the controllers and the
Control Station must not run: this demo is their only writer (game/state, control/target_tilt, cs/command).

What it does:
  1. waits until the board is ready (laptop connected, no E-stop, fault = none)
  2. takes the IMU angle of the first second as 0: every angle shown is "IMU now - IMU at start"
  3. plays a maze route: tilts the plate on X and on Y several times, with a level pause between moves,
     and shows the IMU angles live
  4. at the end of every move it checks that the IMU reached the commanded angle (OK / MISS)

Keys while it runs:  e = E-stop   c = clear E-stop   p = pause / resume   m = next mode   q = quit
The physical E-stop button works too (the demo stops and waits for [c] after you release it).
The mode button works too: every press moves to the next mode (simple -> ai -> glove). The plate only moves
in simple mode; in the other modes the demo holds the plate level and waits for simple again.
"""
from __future__ import annotations

import argparse
import os
import queue
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))  # repo root, for `import shared`

from shared import topics as T  # noqa: E402
from shared.bus import Bus  # noqa: E402

MODULE_DIR = Path(__file__).resolve().parent

# (name, x direction, y direction, hold seconds): a ball going through a maze. The tilt of a move is
# direction * --tilt-deg. Every move is followed by a short level pause.
MAZE_PATH = (
    ("X+", +1, 0, 1.6),
    ("Y+", 0, +1, 1.6),
    ("X-", -1, 0, 1.2),
    ("Y+", 0, +1, 1.2),
    ("X+", +1, 0, 1.6),
    ("Y-", 0, -1, 1.4),
    ("X-", -1, 0, 1.4),
    ("Y-", 0, -1, 1.6),
)
LEVEL_PAUSE_S = 0.8
MODES = ("simple", "ai", "glove")

TICK_S = 0.05                 # 20 Hz: above game/state 10 Hz and below COMMAND_TIMEOUT_MS (200)
STATE_STALE_S = 0.5           # no platform/state this long = no data from the bridge or the board
ZERO_TIME_S = 1.0             # the IMU of this first second is 0
ZERO_WARN_DEG = 3.0           # the plate was not level at the start
CHECK_WINDOW_S = 0.4          # the end of a move: the IMU is averaged here
MAX_TILT_DEG = 10.0           # the board's own limit is max_tilt_deg (12 by default)
E_STOP_CONFIRM_S = 2.0
STATUS_PERIOD_S = 0.2
LINE_WIDTH = 100
MAZE_ID = "demo"


class DemoError(Exception):
    pass


# ---------------------------------------------------------------- the bus
class BusLink:
    """The three writers of the demo (game_manager, auto_controller, cs_app) and platform/state."""

    def __init__(self, host: str, port: int) -> None:
        self.game = Bus("game_manager", host, port)
        self.controller = Bus("auto_controller", host, port)
        self.cs = Bus("cs_app", host, port)
        self.lock = threading.Lock()
        self.state: dict | None = None
        self.state_s = 0.0
        self.ball_seq = 0

    def start(self) -> None:
        for bus in (self.game, self.controller, self.cs):
            bus.connect()
        self.game.subscribe(T.PLATFORM_STATE, self._on_platform_state)

    def close(self) -> None:
        if self.game.is_connected():
            self.game.clear_retained(T.GAME_STATE)  # leave no retained playing behind
        for bus in (self.game, self.controller, self.cs):
            bus.close()

    def _on_platform_state(self, topic: str, msg: dict, t_recv: float) -> None:
        with self.lock:
            self.state, self.state_s = msg, time.monotonic()

    def latest_state(self, now_s: float) -> tuple[dict | None, float]:
        with self.lock:
            return self.state, now_s - self.state_s

    def publish_game_state(self, fields: dict) -> None:
        self.game.publish(T.GAME_STATE, fields)

    def send_target(self, x_deg: float, y_deg: float) -> None:
        self.controller.publish(T.CONTROL_TARGET_TILT, {
            "target_tilt_x_deg": x_deg, "target_tilt_y_deg": y_deg,
            "ball_seq": self.ball_seq, "maze_id": MAZE_ID})
        self.ball_seq += 1

    def send_command(self, cmd: str) -> None:
        self.cs.publish(T.CS_COMMAND, {"cmd": cmd, "mode": None, "file": None, "speed": None})


class KeyReader:
    """One key at a time. Windows: no Enter needed. Elsewhere: type the key and press Enter."""

    def __init__(self) -> None:
        self.keys: queue.Queue[str] = queue.Queue()
        try:
            import msvcrt
            self.msvcrt = msvcrt
        except ImportError:
            self.msvcrt = None
            threading.Thread(target=self._read_lines, daemon=True).start()

    def _read_lines(self) -> None:
        for line in sys.stdin:
            if line.strip():
                self.keys.put(line.strip()[0].lower())

    def poll(self) -> str | None:
        if self.msvcrt is not None:
            if self.msvcrt.kbhit():
                return self.msvcrt.getwch().lower()
            return None
        try:
            return self.keys.get_nowait()
        except queue.Empty:
            return None


# ---------------------------------------------------------------- the demo
def build_phases(tilt_deg: float, loops: int) -> list[dict]:
    phases = []
    for _ in range(loops):
        for name, x_dir, y_dir, hold_s in MAZE_PATH:
            phases.append({"name": name, "target": (x_dir * tilt_deg, y_dir * tilt_deg), "duration_s": hold_s, "is_move": True})
            phases.append({"name": "level", "target": (0.0, 0.0), "duration_s": LEVEL_PAUSE_S, "is_move": False})
    return phases


class MazeDemo:
    def __init__(self, link, tilt_deg: float, loops: int, tolerance_deg: float, ready_wait_s: float,
                 say=print) -> None:
        self.link = link
        self.phases = build_phases(tilt_deg, loops)
        self.tolerance_deg = tolerance_deg
        self.ready_wait_s = ready_wait_s
        self.say_line = say

        self.stage = "wait"  # wait -> zero -> run -> finishing -> done
        self.start_s: float | None = None
        self.last_tick_s: float | None = None
        self.last_draw_s = 0.0
        self.game_id = time.strftime("%Y%m%d-%H%M%S")
        self.game_state, self.result = "ready", "none"
        self.mode = "simple"
        self.is_paused = False
        self.run_time_s = 0.0
        self.finish_until_s = 0.0

        self.state: dict | None = None
        self.has_data = False
        self.was_e_stop = False
        self.was_fault = "none"
        self.e_stop_sent_s: float | None = None  # a software E-stop that the board has not shown yet
        self.e_stop_seen = False
        self.last_clear_s = -10.0
        self.last_presses: int | None = None

        self.zero_since_s = 0.0
        self.zero_samples: list[tuple[float, float]] = []
        self.offset = (0.0, 0.0)

        self.phase_index = 0
        self.phase_time_s = 0.0
        self.phase_interrupted = False
        self.check_samples: list[tuple[float, float]] = []
        self.results: list[dict] = []
        self.max_abs_deg = 0.0

    # ------------------------------------------------------------ helpers
    def say(self, text: str) -> None:
        self.say_line("\r" + " " * LINE_WIDTH + "\r" + text)

    @property
    def is_halted(self) -> bool:
        """The board is in E-stop, or an E-stop was sent and the board has not confirmed it yet."""
        return bool(self.state and self.state["is_e_stop"]) or self.e_stop_sent_s is not None

    def imu(self) -> tuple[float, float]:
        """The IMU angle relative to the start (the first second is 0)."""
        if self.state is None:
            return 0.0, 0.0
        return self.state["tilt_x_deg"] - self.offset[0], self.state["tilt_y_deg"] - self.offset[1]

    # ------------------------------------------------------------ one tick
    def tick(self, now_s: float, key: str | None = None) -> bool:
        """Call every TICK_S. Returns False when the demo is over."""
        if self.start_s is None:
            self.start_s = now_s
        dt_s = 0.0 if self.last_tick_s is None else min(now_s - self.last_tick_s, 0.2)
        self.last_tick_s = now_s

        state, age_s = self.link.latest_state(now_s)
        self.has_data = state is not None and age_s < STATE_STALE_S
        if self.has_data:
            self.state = state
            self._follow_board(state, now_s)
        self._handle_key(key, now_s)

        if self.stage == "wait":
            self._wait_ready(now_s)
        elif self.stage == "zero":
            self._zero(now_s)
        elif self.stage == "run":
            self._run(dt_s, now_s)
        elif self.stage == "finishing" and now_s >= self.finish_until_s:
            self.stage = "done"

        self._publish_game_state()
        self._draw(now_s)
        return self.stage != "done"

    # ------------------------------------------------------------ the board
    def _follow_board(self, state: dict, now_s: float) -> None:
        if state["is_e_stop"] != self.was_e_stop:
            self.was_e_stop = state["is_e_stop"]
            if state["is_e_stop"]:
                self.e_stop_seen = True
                self.say("E-STOP: the plate is held level. Release the button if it is pressed, then press [c].")
            else:
                self.say("E-stop cleared.")
        if self.e_stop_sent_s is not None and self.e_stop_seen and not state["is_e_stop"]:
            self.e_stop_sent_s = None  # sent, shown by the board, ended
        if state["fault"] != self.was_fault:
            self.say(f"FAULT: {self.was_fault} -> {state['fault']}")
            self.was_fault = state["fault"]

        presses = state["mode_button_presses"]
        if self.last_presses is not None and presses > self.last_presses:  # a lower count = the board restarted
            for _ in range(presses - self.last_presses):
                self._next_mode("mode button")
        self.last_presses = presses

    def _handle_key(self, key: str | None, now_s: float) -> None:
        if key == "e":
            self.link.send_command("e_stop")
            self.e_stop_sent_s, self.e_stop_seen = now_s, False
            self.say("E-stop sent.")
        elif key == "c":
            self.link.send_command("clear_e_stop")
            self.e_stop_sent_s = None
            self.say("clear_e_stop sent (the board refuses it while the E-stop button is pressed).")
        elif key == "p" and self.stage == "run":
            self.is_paused = not self.is_paused
            self.say("PAUSED: the plate goes level." if self.is_paused else "Resumed.")
        elif key == "m":
            self._next_mode("key m")
        elif key == "q":
            if self.stage in ("wait", "zero", "run"):
                self._finish(now_s, "stopped")
        if self.e_stop_sent_s is not None and not self.e_stop_seen and now_s - self.e_stop_sent_s > E_STOP_CONFIRM_S:
            self.say("WARNING: the board did not confirm the E-stop. The plate is held level here; check the bridge.")
            self.e_stop_sent_s = now_s  # say it again later

    def _next_mode(self, source: str) -> None:
        self.mode = MODES[(MODES.index(self.mode) + 1) % len(MODES)]
        if self.mode == "simple":
            self.say(f"MODE ({source}): simple, the maze goes on.")
        else:
            self.say(f"MODE ({source}): {self.mode}. The plate only moves in simple mode: press the mode button again.")

    # ------------------------------------------------------------ stages
    def _wait_ready(self, now_s: float) -> None:
        self.game_state = "ready"
        state = self.state if self.has_data else None
        if state is not None and state["is_laptop_connected"] and not state["is_e_stop"] and state["fault"] == "none":
            self.zero_since_s, self.zero_samples = now_s, []
            self.last_presses = state["mode_button_presses"]
            self.stage = "zero"
            self.say("Board ready. Keep the plate still: the IMU of the first second is 0.")
            return
        if state is not None and state["is_laptop_connected"] and state["is_e_stop"] and now_s - self.last_clear_s >= 1.0:
            self.last_clear_s = now_s
            self.link.send_command("clear_e_stop")  # left over from an earlier run; refused while the button is pressed
        if now_s - self.start_s > self.ready_wait_s:
            if state is None:
                raise DemoError("no platform/state: are the broker, the bridge and the board running, and is the port right?")
            raise DemoError(f"the board is not ready: laptop={state['is_laptop_connected']} e_stop={state['is_e_stop']} "
                            f"fault={state['fault']} (the plate must be level for the IMU calibration; "
                            "release the E-stop button)")

    def _zero(self, now_s: float) -> None:
        self.game_state = "ready"
        if not self.has_data:
            self.zero_since_s, self.zero_samples = now_s, []  # start the second again
            return
        if self.state["is_e_stop"] or self.state["fault"] != "none":
            self.stage = "wait"
            self.start_s = now_s
            return
        self.zero_samples.append((self.state["tilt_x_deg"], self.state["tilt_y_deg"]))
        if now_s - self.zero_since_s < ZERO_TIME_S:
            return
        count = len(self.zero_samples)
        self.offset = (sum(s[0] for s in self.zero_samples) / count, sum(s[1] for s in self.zero_samples) / count)
        self.say(f"IMU at start: x={self.offset[0]:+.2f} y={self.offset[1]:+.2f} deg ({count} samples) = 0 from now on.")
        if max(abs(self.offset[0]), abs(self.offset[1])) > ZERO_WARN_DEG:
            self.say(f"WARNING: the plate was not level at the start (more than {ZERO_WARN_DEG:.0f} deg).")
        self.stage, self.run_time_s = "run", 0.0
        self.say(f"Start: {len(self.phases)} phases. Keys: [e] E-stop  [c] clear  [p] pause  [m] mode  [q] quit")

    def _is_active(self) -> bool:
        s = self.state
        return (self.has_data and not self.is_halted and not self.is_paused and self.mode == "simple"
                and s["fault"] == "none" and s["is_laptop_connected"])

    def _run(self, dt_s: float, now_s: float) -> None:
        if self.is_halted:
            self.game_state = "e_stop"
        elif self.is_paused:
            self.game_state = "paused"
        else:
            self.game_state = "playing"

        if not self._is_active():
            self.phase_interrupted = True  # nothing is sent: the board's command timeout levels the plate
            return

        phase = self.phases[self.phase_index]
        self.phase_time_s += dt_s
        self.run_time_s += dt_s
        self.link.send_target(*phase["target"])

        x_deg, y_deg = self.imu()
        self.max_abs_deg = max(self.max_abs_deg, abs(x_deg), abs(y_deg))
        if phase["is_move"] and self.phase_time_s >= phase["duration_s"] - CHECK_WINDOW_S:
            self.check_samples.append((x_deg, y_deg))
        if self.phase_time_s >= phase["duration_s"]:
            self._end_phase(phase, now_s)

    def _end_phase(self, phase: dict, now_s: float) -> None:
        if phase["is_move"]:
            self._check_move(phase)
        self.phase_index += 1
        self.phase_time_s, self.phase_interrupted, self.check_samples = 0.0, False, []
        if self.phase_index >= len(self.phases):
            self._finish(now_s, "completed")

    def _check_move(self, phase: dict) -> None:
        target_x, target_y = phase["target"]
        if self.phase_interrupted or not self.check_samples:
            outcome, got = "SKIP", (float("nan"), float("nan"))
        else:
            got = (sum(s[0] for s in self.check_samples) / len(self.check_samples),
                   sum(s[1] for s in self.check_samples) / len(self.check_samples))
            is_ok = abs(got[0] - target_x) <= self.tolerance_deg and abs(got[1] - target_y) <= self.tolerance_deg
            outcome = "OK" if is_ok else "MISS"
        self.results.append({"name": phase["name"], "target": phase["target"], "imu": got, "outcome": outcome})
        self.say(f"move {phase['name']:<3} cmd=({target_x:+.1f},{target_y:+.1f})  IMU=({got[0]:+.1f},{got[1]:+.1f})  {outcome}")

    def _finish(self, now_s: float, result: str) -> None:
        self.stage, self.result = "finishing", result
        self.game_state = "finished"
        self.finish_until_s = now_s + 0.3
        self.say(f"Demo {result}.")

    # ------------------------------------------------------------ output
    def _publish_game_state(self) -> None:
        done = min(self.phase_index // 2, len(self.phases) // 2)
        total = len(self.phases) // 2
        self.link.publish_game_state({
            "state": self.game_state, "mode": self.mode, "game_id": self.game_id, "maze_id": MAZE_ID,
            "elapsed_s": self.run_time_s, "cell": {"row": 0, "col": 0},
            "distance_to_exit_cells": max(0, total - done), "progress_pct": 100.0 * done / total if total else 0.0,
            "result": self.result})

    def status_line(self, now_s: float) -> str:
        if self.stage == "wait":
            return f"{now_s - self.start_s:5.1f}s waiting for the board (bridge, laptop link, no E-stop, fault = none) ..."
        s = self.state
        x_deg, y_deg = self.imu()
        if self.stage == "run":
            phase = self.phases[self.phase_index]
            where = f"{self.phase_index + 1:>2}/{len(self.phases)} {phase['name']:<5}"
            cmd = f"cmd=({phase['target'][0]:+5.1f},{phase['target'][1]:+5.1f})"
        else:
            where, cmd = self.stage.ljust(8), "cmd=(  --- ,  --- )"
        flags = ""
        if not self.has_data:
            flags = "  NO DATA"
        elif self.is_halted:
            flags = "  E-STOP"
        elif self.is_paused:
            flags = "  PAUSED"
        elif s["fault"] != "none":
            flags = f"  FAULT:{s['fault']}"
        elif self.mode != "simple":
            flags = "  WAITING FOR simple"
        return (f"{self.run_time_s:5.1f}s {where} {cmd} IMU=({x_deg:+5.1f},{y_deg:+5.1f}) "
                f"mode={s['mode']} btn={s['mode_button_presses']} src={s['source']}{flags}")

    def _draw(self, now_s: float) -> None:
        if now_s - self.last_draw_s < STATUS_PERIOD_S or self.stage == "done":
            return
        self.last_draw_s = now_s
        self.say_line("\r" + self.status_line(now_s).ljust(LINE_WIDTH)[:LINE_WIDTH], end="")

    def summary(self) -> bool:
        """Prints the table; True when no move missed."""
        print("\n\nMoves (IMU relative to the start, tolerance +-%.1f deg):" % self.tolerance_deg)
        for r in self.results:
            print(f"  {r['name']:<3} cmd=({r['target'][0]:+.1f},{r['target'][1]:+.1f})  "
                  f"IMU=({r['imu'][0]:+.1f},{r['imu'][1]:+.1f})  {r['outcome']}")
        misses = sum(r["outcome"] == "MISS" for r in self.results)
        skips = sum(r["outcome"] == "SKIP" for r in self.results)
        print(f"Result: {self.result}; {len(self.results)} moves, {misses} MISS, {skips} SKIP; "
              f"largest IMU angle {self.max_abs_deg:.1f} deg")
        return self.result == "completed" and misses == 0


# ---------------------------------------------------------------- main
def start_bridge(serial_port: str, host: str, port: int) -> subprocess.Popen:
    if not (MODULE_DIR / "bridge").is_dir():
        raise DemoError("there is no bridge/ folder in this branch: merge main, or start the bridge yourself "
                        "(python -m bridge --port COM4) and run this without --bridge-port")
    log_path = Path(tempfile.gettempdir()) / "ondos-demo-bridge.log"
    print(f"Starting the bridge on {serial_port} (log: {log_path})")
    env = {**os.environ, "PYTHONPATH": str(MODULE_DIR.parent) + os.pathsep + os.environ.get("PYTHONPATH", "")}  # for `import shared`
    return subprocess.Popen([sys.executable, "-m", "bridge", "--port", serial_port,
                             "--broker-host", host, "--broker-port", str(port)],
                            cwd=MODULE_DIR, env=env, stdout=open(log_path, "w", encoding="utf-8"), stderr=subprocess.STDOUT)


def positive_tilt(text: str) -> float:
    value = float(text)
    if not 0.0 < value <= MAX_TILT_DEG:
        raise argparse.ArgumentTypeError(f"use more than 0 and at most {MAX_TILT_DEG:.0f} deg")
    return value


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--bridge-port", help="serial port of the board, e.g. COM4: start the bridge on it (default: it is already running)")
    parser.add_argument("--broker-host", default=T.BROKER_HOST)
    parser.add_argument("--broker-port", type=int, default=T.BROKER_TCP_PORT)
    parser.add_argument("--tilt-deg", type=positive_tilt, default=5.0, help="tilt of every move (default: %(default)s)")
    parser.add_argument("--loops", type=int, default=1, help="how many times the route is played (default: %(default)s)")
    parser.add_argument("--tolerance-deg", type=float, default=2.0, help="IMU vs command at the end of a move (default: %(default)s)")
    parser.add_argument("--ready-wait-s", type=float, default=20.0, help="how long to wait for the board (default: %(default)s)")
    args = parser.parse_args()

    bridge = None
    link = BusLink(args.broker_host, args.broker_port)
    demo = MazeDemo(link, args.tilt_deg, max(1, args.loops), args.tolerance_deg, args.ready_wait_s,
                    say=lambda text, **kw: print(text, flush=True, **kw))
    is_ok = False
    try:
        if args.bridge_port:
            bridge = start_bridge(args.bridge_port, args.broker_host, args.broker_port)
        try:
            link.start()
        except OSError:  # ConnectionError and ConnectionRefusedError
            raise DemoError(f"no MQTT broker at {args.broker_host}:{args.broker_port}: start it from the repository root "
                            "with: mosquitto -c shared/bus/mosquitto.conf") from None
        keys = KeyReader()
        next_s = time.monotonic()
        while demo.tick(time.monotonic(), keys.poll()):
            if bridge is not None and bridge.poll() is not None:
                raise DemoError("the bridge stopped: see its log (ondos-demo-bridge.log in the temp folder)")
            next_s += TICK_S
            time.sleep(max(0.0, next_s - time.monotonic()))
        is_ok = demo.summary()
    except KeyboardInterrupt:
        print("\nStopped with Ctrl+C: the commands stop and the plate goes level.")
    except DemoError as error:
        print(f"\nDEMO FAILED: {error}")
    finally:
        link.close()
        if bridge is not None and bridge.poll() is None:
            bridge.terminate()
        print("The servo power may still be ON: use the main switch.")
    return 0 if is_ok else 1


if __name__ == "__main__":
    sys.exit(main())
