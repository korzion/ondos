"""Glove demo of A · Tilting Platform, through the bridge (IF-02 over MQTT). Separate from demo_maze.py.

    python demo_glove.py --bridge-port COM4                # FAKE hand: the bridge injects the glove data
    python demo_glove.py --real-glove --bridge-port COM4   # the physical glove (bridge may already run: leave out --bridge-port)

Fake hand: needs the firmware test build (pio run -e esp32-s3-n16r8-test -t upload, from firmware/): it
accepts the injected glove data. The demo writes a hand route (X and Y tilts, smooth ramps) and starts
the bridge with --inject; the bridge plays it once, when the game is playing in glove mode. Pause or an
E-stop does not stop the fake hand: it only makes the plate level, and the demo then checks less.
With --real-glove you move your hand; the plate must follow it. The demo does not send any target tilt: it only plays
GameManager (game/state: mode = glove, state = playing) and watches the result.

What it shows live: the hand tilt (glove/state), the tilt the plate was told to take (platform/state
applied_tilt), and the IMU angle of the plate (relative to the start, the first second is 0).

What it checks: the plate follows the hand the way the firmware must (A-R2):
    expected = sign(hand) * max(0, |hand| - glove_deadzone_deg) * glove_gain, limited to +-max_tilt_deg
(the three values are read from platform/variables_spec). At least --pass-pct of the samples must be
within --tolerance-deg of the expected tilt.

Needs: the MQTT broker, the bridge, the real firmware with the glove wired (GloveHandler), the glove
switched on and paired. GameManager, the controllers and the Control Station must not run.

Keys while it runs:  e = E-stop   c = clear E-stop   p = pause / resume   m = next mode
                     g = calibrate the glove   q = quit
The physical E-stop button and the mode button work too. The plate only follows the glove in glove mode:
in the other modes (simple, ai) it stays level.
"""
from __future__ import annotations

import argparse
import json
import math
import os
import subprocess
import sys
import tempfile
import threading
import time
from collections import deque
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))  # repo root, for `import shared`

from shared import topics as T  # noqa: E402
from demo_maze import (BusLink, DemoError, E_STOP_CONFIRM_S, KeyReader, MODULE_DIR, STATE_STALE_S,  # noqa: E402
                       STATUS_PERIOD_S, TICK_S, ZERO_TIME_S, ZERO_WARN_DEG, start_bridge)

INJECT_SAMPLE_RATE_HZ = 50.0
INJECT_STEP_S = 0.1           # the fake hand moves in steps of this length (a smooth ramp, not a jump)
HAND_SPEED_DEG_S = 14.0       # how fast the fake hand tilts; the plate's own limit is 60 deg/s
HAND_HOLD_S = 0.8             # the fake hand stays at every corner this long
HAND_START_S = 1.2            # the fake hand lies level this long first

MODES = ("glove", "simple", "ai")
MAZE_ID = "demo"
LINE_WIDTH = 112
GLOVE_STALE_S = 0.5           # no glove/state this long = the glove is gone
SETTLE_S = 1.0                # after the plate starts to follow (or follows again), these seconds are not checked
# Used when platform/variables_spec is missing: PlatformSettings defaults of the firmware.
DEFAULT_MAX_TILT_DEG, DEFAULT_GAIN, DEFAULT_DEADZONE_DEG = 12.0, 1.0, 1.5


def expected_tilt(hand_deg: float, gain: float, deadzone_deg: float, max_tilt_deg: float) -> float:
    """What the firmware makes of a hand tilt (PlatformController::applyDeadzoneAndGain + clampTilt)."""
    magnitude = abs(hand_deg) - deadzone_deg
    if magnitude <= 0.0:
        return 0.0
    return max(-max_tilt_deg, min(max_tilt_deg, math.copysign(magnitude * gain, hand_deg)))


