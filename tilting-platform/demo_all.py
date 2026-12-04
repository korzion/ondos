"""All five A tests in one run, through the bridge, WITHOUT the IMU. A demo, not one of the A-T tests.

    python demo_all.py --bridge-port COM4                 # all tests, one after the other
    python demo_all.py --bridge-port COM4 --only A-T1,A-T5

The IMU is not trusted on this platform (it does not follow the X axis), so no check here judges
`tilt_x_deg` / `tilt_y_deg`. Every check that the repo's test makes with the IMU is made with the angle the
board applies (`applied_tilt_*`, after its limits) instead, and the plate itself is judged by you (y / n).
The IMU is only shown, and a line says SKIP for the check that needs it.

  A-T1  Two-axis tilt     targets over MQTT: applied angle reaches every target, limits, speed, source; you confirm +X -X +Y -Y
  A-T2  Glove control     the fake hand of fixtures/A-T2/glove_data.json (needs the firmware test build)
  A-T3  Laptop commands   the repo's own test, unchanged (run_test.py A-T3), on this board
  A-T4  State publishing  the repo's own test, unchanged; glove/state is SKIP without a physical glove
  A-T5  Safe state        command timeout, software E-stop with targets still coming, E-stop button; you confirm the plate

Needs: the MQTT broker, the bridge/ folder, the board on USB. Do not run the bridge, GameManager, the
controllers or the Control Station yourself: the demo starts and stops the bridge for each test.
The plate moves: keep it free and the E-stop button within reach.
"""
from __future__ import annotations

import argparse
import bisect
import json
import math
import os
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))  # repo root, for `import shared`

from shared import topics as T  # noqa: E402
from demo_glove import GloveLink, expected_tilt, start_bridge_with_inject  # noqa: E402
from demo_maze import DemoError, MODULE_DIR, start_bridge  # noqa: E402

MAZE_ID = "demo"
HEARTBEAT_S = 0.05                 # game/state and the target stream: 20 Hz (game/state needs 10 Hz, timeout is 200 ms)
LEVEL_WAIT_S = 20.0                # how long a test waits for a ready board
SPEC_WAIT_S = 5.0
SAMPLE_GAP_MAX_S = 0.15            # A-T1: no longer gap between two platform/state in a settled step
MIN_STEP_SAMPLES = 5
STEP_END_GUARD_S = 0.1
APPLIED_SETTLE_TOL_DEG = 0.2       # A-T1: applied angle vs target after settling
APPLIED_BOUND_EPS_DEG = 0.05       # nothing above max_tilt_deg
SPEED_MARGIN_DEG_S = 5.0           # A-T1: over max_tilt_speed_deg_s
SPEED_WINDOW_S = 0.25
A_T1_SETTLE_S = 1.0
A_T1_TARGETS = (  # fixtures of the A-T1 pull request: (name, x deg, y deg, hold s)
    ("level_start", 0.0, 0.0, 1.3), ("plus_x", 8.0, 0.0, 1.4), ("minus_x", -8.0, 0.0, 1.4),
    ("plus_y", 0.0, 8.0, 1.4), ("minus_y", 0.0, -8.0, 1.4), ("diagonal_pos_neg", 6.0, -6.0, 1.4),
    ("diagonal_neg_pos", -6.0, 6.0, 1.4), ("over_limit_clamped", 20.0, -20.0, 1.4), ("level_end", 0.0, 0.0, 1.4))
A_T2_TOLERANCE_DEG = 3.0           # A-R2
A_T2_HAND_MATCH_DEG = 0.5
A_T2_STARTUP_GRACE_S = 0.5
A_T2_STABLE_HAND_DEG = 0.05        # the hand "moved" when it changes more than this
A_T5_TILT_DEG = (5.0, 0.0)         # inside what the servos can reach with the bench gain
A_T5_TILTED_DEG = 4.0              # "tilted" = the applied angle is above this
A_T5_LEVEL_DEG = 1.0               # A-R5: below 1 deg ...
A_T5_LEVEL_WITHIN_S = 1.0          # ... within 1 s after the command timeout
A_T5_STAY_LEVEL_S = 1.0
A_T5_COMMAND_TIMEOUT_S = 0.2       # COMMAND_TIMEOUT_MS of IF-02
A_T5_E_STOP_SEEN_S = 0.5           # the bridge adds a little to the 0.3 s of the direct test
A_T5_LOCK_CHECK_S = 2.0
A_T5_CLEAR_WAIT_S = 3.0
A_T5_BUTTON_WAIT_S = 30.0
A_T5_TILT_WAIT_S = 3.0


# ---------------------------------------------------------------- report
class Report:
    """PASS / FAIL / SKIP lines like the repo's runner prints them."""

    def __init__(self, name: str) -> None:
        self.name = name
        self.lines: list[tuple[str, str]] = []  # (PASS | FAIL | SKIP, name)

    def add(self, outcome: str, check_name: str, detail: str = "") -> bool:
        self.lines.append((outcome, check_name))
        print(f"  {outcome:<4}  {check_name}" + (f"  ({detail})" if detail else ""))
        return outcome == "PASS"

    def check(self, check_name: str, is_ok: bool, detail: str = "") -> bool:
        return self.add("PASS" if is_ok else "FAIL", check_name, detail)

    def skip(self, check_name: str, why: str) -> None:
        self.add("SKIP", check_name, why)

    def count(self, outcome: str) -> int:
        return sum(1 for o, _ in self.lines if o == outcome)

    @property
    def outcome(self) -> str:
        return "FAIL" if self.count("FAIL") or not self.count("PASS") else "PASS"

    def finish(self) -> None:
        print(f"{self.name}: {self.outcome}  ({self.count('PASS')} passed, {self.count('FAIL')} failed, {self.count('SKIP')} skipped)")


def ask(question: str, is_auto_yes: bool) -> bool:
    """Enter or y = yes."""
    if is_auto_yes:
        print(f"     [auto yes] {question}")
        return True
    return input(f"     >>> {question} [Enter = yes, n = no] ").strip().lower() not in ("n", "no")


def wait_enter(text: str, is_auto_yes: bool) -> None:
    if not is_auto_yes:
        input(f"     >>> {text} (press Enter) ")


# ---------------------------------------------------------------- the stand-in laptop
class RecordingLink(GloveLink):
    """GloveLink that also keeps every platform/state and glove/state with its arrival time."""

    def __init__(self, host: str, port: int) -> None:
        super().__init__(host, port)
        self.platform_history: list[tuple[float, dict]] = []
        self.glove_history: list[tuple[float, dict]] = []

    def _on_platform_state(self, topic: str, msg: dict, t_recv: float) -> None:
        super()._on_platform_state(topic, msg, t_recv)
        with self.lock:
            self.platform_history.append((time.monotonic(), msg))

    def _on_glove_state(self, topic: str, msg: dict, t_recv: float) -> None:
        super()._on_glove_state(topic, msg, t_recv)
        with self.lock:
            self.glove_history.append((time.monotonic(), msg))