def build_hand_script(hand_deg: float) -> list[dict]:
    """A fake hand that tilts around like a player: X and Y several times, in steps for InjectGloveData."""
    corners = [(0.0, 0.0), (hand_deg, 0.0), (hand_deg, hand_deg), (-hand_deg, hand_deg), (-hand_deg, -hand_deg),
               (hand_deg, -hand_deg), (hand_deg, 0.0), (0.0, 0.0)]
    steps = [{"hand_tilt_x_deg": 0.0, "hand_tilt_y_deg": 0.0, "hold_s": HAND_START_S}]
    for (x0, y0), (x1, y1) in zip(corners, corners[1:]):
        count = max(1, round(math.hypot(x1 - x0, y1 - y0) / HAND_SPEED_DEG_S / INJECT_STEP_S))
        for i in range(1, count + 1):
            steps.append({"hand_tilt_x_deg": x0 + (x1 - x0) * i / count,
                          "hand_tilt_y_deg": y0 + (y1 - y0) * i / count, "hold_s": INJECT_STEP_S})
        steps.append({"hand_tilt_x_deg": x1, "hand_tilt_y_deg": y1, "hold_s": HAND_HOLD_S})
    return steps


def start_bridge_with_inject(serial_port: str, host: str, port: int, steps: list[dict]) -> subprocess.Popen:
    """The bridge streams the steps as InjectGloveData as soon as game/state is playing in glove mode (once per start)."""
    if not (MODULE_DIR / "bridge").is_dir():
        raise DemoError("there is no bridge/ folder in this branch: copy it from main first (see the README of the demo)")
    inject_path = Path(tempfile.gettempdir()) / "ondos-demo-glove-data.json"
    inject_path.write_text(json.dumps({"sample_rate_hz": INJECT_SAMPLE_RATE_HZ, "steps": steps}), encoding="utf-8")
    log_path = Path(tempfile.gettempdir()) / "ondos-demo-bridge.log"
    print(f"Starting the bridge on {serial_port} with a fake glove (log: {log_path})")
    env = {**os.environ, "PYTHONPATH": str(MODULE_DIR.parent) + os.pathsep + os.environ.get("PYTHONPATH", "")}
    return subprocess.Popen([sys.executable, "-m", "bridge", "--port", serial_port, "--broker-host", host,
                             "--broker-port", str(port), "--inject", str(inject_path)],
                            cwd=MODULE_DIR, env=env, stdout=open(log_path, "w", encoding="utf-8"), stderr=subprocess.STDOUT)


class GloveLink(BusLink):
    """BusLink + glove/state and the platform variables."""

    def __init__(self, host: str, port: int) -> None:
        super().__init__(host, port)
        self.glove: dict | None = None
        self.glove_s = 0.0
        self.glove_arrivals: deque[float] = deque(maxlen=200)
        self.spec: dict | None = None

    def start(self) -> None:
        super().start()
        self.game.subscribe(T.GLOVE_STATE, self._on_glove_state)
        self.game.subscribe(T.variables_spec("platform"), self._on_spec)

    def _on_glove_state(self, topic: str, msg: dict, t_recv: float) -> None:
        with self.lock:
            self.glove, self.glove_s = msg, time.monotonic()
            self.glove_arrivals.append(self.glove_s)

    def _on_spec(self, topic: str, msg: dict, t_recv: float) -> None:
        with self.lock:
            self.spec = msg

    def latest_glove(self, now_s: float) -> tuple[dict | None, float]:
        with self.lock:
            return self.glove, now_s - self.glove_s

    def glove_rate_hz(self, now_s: float) -> float:
        with self.lock:
            return sum(1 for t in self.glove_arrivals if now_s - t <= 1.0)

    def platform_variable(self, name: str):
        with self.lock:
            spec = self.spec
        if spec is None:
            return None
        return next((v["value"] for v in spec["variables"] if v["name"] == name), None)