class Rig:
    """The bridge on the board's port + the programs the bridge listens to (GameManager heartbeat, controller, Control Station)."""

    def __init__(self, serial_port: str, host: str, port: int, inject_steps: list[dict] | None = None) -> None:
        self.serial_port, self.host, self.port, self.inject_steps = serial_port, host, port, inject_steps
        self.link = RecordingLink(host, port)
        self.bridge: subprocess.Popen | None = None
        self.lock = threading.Lock()
        self.game_state, self.game_mode, self.maze_id = "ready", "simple", MAZE_ID
        self.target: tuple[float, float] | None = None
        self.last_target_s = 0.0
        self.game_id = time.strftime("%Y%m%d-%H%M%S")
        self.error: Exception | None = None
        self._stop = threading.Event()
        self._thread = threading.Thread(target=self._heartbeat, daemon=True)

    def __enter__(self) -> "Rig":
        try:
            if self.inject_steps is not None:
                self.bridge = start_bridge_with_inject(self.serial_port, self.host, self.port, self.inject_steps)
            else:
                self.bridge = start_bridge(self.serial_port, self.host, self.port)
            try:
                self.link.start()
            except OSError:
                raise DemoError(f"no MQTT broker at {self.host}:{self.port}: start it with: mosquitto -c shared/bus/mosquitto.conf") from None
            self._thread.start()
        except BaseException:
            self.__exit__(None, None, None)
            raise
        return self

    def __exit__(self, *exc) -> None:
        self.set_target(None)
        self.set_game("setup", self.game_mode)
        time.sleep(0.3)  # the board sees the game end
        self._stop.set()
        if self._thread.is_alive():
            self._thread.join(1)
        try:
            self.link.close()
        except Exception:  # a failed start leaves buses that never connected
            pass
        if self.bridge is not None and self.bridge.poll() is None:
            self.bridge.terminate()
            try:
                self.bridge.wait(5)
            except subprocess.TimeoutExpired:
                self.bridge.kill()

    # ------------------------------------------------------------ what the laptop says
    def set_game(self, state: str, mode: str, maze_id: str = MAZE_ID) -> None:
        with self.lock:
            self.game_state, self.game_mode, self.maze_id = state, mode, maze_id

    def set_target(self, target_deg: tuple[float, float] | None) -> float:
        """Streams this target at 20 Hz (None stops). Returns when the last target was sent."""
        with self.lock:
            self.target = target_deg
            return self.last_target_s

    def command(self, cmd: str) -> float:
        self.link.send_command(cmd)
        return time.monotonic()

    def _heartbeat(self) -> None:
        next_s = time.monotonic()
        while not self._stop.is_set():
            with self.lock:
                state, mode, maze_id, target = self.game_state, self.game_mode, self.maze_id, self.target
            try:
                self.link.publish_game_state({
                    "state": state, "mode": mode, "game_id": self.game_id, "maze_id": maze_id, "elapsed_s": 0.0,
                    "cell": {"row": 0, "col": 0}, "distance_to_exit_cells": 0, "progress_pct": 0.0,
                    "result": "none"})
                if target is not None:
                    self.link.controller.publish(T.CONTROL_TARGET_TILT, {
                        "target_tilt_x_deg": target[0], "target_tilt_y_deg": target[1],
                        "ball_seq": self.link.ball_seq, "maze_id": maze_id})
                    self.link.ball_seq += 1
                    with self.lock:
                        self.last_target_s = time.monotonic()
            except Exception as error:  # a stopped heartbeat must be seen by the test
                self.error = error
                return
            next_s += HEARTBEAT_S
            self._stop.wait(max(0.0, next_s - time.monotonic()))

    # ------------------------------------------------------------ what the board says
    def check_alive(self) -> None:
        if self.error is not None:
            raise DemoError(f"the heartbeat stopped: {self.error}")
        if self.bridge is not None and self.bridge.poll() is not None:
            raise DemoError("the bridge stopped: see ondos-demo-bridge.log in the temp folder")

    def latest(self) -> dict | None:
        with self.link.lock:
            return self.link.platform_history[-1][1] if self.link.platform_history else None

    def samples_since(self, start_s: float) -> list[tuple[float, dict]]:
        with self.link.lock:
            return [(t, m) for t, m in self.link.platform_history if t >= start_s]

    def wait_for(self, condition, timeout_s: float) -> tuple[float, dict] | None:
        """First platform/state from now on that meets the condition."""
        start_s = time.monotonic()
        while time.monotonic() - start_s < timeout_s:
            self.check_alive()
            for t, msg in self.samples_since(start_s):
                if condition(msg):
                    return t, msg
            time.sleep(0.01)
        return None

    def spec(self) -> dict:
        """max_tilt_deg, max_tilt_speed_deg_s, glove_gain, glove_deadzone_deg as the bridge sent them to the board."""
        end_s = time.monotonic() + SPEC_WAIT_S
        names = ("max_tilt_deg", "max_tilt_speed_deg_s", "glove_gain", "glove_deadzone_deg")
        while time.monotonic() < end_s:
            values = {name: self.link.platform_variable(name) for name in names}
            if all(v is not None for v in values.values()):
                return {name: float(v) for name, v in values.items()}
            time.sleep(0.05)
        raise DemoError("no platform/variables_spec from the bridge")

    def wait_ready(self, timeout_s: float = LEVEL_WAIT_S) -> dict:
        """Laptop connected, no E-stop, fault = none. A leftover E-stop is cleared (refused while the button is pressed)."""
        print("  Waiting for the board (laptop connected, no E-stop, fault = none) ...")
        end_s = time.monotonic() + timeout_s
        last_clear_s = 0.0
        while time.monotonic() < end_s:
            self.check_alive()
            msg = self.latest()
            if msg is not None and msg["is_laptop_connected"] and not msg["is_e_stop"] and msg["fault"] == "none":
                return msg
            if msg is not None and msg["is_laptop_connected"] and msg["is_e_stop"] and time.monotonic() - last_clear_s > 1.0:
                last_clear_s = time.monotonic()
                self.command("clear_e_stop")
            time.sleep(0.05)
        msg = self.latest()
        if msg is None:
            raise DemoError("no platform/state: are the broker, the bridge and the board running, and is the port right?")
        raise DemoError(f"the board is not ready: laptop={msg['is_laptop_connected']} e_stop={msg['is_e_stop']} "
                        f"fault={msg['fault']} (release the E-stop button; the plate must be level for the IMU calibration)")


def is_ready(msg: dict) -> bool:
    return msg["is_laptop_connected"] and not msg["is_e_stop"] and msg["fault"] == "none"


def max_applied_deg(msg: dict) -> float:
    return max(abs(msg["applied_tilt_x_deg"]), abs(msg["applied_tilt_y_deg"]))


def clamp(value: float, limit: float) -> float:
    return max(-limit, min(limit, value))


# ---------------------------------------------------------------- A-T1
def a_t1_slew_errors(samples: list[tuple[float, dict]], max_speed_deg_s: float) -> list[str]:
    """The applied angle never moves faster than max_tilt_speed_deg_s (+ margin) over any SPEED_WINDOW_S."""
    errors: list[str] = []
    stamps = [m["timestamp_s"] for _, m in samples]
    limit = max_speed_deg_s + SPEED_MARGIN_DEG_S
    start = 0
    for end in range(len(samples)):
        while start < end and stamps[end] - stamps[start] > SPEED_WINDOW_S:
            start += 1
        span_s = stamps[end] - stamps[start]
        if span_s < SPEED_WINDOW_S * 0.5:
            continue
        for key in ("applied_tilt_x_deg", "applied_tilt_y_deg"):
            speed = abs(samples[end][1][key] - samples[start][1][key]) / span_s
            if speed > limit:
                errors.append(f"{key} {speed:.0f} deg/s at sample {end}")
                break
    return errors[:3]


def a_t1_step_errors(windows, samples, max_tilt_deg: float) -> list[str]:
    errors: list[str] = []
    for name, (x_deg, y_deg), t_start_s, t_end_s in windows:
        exp_x, exp_y = clamp(x_deg, max_tilt_deg), clamp(y_deg, max_tilt_deg)
        step = [(t, m) for t, m in samples if t_start_s <= t <= t_end_s - STEP_END_GUARD_S]
        settled = [(t, m) for t, m in step if t >= t_start_s + A_T1_SETTLE_S]
        if len(settled) < MIN_STEP_SAMPLES:
            errors.append(f"{name}: only {len(settled)} settled samples")
            continue
        times = [t_start_s + A_T1_SETTLE_S] + [t for t, _ in settled] + [t_end_s - STEP_END_GUARD_S]
        gap_s = max(b - a for a, b in zip(times, times[1:]))
        if gap_s > SAMPLE_GAP_MAX_S:
            errors.append(f"{name}: gap {gap_s:.2f} s")
            continue
        bad = next((m for _, m in settled
                    if abs(m["applied_tilt_x_deg"] - exp_x) > APPLIED_SETTLE_TOL_DEG
                    or abs(m["applied_tilt_y_deg"] - exp_y) > APPLIED_SETTLE_TOL_DEG
                    or m["source"] != "simple" or m["mode"] != "simple" or not m["is_laptop_connected"]), None)
        if bad is not None:
            errors.append(f"{name}: wanted ({exp_x:+.1f},{exp_y:+.1f}) got applied ({bad['applied_tilt_x_deg']:+.2f},"
                          f"{bad['applied_tilt_y_deg']:+.2f}) source={bad['source']} mode={bad['mode']}")
    return errors


def run_a_t1(rig: Rig, report: Report, args) -> None:
    rig.wait_ready()
    spec = rig.spec()
    max_tilt_deg, max_speed_deg_s = spec["max_tilt_deg"], spec["max_tilt_speed_deg_s"]
    print(f"  Limits from the board: max_tilt_deg={max_tilt_deg:g}, max_tilt_speed_deg_s={max_speed_deg_s:g}")
    print("  WATCH the plate: +X, -X, +Y, -Y, two diagonals, then an over-limit target (20, -20 deg, clamped).")
    wait_enter("A-T1: the plate will move now", args.yes)
    rig.set_game("playing", "simple")
    begin_s = time.monotonic()
    windows = []
    for name, x_deg, y_deg, hold_s in A_T1_TARGETS:
        t_start_s = time.monotonic()
        rig.set_target((x_deg, y_deg))
        time.sleep(hold_s)
        rig.check_alive()
        windows.append((name, (x_deg, y_deg), t_start_s, time.monotonic()))
    rig.set_target(None)
    time.sleep(0.5)
    samples = rig.samples_since(begin_s)

    report.check("platform/state received", len(samples) > 0, f"{len(samples)} messages")
    if not samples:
        return
    report.check("no message rejected by the bus (IF-02 schema)", rig.link.game.rejected == 0, f"{rig.link.game.rejected} rejected")
    report.check("clamped targets move both X and Y",
                 any(abs(clamp(x, max_tilt_deg)) >= 3.0 for _, x, _, _ in A_T1_TARGETS)
                 and any(abs(clamp(y, max_tilt_deg)) >= 3.0 for _, _, y, _ in A_T1_TARGETS))
    faults = [m for _, m in samples if m["is_e_stop"] or m["fault"] != "none"]
    report.check("no E-stop and no fault during the test", not faults,
                 f"e_stop={faults[0]['is_e_stop']} fault={faults[0]['fault']}" if faults else "")
    over = [m for _, m in samples if max_applied_deg(m) > max_tilt_deg + APPLIED_BOUND_EPS_DEG]
    report.check(f"applied tilt stays within +-{max_tilt_deg:g} deg", not over,
                 f"{max_applied_deg(over[0]):.2f} deg" if over else "")
    slew = a_t1_slew_errors(samples, max_speed_deg_s)
    report.check(f"applied tilt slews at most {max_speed_deg_s:g} deg/s (+{SPEED_MARGIN_DEG_S:g})", not slew, "; ".join(slew))
    steps = a_t1_step_errors(windows, samples, max_tilt_deg)
    report.check("every step reaches its target (applied tilt, after clamping) and stays", not steps, "; ".join(steps))
    report.skip(f"IMU reaches the target within +-1 deg", "the IMU is not used; its means are printed below")
    print_imu_means(windows, samples)

    for label, step_name in (("+X", "plus_x"), ("-X", "minus_x"), ("+Y", "plus_y"), ("-Y", "minus_y"),
                             ("the over-limit target (clamped, not beyond the limit)", "over_limit_clamped")):
        report.check(f"you saw: the plate tilted {label}", ask(f"Did the plate tilt {label}?", args.yes))