class GloveDemo:
    def __init__(self, link, duration_s: float, tolerance_deg: float, pass_pct: float, ready_wait_s: float,
                 say=print, is_fake: bool = False) -> None:
        self.link = link
        self.is_fake = is_fake  # the glove is the bridge's fake data: it starts only when the game is playing
        self.duration_s = duration_s
        self.tolerance_deg = tolerance_deg
        self.pass_pct = pass_pct
        self.ready_wait_s = ready_wait_s
        self.say_line = say

        self.stage = "wait"  # wait -> zero -> run -> finishing -> done
        self.start_s: float | None = None
        self.last_tick_s: float | None = None
        self.last_draw_s = 0.0
        self.game_id = time.strftime("%Y%m%d-%H%M%S")
        self.game_state, self.result = "ready", "none"
        self.mode = "glove"
        self.is_paused = False
        self.run_time_s = 0.0
        self.finish_until_s = 0.0

        self.state: dict | None = None
        self.has_data = False
        self.glove: dict | None = None
        self.has_glove_data = False
        self.was_e_stop = False
        self.was_fault = "none"
        self.was_glove_connected: bool | None = None
        self.e_stop_sent_s: float | None = None
        self.e_stop_seen = False
        self.last_clear_s = -10.0
        self.last_presses: int | None = None
        self.said_glove_hint = False
        self.said_no_spec = False

        self.zero_since_s = 0.0
        self.zero_samples: list[tuple[float, float]] = []
        self.offset = (0.0, 0.0)

        self.following_s = 0.0  # how long the plate has been following without a break
        self.samples = self.within = 0
        self.max_error_deg = self.error_sum_deg = 0.0
        self.max_hand_deg = self.max_applied_deg = 0.0
        self.glove_lost_count = 0
        self.rate_sum_hz = 0.0
        self.rate_count = 0

    # ------------------------------------------------------------ helpers
    def say(self, text: str) -> None:
        self.say_line("\r" + " " * LINE_WIDTH + "\r" + text)

    @property
    def is_halted(self) -> bool:
        return bool(self.state and self.state["is_e_stop"]) or self.e_stop_sent_s is not None

    def imu(self) -> tuple[float, float]:
        if self.state is None:
            return 0.0, 0.0
        return self.state["tilt_x_deg"] - self.offset[0], self.state["tilt_y_deg"] - self.offset[1]

    def hand(self) -> tuple[float, float]:
        if self.glove is None:
            return 0.0, 0.0
        return self.glove["hand_tilt_x_deg"], self.glove["hand_tilt_y_deg"]

    def settings(self) -> tuple[float, float, float]:
        """(max_tilt_deg, glove_gain, glove_deadzone_deg) as the bridge sent them to the board."""
        values = (self.link.platform_variable("max_tilt_deg"), self.link.platform_variable("glove_gain"),
                  self.link.platform_variable("glove_deadzone_deg"))
        if any(v is None for v in values):
            if not self.said_no_spec:
                self.said_no_spec = True
                self.say("WARNING: no platform/variables_spec yet: using the firmware defaults for the expected tilt.")
            return DEFAULT_MAX_TILT_DEG, DEFAULT_GAIN, DEFAULT_DEADZONE_DEG
        return float(values[0]), float(values[1]), float(values[2])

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
        glove, glove_age_s = self.link.latest_glove(now_s)
        self.has_glove_data = glove is not None and glove_age_s < GLOVE_STALE_S and bool(glove["is_connected"])
        if glove is not None:
            self.glove = glove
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
    def _is_glove_connected(self) -> bool:
        return bool(self.has_data and self.state["is_glove_connected"] and self.has_glove_data)

    def _follow_board(self, state: dict, now_s: float) -> None:
        if state["is_e_stop"] != self.was_e_stop:
            self.was_e_stop = state["is_e_stop"]
            if state["is_e_stop"]:
                self.e_stop_seen = True
                self.say("E-STOP: the plate is held level. Release the button if it is pressed, then press [c].")
            else:
                self.say("E-stop cleared.")
        if self.e_stop_sent_s is not None and self.e_stop_seen and not state["is_e_stop"]:
            self.e_stop_sent_s = None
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
        elif key == "g":
            self.link.send_command("calibrate_glove")
            self.say("calibrate_glove sent: hold the glove still (the board ignores it while playing).")
        elif key == "q":
            if self.stage in ("wait", "zero", "run"):
                self._finish(now_s, "stopped")
        if self.e_stop_sent_s is not None and not self.e_stop_seen and now_s - self.e_stop_sent_s > E_STOP_CONFIRM_S:
            self.say("WARNING: the board did not confirm the E-stop. The plate is held level here; check the bridge.")
            self.e_stop_sent_s = now_s

    def _next_mode(self, source: str) -> None:
        self.mode = MODES[(MODES.index(self.mode) + 1) % len(MODES)]
        if self.mode == "glove":
            self.say(f"MODE ({source}): glove, the plate follows the glove again.")
        else:
            self.say(f"MODE ({source}): {self.mode}. The plate only follows the glove in glove mode: press the mode button again.")

    # ------------------------------------------------------------ stages
    def _wait_ready(self, now_s: float) -> None:
        self.game_state = "ready"
        state = self.state if self.has_data else None
        is_board_ready = (state is not None and state["is_laptop_connected"] and not state["is_e_stop"]
                          and state["fault"] == "none")
        if is_board_ready and (self.is_fake or self._is_glove_connected()):
            self.zero_since_s, self.zero_samples = now_s, []
            self.last_presses = state["mode_button_presses"]
            self.was_glove_connected = not self.is_fake
            self.stage = "zero"
            self.say("Board ready. Keep the plate still: the IMU of the first second is 0.")
            return
        if is_board_ready and not self.said_glove_hint and now_s - self.start_s > 3.0:
            self.said_glove_hint = True
            self.say("Board ready, waiting for the glove: switch it on and keep it near the platform.")
        if state is not None and state["is_laptop_connected"] and state["is_e_stop"] and now_s - self.last_clear_s >= 1.0:
            self.last_clear_s = now_s
            self.link.send_command("clear_e_stop")  # left over from an earlier run; refused while the button is pressed
        if now_s - self.start_s > self.ready_wait_s:
            if state is None:
                raise DemoError("no platform/state: are the broker, the bridge and the board running, and is the port right?")
            if is_board_ready:
                raise DemoError("no glove: is it switched on and paired, and does this firmware pass the glove on "
                                f"(is_glove_connected={state['is_glove_connected']}, glove/state={'yes' if self.glove else 'never'})?")
            raise DemoError(f"the board is not ready: laptop={state['is_laptop_connected']} e_stop={state['is_e_stop']} "
                            f"fault={state['fault']}")

    def _zero(self, now_s: float) -> None:
        self.game_state = "ready"
        if not self.has_data:
            self.zero_since_s, self.zero_samples = now_s, []
            return
        if self.state["is_e_stop"] or self.state["fault"] != "none":
            self.stage, self.start_s = "wait", now_s
            return
        self.zero_samples.append((self.state["tilt_x_deg"], self.state["tilt_y_deg"]))
        if now_s - self.zero_since_s < ZERO_TIME_S:
            return
        count = len(self.zero_samples)
        self.offset = (sum(s[0] for s in self.zero_samples) / count, sum(s[1] for s in self.zero_samples) / count)
        self.say(f"IMU at start: x={self.offset[0]:+.2f} y={self.offset[1]:+.2f} deg ({count} samples) = 0 from now on.")
        if max(abs(self.offset[0]), abs(self.offset[1])) > ZERO_WARN_DEG:
            self.say(f"WARNING: the plate was not level at the start (more than {ZERO_WARN_DEG:.0f} deg).")
        max_tilt, gain, deadzone = self.settings()
        self.stage, self.run_time_s = "run", 0.0
        who = "The fake hand moves" if self.is_fake else "Move your hand"
        self.say(f"{who} for {self.duration_s:.0f} s: the plate follows (deadzone {deadzone:g} deg, gain {gain:g}, "
                 f"limit {max_tilt:g} deg). Keys: [e] E-stop [c] clear [p] pause [m] mode [g] calibrate [q] quit")

    def _is_active(self) -> bool:
        s = self.state
        return (self.has_data and not self.is_halted and not self.is_paused and self.mode == "glove"
                and s["fault"] == "none" and s["is_laptop_connected"])

    def _run(self, dt_s: float, now_s: float) -> None:
        if self.is_halted:
            self.game_state = "e_stop"
        elif self.is_paused:
            self.game_state = "paused"
        else:
            self.game_state = "playing"

        is_glove_connected = self._is_glove_connected()
        if self.was_glove_connected != is_glove_connected:
            self.was_glove_connected = is_glove_connected
            if is_glove_connected:
                self.say("Fake glove data is flowing." if self.is_fake else "Glove connected.")
            elif self.is_fake:
                self.say("The fake hand script is over.")
            else:
                self.glove_lost_count += 1
                self.say("GLOVE LOST: the plate must go level. Check the glove (battery, distance).")

        if not self._is_active():
            self.following_s = 0.0
            return
        self.run_time_s += dt_s
        if not is_glove_connected:
            self.following_s = 0.0
            return
        self.following_s += dt_s

        hand_x, hand_y = self.hand()
        self.max_hand_deg = max(self.max_hand_deg, abs(hand_x), abs(hand_y))
        self.max_applied_deg = max(self.max_applied_deg, abs(self.state["applied_tilt_x_deg"]),
                                   abs(self.state["applied_tilt_y_deg"]))
        self.rate_sum_hz += self.link.glove_rate_hz(now_s)
        self.rate_count += 1
        if self.following_s >= SETTLE_S:
            self._check_sample()
        if self.run_time_s >= self.duration_s:
            self._finish(now_s, "completed")

    def _check_sample(self) -> None:
        max_tilt, gain, deadzone = self.settings()
        hand_x, hand_y = self.hand()
        error_deg = max(abs(self.state["applied_tilt_x_deg"] - expected_tilt(hand_x, gain, deadzone, max_tilt)),
                        abs(self.state["applied_tilt_y_deg"] - expected_tilt(hand_y, gain, deadzone, max_tilt)))
        self.samples += 1
        self.within += error_deg <= self.tolerance_deg
        self.error_sum_deg += error_deg
        self.max_error_deg = max(self.max_error_deg, error_deg)

    def _finish(self, now_s: float, result: str) -> None:
        self.stage, self.result = "finishing", result
        self.game_state = "finished"
        self.finish_until_s = now_s + 0.3
        self.say(f"Demo {result}.")

    # ------------------------------------------------------------ output
    def _publish_game_state(self) -> None:
        progress = min(100.0, 100.0 * self.run_time_s / self.duration_s) if self.duration_s > 0 else 0.0
        self.link.publish_game_state({
            "state": self.game_state, "mode": self.mode, "game_id": self.game_id, "maze_id": MAZE_ID,
            "elapsed_s": self.run_time_s, "cell": {"row": 0, "col": 0},
            "distance_to_exit_cells": 0, "progress_pct": progress, "result": self.result})

    def status_line(self, now_s: float) -> str:
        if self.stage == "wait":
            return f"{now_s - self.start_s:5.1f}s waiting for the board and the glove ..."
        s = self.state
        hand_x, hand_y = self.hand()
        imu_x, imu_y = self.imu()
        flags = ""
        if not self.has_data:
            flags = "  NO DATA"
        elif self.is_halted:
            flags = "  E-STOP"
        elif self.is_paused:
            flags = "  PAUSED"
        elif s["fault"] != "none":
            flags = f"  FAULT:{s['fault']}"
        elif not self._is_glove_connected():
            flags = "  NO GLOVE"
        elif self.mode != "glove":
            flags = "  WAITING FOR glove mode"
        return (f"{self.run_time_s:5.1f}s hand=({hand_x:+5.1f},{hand_y:+5.1f}) "
                f"plate=({s['applied_tilt_x_deg']:+5.1f},{s['applied_tilt_y_deg']:+5.1f}) "
                f"IMU=({imu_x:+5.1f},{imu_y:+5.1f}) mode={s['mode']} btn={s['mode_button_presses']} "
                f"src={s['source']} glove={self.link.glove_rate_hz(now_s):.0f}Hz{flags}")

    def _draw(self, now_s: float) -> None:
        if now_s - self.last_draw_s < STATUS_PERIOD_S or self.stage == "done":
            return
        self.last_draw_s = now_s
        self.say_line("\r" + self.status_line(now_s).ljust(LINE_WIDTH)[:LINE_WIDTH], end="")

    def summary(self) -> bool:
        """Prints the result; True when the plate followed the hand."""
        pct = 100.0 * self.within / self.samples if self.samples else 0.0
        mean_error = self.error_sum_deg / self.samples if self.samples else 0.0
        rate = self.rate_sum_hz / self.rate_count if self.rate_count else 0.0
        print(f"\n\nResult: {self.result}")
        print(f"  checked samples      : {self.samples} (the first {SETTLE_S:g} s of every follow are not checked)")
        print(f"  within +-{self.tolerance_deg:g} deg       : {pct:.1f} %  (needs {self.pass_pct:g} %)")
        print(f"  error plate vs hand  : mean {mean_error:.2f} deg, max {self.max_error_deg:.2f} deg")
        print(f"  largest hand tilt    : {self.max_hand_deg:.1f} deg;  largest plate command: {self.max_applied_deg:.1f} deg")
        print(f"  glove packets        : {rate:.0f} Hz on average;  glove lost {self.glove_lost_count} time(s)")
        is_ok = self.result == "completed" and self.samples >= 20 and pct >= self.pass_pct
        if self.result == "completed" and self.samples < 20:
            print("  Not enough samples: was the glove connected and the mode glove most of the time?")
        print("PASS" if is_ok else "FAIL")
        return is_ok