def print_imu_means(windows, samples) -> None:
    """The IMU is only shown: relative to the level start of the test."""
    start = [m for t, m in samples if windows[0][2] <= t <= windows[0][3]]
    if not start:
        return
    zero_x = sum(m["tilt_x_deg"] for m in start) / len(start)
    zero_y = sum(m["tilt_y_deg"] for m in start) / len(start)
    for name, (x_deg, y_deg), t_start_s, t_end_s in windows[1:-1]:
        step = [m for t, m in samples if t_start_s + A_T1_SETTLE_S <= t <= t_end_s - STEP_END_GUARD_S]
        if step:
            print(f"     [imu, not judged] {name:<18} cmd=({x_deg:+.1f},{y_deg:+.1f})  "
                  f"IMU=({sum(m['tilt_x_deg'] for m in step) / len(step) - zero_x:+.1f},"
                  f"{sum(m['tilt_y_deg'] for m in step) / len(step) - zero_y:+.1f})")


# ---------------------------------------------------------------- A-T2
def load_a_t2_fixture() -> dict:
    path = MODULE_DIR / "fixtures" / "A-T2" / "glove_data.json"
    try:
        cfg = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        raise DemoError(f"cannot read {path}: {error}") from None
    settle_s = float(cfg["settle_timeout_s"])
    for step in cfg["steps"]:
        if float(step["hold_s"]) <= settle_s + 0.05:
            raise DemoError(f"{step.get('name')}: hold_s must be above settle_timeout_s")
    return cfg


def hand_timeline(glove_history: list[tuple[float, dict]]) -> list[tuple[float, tuple[float, float], float]]:
    """(arrival, hand tilt, since when the hand has been at this tilt) for every glove/state."""
    timeline, previous, since_s = [], None, 0.0
    for t, msg in glove_history:
        hand = (msg["hand_tilt_x_deg"], msg["hand_tilt_y_deg"])
        if previous is None or max(abs(hand[0] - previous[0]), abs(hand[1] - previous[1])) > A_T2_STABLE_HAND_DEG:
            since_s = t
        previous = hand
        timeline.append((t, hand, since_s))
    return timeline


def run_a_t2(rig: Rig, report: Report, args) -> None:
    cfg = load_a_t2_fixture()
    steps, settle_s = cfg["steps"], float(cfg["settle_timeout_s"])
    tolerance_deg = float(cfg.get("tolerance_deg", A_T2_TOLERANCE_DEG))
    rig.wait_ready()
    spec = rig.spec()
    max_tilt_deg, gain, deadzone_deg = spec["max_tilt_deg"], spec["glove_gain"], spec["glove_deadzone_deg"]
    print(f"  Fake hand: {len(steps)} poses from fixtures/A-T2/glove_data.json (physical glove must be OFF).")
    wait_enter("A-T2: the plate will follow the fake hand", args.yes)
    rig.set_game("playing", "glove", str(cfg["maze_id"]))  # the bridge starts the injection by itself
    total_s = sum(float(s["hold_s"]) for s in steps)
    begin_s = time.monotonic()
    while time.monotonic() - begin_s < total_s + 6.0:
        rig.check_alive()
        with rig.link.lock:
            history = list(rig.link.glove_history)
        if history and time.monotonic() - history[-1][0] > 0.7 and time.monotonic() - history[0][0] > total_s * 0.8:
            break  # the injection is over: no glove/state for a while
        time.sleep(0.1)
    rig.set_game("setup", "glove")
    with rig.link.lock:
        glove = list(rig.link.glove_history)
        platform = [(t, m) for t, m in rig.link.platform_history if t >= begin_s]

    if not report.check("glove/state arrived (the bridge injected the fake hand)", len(glove) > 0,
                        "" if glove else "is the firmware the TEST build, and does the bridge have --inject?"):
        return
    report.check("no message rejected by the bus (IF-02 schema)", rig.link.game.rejected == 0, f"{rig.link.game.rejected} rejected")
    first_s, last_s = glove[0][0], glove[-1][0]
    window = [(t, m) for t, m in platform if first_s + A_T2_STARTUP_GRACE_S <= t <= last_s]
    bad_glove = [m for _, m in glove if not m["is_connected"] or not m["is_calibrated"]]
    report.check("glove/state: connected and calibrated", not bad_glove)
    bad_state = [m for _, m in window if m["source"] != "glove" or m["mode"] != "glove"
                 or not m["is_laptop_connected"] or not m["is_glove_connected"]]
    report.check("platform/state: source = mode = glove, laptop and glove connected", bool(window) and not bad_state,
                 f"source={bad_state[0]['source']} mode={bad_state[0]['mode']} glove={bad_state[0]['is_glove_connected']}" if bad_state else "")
    faults = [m for _, m in platform if m["is_e_stop"] or m["fault"] != "none"]
    report.check("no E-stop and no fault during the test", not faults)
    over = [m for _, m in platform if max_applied_deg(m) > max_tilt_deg + APPLIED_BOUND_EPS_DEG]
    report.check(f"applied tilt stays within +-{max_tilt_deg:g} deg", not over)

    timeline = hand_timeline(glove)
    times = [t for t, _, _ in timeline]
    seen_hands = {hand for _, hand, _ in timeline}
    missing = [s["name"] for s in steps
               if not any(abs(h[0] - s["hand_tilt_x_deg"]) <= A_T2_HAND_MATCH_DEG
                          and abs(h[1] - s["hand_tilt_y_deg"]) <= A_T2_HAND_MATCH_DEG for h in seen_hands)]
    report.check("glove/state shows every pose of the fixture (+-0.5 deg)", not missing, f"missing: {missing}" if missing else "")

    checked: dict[float, int] = {}
    errors: list[str] = []
    for t, msg in window:
        index = bisect.bisect_right(times, t) - 1
        if index < 0:
            continue
        _, (hand_x, hand_y), since_s = timeline[index]
        if t - since_s < settle_s:
            continue
        exp_x = expected_tilt(hand_x, gain, deadzone_deg, max_tilt_deg)
        exp_y = expected_tilt(hand_y, gain, deadzone_deg, max_tilt_deg)
        checked[since_s] = checked.get(since_s, 0) + 1
        if abs(msg["applied_tilt_x_deg"] - exp_x) > tolerance_deg or abs(msg["applied_tilt_y_deg"] - exp_y) > tolerance_deg:
            errors.append(f"hand ({hand_x:+.1f},{hand_y:+.1f}) wanted ({exp_x:+.1f},{exp_y:+.1f}) got "
                          f"({msg['applied_tilt_x_deg']:+.2f},{msg['applied_tilt_y_deg']:+.2f})")
    report.check(f"plate command follows the hand within +-{tolerance_deg:g} deg after {settle_s:g} s (deadzone {deadzone_deg:g}, gain {gain:g})",
                 not errors and len(checked) >= len(steps) - 1, "; ".join(errors[:2]) or f"{len(checked)} poses checked")
    report.skip("IMU follows the hand within +-3 deg", "the IMU is not used")
    report.check("you saw: the plate followed the fake hand on both axes", ask("Did the plate follow the hand on X and on Y?", args.yes))


# ---------------------------------------------------------------- A-T3 and A-T4: the repo's own tests, unchanged
RESULT_LINE = re.compile(r"^\s+(PASS|FAIL)\s+(.*?)(?:\s{2}\((.*)\))?\s*$")


def run_repo_test(name: str, report: Report, args) -> None:
    """Runs `python run_test.py <name>` with the board's port in a copy of the fixtures (the files in the repo stay as they are)."""
    source = MODULE_DIR / "fixtures" / name
    if not (source / "params.json").is_file():
        raise DemoError(f"{source}/params.json is missing: is this branch up to date with main?")
    with tempfile.TemporaryDirectory() as folder:
        shutil.copytree(source, folder, dirs_exist_ok=True)
        params_path = Path(folder) / "params.json"
        params = json.loads(params_path.read_text(encoding="utf-8"))
        params["serial_port"] = args.bridge_port
        params_path.write_text(json.dumps(params), encoding="utf-8")
        env = {**os.environ, "PYTHONPATH": str(MODULE_DIR.parent) + os.pathsep + os.environ.get("PYTHONPATH", "")}
        process = subprocess.Popen([sys.executable, "run_test.py", name, "--input", folder], cwd=MODULE_DIR, env=env,
                                   stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding="utf-8", errors="replace")
        for line in process.stdout:
            print("  | " + line.rstrip())
            found = RESULT_LINE.match(line.rstrip("\n"))
            if found:
                outcome, check_name, detail = found.group(1), found.group(2), found.group(3) or ""
                is_glove_gap = name == "A-T4" and "glove/state" in check_name and not args.real_glove
                report.lines.append(("SKIP" if is_glove_gap and outcome == "FAIL" else outcome, check_name))
        process.wait()
    if not report.lines:
        report.add("FAIL", f"{name} printed no result", f"exit code {process.returncode}")
    glove_skips = sum(1 for o, n in report.lines if o == "SKIP")
    if glove_skips:
        print(f"  note: {glove_skips} glove/state check(s) counted as SKIP: they need the physical glove (use --real-glove with one).")