# ---------------------------------------------------------------- main
def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--bridge-port", help="serial port of the board, e.g. COM4: start the bridge on it (default: it is already running)")
    parser.add_argument("--broker-host", default=T.BROKER_HOST)
    parser.add_argument("--broker-port", type=int, default=T.BROKER_TCP_PORT)
    parser.add_argument("--real-glove", action="store_true",
                        help="use the physical glove (default: a fake hand: the bridge injects the glove data, needs --bridge-port)")
    parser.add_argument("--hand-deg", type=float, default=7.0, help="tilt of the fake hand at its corners (default: %(default)s)")
    parser.add_argument("--duration-s", type=float, default=60.0, help="with --real-glove: how long the plate follows the glove (default: %(default)s)")
    parser.add_argument("--tolerance-deg", type=float, default=3.0, help="plate command vs expected tilt (default: %(default)s)")
    parser.add_argument("--pass-pct", type=float, default=90.0, help="share of samples within the tolerance (default: %(default)s)")
    parser.add_argument("--ready-wait-s", type=float, default=30.0, help="how long to wait for the board and the glove (default: %(default)s)")
    args = parser.parse_args()

    is_fake = not args.real_glove
    steps = build_hand_script(min(abs(args.hand_deg), 10.0)) if is_fake else []
    duration_s = sum(step["hold_s"] for step in steps) + 1.0 if is_fake else args.duration_s
    bridge = None
    link = GloveLink(args.broker_host, args.broker_port)
    demo = GloveDemo(link, duration_s, args.tolerance_deg, args.pass_pct, args.ready_wait_s,
                     say=lambda text, **kw: print(text, flush=True, **kw), is_fake=is_fake)
    is_ok = False
    try:
        if is_fake and not args.bridge_port:
            raise DemoError("the fake glove is injected by the bridge: add --bridge-port COM4 (or use --real-glove)")
        if is_fake:
            bridge = start_bridge_with_inject(args.bridge_port, args.broker_host, args.broker_port, steps)
        elif args.bridge_port:
            bridge = start_bridge(args.bridge_port, args.broker_host, args.broker_port)
        try:
            link.start()
        except OSError:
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
        print("\nStopped with Ctrl+C: the plate goes level.")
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