# ---------------------------------------------------------------- A-T5
def level_after(rig: Rig, start_s: float) -> float | None:
    """Seconds after start_s when the applied tilt is level and stays level until now; None if it never is."""
    time.sleep(A_T5_LEVEL_WITHIN_S + A_T5_STAY_LEVEL_S)
    samples = rig.samples_since(start_s)
    for index, (t, _) in enumerate(samples):
        if all(max_applied_deg(m) < A_T5_LEVEL_DEG for _, m in samples[index:]):
            return t - start_s
    return None


def a_t5_tilt(rig: Rig, report: Report, name: str) -> bool:
    rig.set_target(A_T5_TILT_DEG)
    reached = rig.wait_for(lambda m: max_applied_deg(m) >= A_T5_TILTED_DEG, A_T5_TILT_WAIT_S)
    return report.check(f"{name}: plate tilted first", reached is not None,
                        f"needs applied >= {A_T5_TILTED_DEG:g} deg" if reached is None else f"{max_applied_deg(reached[1]):.1f} deg")


def a_t5_command_timeout(rig: Rig, report: Report, args) -> None:
    print("  1) Command timeout: tilt, then stop the TargetTilt stream")
    if not a_t5_tilt(rig, report, "timeout"):
        rig.set_target(None)
        return
    time.sleep(1.0)  # the servos reach the angle
    last_sent_s = rig.set_target(None)
    timeout_s = last_sent_s + A_T5_COMMAND_TIMEOUT_S
    took_s = level_after(rig, timeout_s)
    report.check(f"timeout: below {A_T5_LEVEL_DEG:g} deg within {A_T5_LEVEL_WITHIN_S:g} s of the timeout",
                 took_s is not None and took_s <= A_T5_LEVEL_WITHIN_S,
                 "never level" if took_s is None else f"{max(took_s, 0):.2f} s after the timeout")
    latest = rig.latest()
    report.check("timeout: source = none", latest["source"] == "none", f"source={latest['source']}")
    report.check("you saw: the plate became level within about 1 s and stayed level",
                 ask("Did the plate become level within about 1 s and stay level?", args.yes))


def a_t5_software_e_stop(rig: Rig, report: Report, args) -> None:
    print("  2) Software E-stop while the laptop keeps sending targets")
    if not a_t5_tilt(rig, report, "software E-stop"):
        rig.set_target(None)
        return
    time.sleep(1.0)
    sent_s = rig.command("e_stop")  # the targets keep coming
    seen = rig.wait_for(lambda m: m["is_e_stop"], A_T5_E_STOP_SEEN_S)
    report.check("software E-stop: is_e_stop = 1", seen is not None, "" if seen else f"not seen within {A_T5_E_STOP_SEEN_S:g} s")
    took_s = level_after(rig, sent_s)
    report.check(f"software E-stop: below {A_T5_LEVEL_DEG:g} deg within {A_T5_LEVEL_WITHIN_S:g} s",
                 took_s is not None and took_s <= A_T5_LEVEL_WITHIN_S, "never level" if took_s is None else f"{took_s:.2f} s")
    lock_start_s = time.monotonic()
    time.sleep(A_T5_LOCK_CHECK_S)
    held = [m for _, m in rig.samples_since(lock_start_s)]
    is_locked = bool(held) and all(m["is_e_stop"] and m["source"] == "none" and max_applied_deg(m) < A_T5_LEVEL_DEG for m in held)
    report.check(f"software E-stop: locked for {A_T5_LOCK_CHECK_S:g} s while targets are sent", is_locked,
                 f"max applied {max((max_applied_deg(m) for m in held), default=0):.1f} deg")
    report.check("you saw: the plate became level and did not move again", ask("Did the plate level and stay still?", args.yes))
    rig.set_target(None)
    rig.command("clear_e_stop")
    report.check("software E-stop: clear_e_stop ends it", rig.wait_for(is_ready, A_T5_CLEAR_WAIT_S) is not None)


def a_t5_button(rig: Rig, report: Report, args) -> None:
    print("  3) Physical E-stop button")
    if args.skip_button:
        report.skip("button", "--skip-button")
        return
    print("     >>> PRESS the E-stop button now and KEEP it pressed <<<")
    pressed = rig.wait_for(lambda m: m["is_e_stop"], A_T5_BUTTON_WAIT_S)
    if not report.check("button: is_e_stop = 1", pressed is not None, "" if pressed else "not seen"):
        return
    rig.command("clear_e_stop")  # must be refused while the button is pressed
    time.sleep(A_T5_CLEAR_WAIT_S)
    report.check("button: clear_e_stop refused while pressed", rig.latest()["is_e_stop"])
    report.check("you saw: servo power is OFF (the servos are limp, the plate moves by hand)",
                 ask("Are the servos limp (servo power OFF)?", args.yes))
    wait_enter("RELEASE the E-stop button", args.yes)
    rig.command("clear_e_stop")
    report.check("button: clear_e_stop after release ends it", rig.wait_for(is_ready, A_T5_CLEAR_WAIT_S) is not None)


def run_a_t5(rig: Rig, report: Report, args) -> None:
    rig.wait_ready()
    wait_enter(f"A-T5: the plate will tilt to {A_T5_TILT_DEG}", args.yes)
    rig.set_game("playing", "simple")
    a_t5_command_timeout(rig, report, args)
    a_t5_software_e_stop(rig, report, args)
    a_t5_button(rig, report, args)
    report.skip("plate level measured with the IMU", "the IMU is not used: the applied tilt and your eyes judge")


# ---------------------------------------------------------------- main
RIG_TESTS = {"A-T1": run_a_t1, "A-T2": run_a_t2, "A-T5": run_a_t5}
REPO_TESTS = ("A-T3", "A-T4")
ALL_TESTS = ("A-T1", "A-T2", "A-T3", "A-T4", "A-T5")


def run_one(name: str, args) -> Report:
    report = Report(name)
    print(f"\n=== {name} ===")
    try:
        if name in REPO_TESTS:
            prepare_board(args)  # a leftover E-stop would stop the repo test before it starts
            run_repo_test(name, report, args)
        else:
            inject = None
            if name == "A-T2":
                inject = [{k: s[k] for k in ("hand_tilt_x_deg", "hand_tilt_y_deg", "hold_s")} for s in load_a_t2_fixture()["steps"]]
            with Rig(args.bridge_port, args.broker_host, args.broker_port, inject) as rig:
                RIG_TESTS[name](rig, report, args)
    except DemoError as error:
        report.check("the test could run", False, str(error))
    except KeyboardInterrupt:
        report.check("the test was not interrupted", False, "Ctrl+C")
    report.finish()
    return report


def prepare_board(args) -> None:
    with Rig(args.bridge_port, args.broker_host, args.broker_port) as rig:
        rig.wait_ready()


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--bridge-port", required=True, help="serial port of the board, e.g. COM4 (or socket://127.0.0.1:7000 for the pretend board)")
    parser.add_argument("--only", default=",".join(ALL_TESTS), help="tests to run, e.g. A-T1,A-T5 (default: all)")
    parser.add_argument("--yes", action="store_true", help="no questions: answer yes to every 'did you see' and press Enter for you (button part: add --skip-button)")
    parser.add_argument("--skip-button", action="store_true", help="A-T5: skip the physical E-stop button part")
    parser.add_argument("--real-glove", action="store_true", help="A-T4: the physical glove is on and paired (glove/state is then judged)")
    parser.add_argument("--broker-host", default=T.BROKER_HOST)
    parser.add_argument("--broker-port", type=int, default=T.BROKER_TCP_PORT)
    args = parser.parse_args()

    names = [n.strip().upper() for n in args.only.split(",") if n.strip()]
    unknown = [n for n in names if n not in ALL_TESTS]
    if unknown:
        parser.error(f"unknown test {unknown}; use {','.join(ALL_TESTS)}")
    if not (MODULE_DIR / "bridge").is_dir():
        parser.error("there is no bridge/ folder here: update this branch from main first")

    reports = [run_one(name, args) for name in names]
    print("\n=== Summary (IMU not used) ===")
    for report in reports:
        print(f"  {report.name}: {report.outcome:<4}  {report.count('PASS')} passed, {report.count('FAIL')} failed, {report.count('SKIP')} skipped")
    print("The servo power may still be ON: use the main switch.")
    return 0 if all(r.outcome == "PASS" for r in reports) else 1


if __name__ == "__main__":
    sys.exit(main())
