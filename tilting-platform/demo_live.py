"""LIVE session with you in control, through the bridge, WITHOUT the IMU. A demo, not one of the A-T tests.
It uses the Rig and the helpers of demo_all.py and the judges of run_test.py.

    python demo_live.py --bridge-port COM4
    python demo_live.py --bridge-port COM4 --led             # the LED firmware: also ask about the LEDs at the end
    python demo_live.py --bridge-port COM4 --skip-glove      # firmware without the fake glove: only simple and ai

It starts at once in SIMPLE mode (the white LED is on). The plate moves; keep the E-stop button within reach.
  mode button   simple -> ai -> glove -> simple ...
  simple        the arrow keys tilt the plate: Up / Down = X+ / X-, Left / Right = Y+ / Y-. Let go and it goes level.
  ai            the A-T3 cases (fixtures/A-T3/cases.json) run by themselves, about 30 s; the LED follows the case's mode.
  glove         as in A-T2: the fake hand of fixtures/A-T2/glove_data.json moves the plate (no physical glove).
  e             software E-stop: the plate levels and stays still.     c   clear it (only the computer clears it)
  physical E-stop: press it, let go, wait a few seconds. The plate stays still until you press [c].
  m             next mode from the keyboard (if the button is not wired)      q   finish
This works in every mode. Every E-stop and every mode is checked (PASS / FAIL); what you did not try is a SKIP.

LEDs (firmware esp32-s3-n16r8-led): white 38 = simple, blue 41 = ai (steady), yellow 40 = glove, red 39 = E-stop,
green 42 = glove calibration (never on: there is no glove).
"""
from __future__ import annotations

import argparse
import bisect
import json
import math
import sys
import time
from collections import deque
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))  # repo root, for `import shared`

from shared import topics as T  # noqa: E402
from shared.bus import Bus  # noqa: E402
import demo_all as base  # noqa: E402
import run_test  # noqa: E402   the repo's A-T3 judges (check_applied, check_rejected, is_level)
from demo_all import HEARTBEAT_S, MAZE_ID, Report, Rig, ask, clamp, hand_timeline, max_applied_deg  # noqa: E402
from demo_glove import expected_tilt  # noqa: E402
from demo_maze import DemoError, MODULE_DIR  # noqa: E402
from fixtures.laptop_stand_in import MODEL_VERSION  # noqa: E402

TICK_S = 0.05                  # 20 Hz
DEFAULT_TILT_DEG = 5.0         # inside what the servos reach with the bench gain
MAX_TILT_DEG = 12.0            # the board's own limit (max_tilt_deg)
FAKE_HAND_TOTAL_S = 1500.0     # the fake hand keeps going this long (the bridge plays it once)
JUDGE_AFTER_S = 1.5            # a mode is judged from this long after it began ...
MIN_JUDGED_S = 2.5             # ... on at least this much data
QUIET_S = 1.5                  # nothing is judged this long after an E-stop begins or ends
ARROW_SETTLE_S = 1.2           # an arrow is checked after it has been the same this long
ARROW_TOLERANCE_DEG = 0.4
ARROW_MIN_SAMPLES = 25         # half a second of platform/state
GLOVE_SETTLE_S = 1.0
GLOVE_TOLERANCE_DEG = 3.0      # A-R2
LEVEL_DEG = 1.0                # A-R5
LEVEL_WITHIN_S = 1.0
E_STOP_SEEN_S = 0.5
LOCK_AFTER_S = 1.0             # from here on the plate must stay level in an E-stop
CLEAR_WITHIN_S = 3.0
TILTED_BEFORE_DEG = 2.0        # an E-stop is only a test if the plate was tilted when it came
STATUS_PERIOD_S = 0.2
STATE_STALE_S = 0.5
LINE_WIDTH = 112
VK_LEFT, VK_UP, VK_RIGHT, VK_DOWN = 0x25, 0x26, 0x27, 0x28


# ---------------------------------------------------------------- the keys
def arrows_available() -> bool:
    return sys.platform == "win32"


def held(vk: int) -> bool:
    import ctypes
    return bool(ctypes.windll.user32.GetAsyncKeyState(vk) & 0x8000)


def arrow_direction() -> tuple[int, int]:
    """(x, y) of the held arrows, each -1, 0 or +1. Up = X+, Down = X-, Left = Y+, Right = Y-."""
    if not arrows_available():
        return 0, 0
    return int(held(VK_UP)) - int(held(VK_DOWN)), int(held(VK_LEFT)) - int(held(VK_RIGHT))


class LiveKeys:
    """One typed key at a time (no Enter needed). The arrow keys are swallowed here: they are read by arrow_direction."""

    def __init__(self) -> None:
        import msvcrt
        self.msvcrt = msvcrt

    def poll(self) -> str | None:
        if not self.msvcrt.kbhit():
            return None
        char = self.msvcrt.getwch()
        if char in ("\x00", "\xe0"):  # an arrow or a function key: a second code follows
            self.msvcrt.getwch()
            return None
        return char.lower()


class ScriptedKeys:
    """--script "5:m,12:e": presses these keys at these seconds. --arrow-script "3-8:up,10-14:left": holds these arrows."""

    def __init__(self, keys: str, arrows: str) -> None:
        self.todo = sorted((float(a), b) for a, b in (item.split(":") for item in keys.split(",") if item))
        self.arrows = []
        for item in (i for i in arrows.split(",") if i):
            span, name = item.split(":")
            start, end = span.split("-")
            self.arrows.append((float(start), float(end), name))
        self.start_s = time.monotonic()

    def poll(self) -> str | None:
        if self.todo and time.monotonic() - self.start_s >= self.todo[0][0]:
            return self.todo.pop(0)[1]
        return None

    def arrow(self) -> tuple[int, int]:
        now_s = time.monotonic() - self.start_s
        x = y = 0
        for start, end, name in self.arrows:
            if start <= now_s < end:
                x += {"up": 1, "down": -1}.get(name, 0)
                y += {"left": 1, "right": -1}.get(name, 0)
        return x, y


def level_time(samples: list[tuple[float, dict]], start_s: float) -> float | None:
    """Seconds after start_s when the applied tilt is level and stays level to the end of samples; None if it is not."""
    for index, (t, _) in enumerate(samples):
        if all(max_applied_deg(m) < LEVEL_DEG for _, m in samples[index:]):
            return max(t - start_s, 0.0)
    return None


# ---------------------------------------------------------------- the A-T3 cases (ai mode)
class LiveRig(Rig):
    """Rig + what the A-T3 cases need: an old game/state, a target on any topic, and the replay writer."""

    def __init__(self, *args, **kwargs) -> None:
        super().__init__(*args, **kwargs)
        self.game_age_s = 0.0
        self.case_target: tuple[str, float, float, str, str] | None = None   # topic, x, y, maze_id, writer
        self.replay = Bus("replay", self.host, self.port)

    def __enter__(self) -> "LiveRig":
        super().__enter__()
        try:
            self.replay.connect()
        except BaseException:
            self.__exit__(None, None, None)
            raise
        return self

    def __exit__(self, *exc) -> None:
        self.case_target = None
        super().__exit__(*exc)
        try:
            self.replay.close()
        except Exception:
            pass

    def set_case(self, game_age_s: float, case_target: tuple[str, float, float, str, str] | None) -> None:
        with self.lock:
            self.game_age_s, self.case_target = game_age_s, case_target

    def _heartbeat(self) -> None:
        next_s = time.monotonic()
        while not self._stop.is_set():
            with self.lock:
                state, mode, maze_id, target = self.game_state, self.game_mode, self.maze_id, self.target
                age_s, case = self.game_age_s, self.case_target
            try:
                fields = {"state": state, "mode": mode, "game_id": self.game_id, "maze_id": maze_id, "elapsed_s": 0.0,
                          "cell": {"row": 0, "col": 0}, "distance_to_exit_cells": 0, "progress_pct": 0.0, "result": "none"}
                msg = {**self.link.game.envelope(T.GAME_STATE), **fields}
                msg["timestamp_s"] -= age_s  # an outdated game/state: sent now, stamped in the past
                self.link.game.publish_raw(T.GAME_STATE, msg)
                if target is not None:
                    self.link.controller.publish(T.CONTROL_TARGET_TILT, {
                        "target_tilt_x_deg": target[0], "target_tilt_y_deg": target[1],
                        "ball_seq": self.link.ball_seq, "maze_id": maze_id})
                    self.link.ball_seq += 1
                    with self.lock:
                        self.last_target_s = time.monotonic()
                if case is not None:
                    topic, x_deg, y_deg, case_maze_id, writer = case
                    case_fields = {"target_tilt_x_deg": x_deg, "target_tilt_y_deg": y_deg,
                                   "ball_seq": self.link.ball_seq, "maze_id": case_maze_id}
                    if topic == T.AI_TARGET_TILT:
                        case_fields["model_version"] = MODEL_VERSION
                    self.link.ball_seq += 1
                    (self.replay if writer == "replay" else self.link.controller).publish(topic, case_fields)
            except Exception as error:  # a stopped heartbeat must be seen by the test
                self.error = error
                return
            next_s += HEARTBEAT_S
            self._stop.wait(max(0.0, next_s - time.monotonic()))


class AiCases:
    """ai mode = the A-T3 cases (fixtures/A-T3/cases.json), one after the other, judged by the repo's own A-T3 judges.
    Each case sets its own game/state, so the board (and its LED) follows the mode of the case that runs."""

    def __init__(self, live: "Live") -> None:
        self.live, self.rig = live, live.rig
        folder = MODULE_DIR / "fixtures" / "A-T3"
        cases_file = json.loads((folder / "cases.json").read_text(encoding="utf-8"))
        self.cases = [{**cases_file["defaults"], **case} for case in cases_file["cases"]]
        self.params = json.loads((folder / "params.json").read_text(encoding="utf-8"))
        self.index = 0
        self.phase, self.phase_s = "start", 0.0
        self.stream_start_s = self.stream_end_s = 0.0
        self.disturbed = False
        self.is_done = False

    def label(self) -> str:
        return f"A-T3 case {self.index + 1}/{len(self.cases)}: {self.cases[self.index]['name']}"

    def stop(self) -> None:
        self.rig.set_case(0.0, None)

    def _go(self, phase: str, now_s: float) -> None:
        self.phase, self.phase_s = phase, now_s

    def tick(self, now_s: float, is_disturbed: bool) -> None:
        self.disturbed = self.disturbed or is_disturbed   # an E-stop in the middle of a case: the case is run again
        case, params, rig = self.cases[self.index], self.params, self.rig
        if self.phase == "start":
            rig.set_game(case["state"], case["mode"], case["maze_id"])
            rig.set_case(case["game_state_age_ms"] / 1000, None)
            self.disturbed = is_disturbed
            self._go("settle", now_s)
        elif self.phase == "settle" and now_s - self.phase_s >= params["settle_s"]:
            rig.set_case(case["game_state_age_ms"] / 1000,
                         (case["topic"], case["target"][0], case["target"][1], case["target_maze_id"], case["writer"]))
            self.stream_start_s = now_s
            self._go("stream", now_s)
        elif self.phase == "stream" and now_s - self.phase_s >= params["stream_s"]:
            rig.set_case(case["game_state_age_ms"] / 1000, None)
            self.stream_end_s = now_s
            self._go("after", now_s)
        elif self.phase == "after" and now_s - self.phase_s >= params["after_stream_s"]:
            self._judge(case, now_s)
        elif self.phase == "level":
            state = self.live.state
            if state is not None and state["source"] == "none" and run_test.is_level(state, params["tolerance_deg"]):
                self._next(now_s)
            elif now_s - self.phase_s >= params["level_timeout_s"]:
                self.live.check(f"ai mode (A-T3) {case['name']}: the plate is level again afterwards", False,
                                f"not level after {params['level_timeout_s']:g} s")
                self._next(now_s)

    def _judge(self, case: dict, now_s: float) -> None:
        if self.disturbed:
            self.live.say(f"{self.label()}: an E-stop came in the middle, the case runs again.")
            self._go("start", now_s)
            return
        live = self.live
        shim = type("T", (), {"check": lambda _, name, is_ok, detail="": live.check(f"ai mode (A-T3) {name}", is_ok, detail)})()
        max_tilt_deg, tol = live.spec["max_tilt_deg"], self.params["tolerance_deg"]
        if case["expect"] == "applied":
            states = [m for t, m in self.rig.samples_since(self.stream_start_s) if t <= self.stream_end_s]
            run_test.check_applied(shim, case, states, max_tilt_deg, tol)
        else:
            states = [m for t, m in self.rig.samples_since(self.stream_start_s) if t <= now_s]
            run_test.check_rejected(shim, case, states, tol)
        self._go("level", now_s)

    def _next(self, now_s: float) -> None:
        self.index += 1
        if self.index >= len(self.cases):
            self.rig.set_case(0.0, None)
            self.rig.set_game("playing", "ai", MAZE_ID)
            self.is_done = True
            self.live.say("ai mode: all A-T3 cases are done. The board waits in ai mode; the mode button goes on.")
            return
        self._go("start", now_s)


# ---------------------------------------------------------------- LIVE
class Live:
    def __init__(self, rig: Rig, report: Report, args, keys, spec: dict, say=print) -> None:
        self.rig, self.report, self.args, self.keys, self.spec, self.say_line = rig, report, args, keys, spec, say
        self.modes = ("simple", "ai") if args.skip_glove else ("simple", "ai", "glove")
        self.mode = "simple"
        self.tilt_deg = min(args.tilt_deg, spec["max_tilt_deg"])
        self.t0 = time.monotonic()
        self.seen_t = self.t0
        self.last_draw_s = 0.0
        self.last_presses: int | None = None
        self.state: dict | None = None
        self.state_t = 0.0
        self.recent: deque[tuple[float, float]] = deque(maxlen=30)   # (time, max applied deg) before the latest sample
        self.was_e_stop = False
        self.quiet_until_s = 0.0
        self.arrow = (0, 0)
        self.arrow_since_s = self.t0
        self.visit: dict | None = None
        self.judged: set[str] = set()
        self.did: set[str] = set()      # "e_stop", "physical"
        self.soft: dict | None = None   # a software E-stop that is being checked
        self.phys: dict | None = None   # an E-stop that the board shows without our command
        self.is_over = False
        self.ai: AiCases | None = None   # the A-T3 cases, while they run in ai mode

    # ------------------------------------------------------------ helpers
    def say(self, text: str) -> None:
        self.say_line("\r" + " " * LINE_WIDTH + "\r" + text)

    def check(self, name: str, is_ok: bool, detail: str = "") -> None:
        self.say("")
        self.report.check(name, is_ok, detail)

    def is_tilted(self) -> bool:
        return self.state is not None and max_applied_deg(self.state) >= TILTED_BEFORE_DEG

    # ------------------------------------------------------------ one tick
    def tick(self, now_s: float) -> bool:
        self.rig.check_alive()
        for t, msg in [(t, m) for t, m in self.rig.samples_since(self.seen_t) if t > self.seen_t]:
            self._on_sample(t, msg)
            self.seen_t = t
        if self.state is not None and now_s - self.state_t > STATE_STALE_S:
            self.state = None
        self._arrows(now_s)
        self._keys(now_s)
        if self.ai is not None:
            is_disturbed = (self.soft is not None or self.phys is not None or now_s < self.quiet_until_s
                            or (self.state is not None and self.state["is_e_stop"]))
            self.ai.tick(now_s, is_disturbed)
            if self.ai.is_done:
                self.judged.add("ai")
                self.ai = None
        self._evaluate(now_s)
        self._draw(now_s)
        return not self.is_over

    def _arrows(self, now_s: float) -> None:
        direction = self.keys.arrow() if hasattr(self.keys, "arrow") else arrow_direction()
        if direction != self.arrow:
            self.arrow, self.arrow_since_s = direction, now_s
        if self.mode == "ai":  # the A-T3 cases send their own targets
            self.rig.set_target(None)
            return
        # the stand-in laptop sends the arrow target; the board takes it in simple mode only
        self.rig.set_target((direction[0] * self.tilt_deg, direction[1] * self.tilt_deg))

    # ------------------------------------------------------------ the board
    def _on_sample(self, t: float, m: dict) -> None:
        self.state, self.state_t = m, t
        if m["is_e_stop"] != self.was_e_stop:
            self.quiet_until_s = t + QUIET_S
            if m["is_e_stop"] and self.soft is None and self.phys is None:
                tilted = any(a >= TILTED_BEFORE_DEG for t_, a in self.recent if t - t_ <= 0.4)
                self.phys = {"at": t, "tilted": tilted, "level_done": False, "violation": None, "clear_sent": None}
                self.did.add("physical")
                self.say("E-STOP from the board (the button?). Let go of the button and wait: the board must stay stopped until you press [c].")
            self.was_e_stop = m["is_e_stop"]
        self.recent.append((t, max_applied_deg(m)))

        presses = m["mode_button_presses"]
        if self.last_presses is not None and presses > self.last_presses and not m["is_e_stop"]:  # a lower count = a restart
            for _ in range(presses - self.last_presses):
                self._next_mode("mode button", t)
        self.last_presses = presses

        if self.visit is None or self.visit["mode"] != self.mode:
            self.visit = {"mode": self.mode, "start_s": t, "samples": [], "arrow_checked": 0, "arrow_errors": 0, "arrow_held": 0}
        if (t - self.visit["start_s"] < JUDGE_AFTER_S or t < self.quiet_until_s or m["is_e_stop"] or m["mode"] != self.mode):
            return
        self.visit["samples"].append((t, m))
        if self.mode == "simple" and t - self.arrow_since_s >= ARROW_SETTLE_S:
            want = (clamp(self.arrow[0] * self.tilt_deg, self.spec["max_tilt_deg"]), clamp(self.arrow[1] * self.tilt_deg, self.spec["max_tilt_deg"]))
            self.visit["arrow_checked"] += 1
            self.visit["arrow_held"] += 1 if self.arrow != (0, 0) else 0
            if (abs(m["applied_tilt_x_deg"] - want[0]) > ARROW_TOLERANCE_DEG or abs(m["applied_tilt_y_deg"] - want[1]) > ARROW_TOLERANCE_DEG
                    or m["source"] != "simple"):
                self.visit["arrow_errors"] += 1

    def _next_mode(self, source: str, now_s: float) -> None:
        self._judge_visit()
        if self.ai is not None:
            self.ai.stop()
            self.ai = None
        self.mode = self.modes[(self.modes.index(self.mode) + 1) % len(self.modes)]
        self.rig.set_game("playing", self.mode)
        self.visit = None
        self.quiet_until_s = now_s + 0.5
        if self.mode == "simple":
            self.say(f"MODE ({source}): simple. Hold the arrow keys to tilt the plate.")
        elif self.mode == "ai":
            self.ai = AiCases(self)
            self.say(f"MODE ({source}): ai. The A-T3 cases run now, one after the other (about 30 s). The LED follows the mode of the case.")
        else:
            self.say(f"MODE ({source}): glove. The plate follows the fake hand.")

    # ------------------------------------------------------------ keys
    def _keys(self, now_s: float) -> None:
        key = self.keys.poll()
        if key == "e":
            self._key_e_stop(now_s)
        elif key == "c":
            self._key_clear(now_s)
        elif key == "m":
            self._next_mode("key m", now_s)
        elif key == "q":
            self.is_over = True

    def _key_e_stop(self, now_s: float) -> None:
        if self.soft is not None or self.phys is not None or (self.state and self.state["is_e_stop"]):
            self.say("Already in E-stop: press [c] first.")
            return
        self.soft = {"sent_s": self.rig.command("e_stop"), "tilted": self.is_tilted(), "seen_s": None, "seen_done": False,
                     "level_done": False, "violation": None, "clear_sent": None, "cleared": False}
        self.did.add("e_stop")
        self.say("E-STOP SENT: the plate must level and stay still, even if you hold an arrow. [c] clears it."
                 + ("" if self.soft["tilted"] else " (the plate was level: hold an arrow when you press [e] to test the leveling)"))

    def _key_clear(self, now_s: float) -> None:
        sent_s = self.rig.command("clear_e_stop")
        if self.soft is not None and self.soft["clear_sent"] is None:
            self.soft["clear_sent"] = sent_s
        elif self.phys is not None and self.phys["clear_sent"] is None:
            self.phys["clear_sent"] = sent_s
        self.say("clear_e_stop sent.")

    # ------------------------------------------------------------ the judges of the modes
    def _judge_visit(self) -> None:
        visit, self.visit = self.visit, None
        if visit is None or len(visit["samples"]) < 2 or visit["samples"][-1][0] - visit["samples"][0][0] < MIN_JUDGED_S:
            return
        mode, samples = visit["mode"], visit["samples"]
        if mode == "ai":  # judged by the A-T3 cases (AiCases), not by these samples
            return
        self.judged.add(mode)
        if mode == "simple":
            by_source = sum(1 for _, m in samples if m["source"] == "simple") / len(samples)
            self.check("simple mode: source = simple", by_source >= 0.95, f"{by_source * 100:.0f}% of {len(samples)} samples")
            if visit["arrow_checked"] >= ARROW_MIN_SAMPLES and visit["arrow_held"] >= ARROW_MIN_SAMPLES:
                errors = visit["arrow_errors"] / visit["arrow_checked"]
                self.check("simple mode: the arrow keys tilt the plate by the angle you hold, and it goes level when you let go",
                           errors <= 0.05, f"{visit['arrow_checked']} samples checked, {errors * 100:.0f}% wrong")
            else:
                self.report.skip("simple mode: the arrow keys", "hold an arrow key for 2 s or more in simple mode")
        else:
            self._judge_glove(samples)

    def _judge_glove(self, samples: list[tuple[float, dict]]) -> None:
        by_source = sum(1 for _, m in samples if m["source"] == "glove" and m["is_glove_connected"]) / len(samples)
        self.check("glove mode: source = glove, glove connected", by_source >= 0.95, f"{by_source * 100:.0f}% of {len(samples)} samples")
        with self.rig.link.lock:
            history = list(self.rig.link.glove_history)
        timeline = hand_timeline(history)
        times = [t for t, _, _ in timeline]
        checked: dict[float, int] = {}
        errors: list[str] = []
        for t, msg in samples:
            index = bisect.bisect_right(times, t) - 1
            if index < 0:
                continue
            _, (hand_x, hand_y), since_s = timeline[index]
            if t - since_s < GLOVE_SETTLE_S:
                continue
            exp_x = expected_tilt(hand_x, self.spec["glove_gain"], self.spec["glove_deadzone_deg"], self.spec["max_tilt_deg"])
            exp_y = expected_tilt(hand_y, self.spec["glove_gain"], self.spec["glove_deadzone_deg"], self.spec["max_tilt_deg"])
            checked[since_s] = checked.get(since_s, 0) + 1
            if abs(msg["applied_tilt_x_deg"] - exp_x) > GLOVE_TOLERANCE_DEG or abs(msg["applied_tilt_y_deg"] - exp_y) > GLOVE_TOLERANCE_DEG:
                errors.append(f"hand ({hand_x:+.1f},{hand_y:+.1f}) wanted ({exp_x:+.1f},{exp_y:+.1f}) got "
                              f"({msg['applied_tilt_x_deg']:+.2f},{msg['applied_tilt_y_deg']:+.2f})")
        if checked:
            self.check(f"glove mode: the plate follows the fake hand within +-{GLOVE_TOLERANCE_DEG:g} deg (as in A-T2)", not errors,
                       "; ".join(errors[:2]) or f"{len(checked)} poses checked")
        else:
            self.report.skip("glove mode: the plate follows the fake hand", "no hand pose lasted long enough: stay in glove mode longer")

    # ------------------------------------------------------------ the checks of the E-stops
    def _evaluate(self, now_s: float) -> None:
        if self.soft is not None:
            self._evaluate_soft(now_s)
        if self.phys is not None:
            self._evaluate_phys(now_s)

    def _evaluate_soft(self, now_s: float) -> None:
        soft, state = self.soft, self.state
        sent_s = soft["sent_s"]
        if state is not None and state["is_e_stop"] and soft["seen_s"] is None:
            soft["seen_s"] = now_s
        if not soft["seen_done"] and now_s - sent_s >= E_STOP_SEEN_S:
            soft["seen_done"] = True
            seen_in_s = None if soft["seen_s"] is None else soft["seen_s"] - sent_s
            self.check(f"software E-stop: shown by the board within {E_STOP_SEEN_S:g} s", seen_in_s is not None and seen_in_s <= E_STOP_SEEN_S,
                       "not shown" if seen_in_s is None else f"{seen_in_s:.2f} s")
        if soft["clear_sent"] is None:
            if state is not None and now_s - sent_s >= LOCK_AFTER_S and soft["violation"] is None:
                if not state["is_e_stop"]:
                    soft["violation"] = "the E-stop ended without [c]"
                elif max_applied_deg(state) >= LEVEL_DEG:
                    soft["violation"] = f"the plate moved ({max_applied_deg(state):.1f} deg) during the E-stop"
            if not soft["level_done"] and now_s - sent_s >= LEVEL_WITHIN_S + 1.0:
                soft["level_done"] = True
                if soft["tilted"]:
                    took_s = level_time(self.rig.samples_since(sent_s), sent_s)
                    self.check(f"software E-stop: the plate is below {LEVEL_DEG:g} deg within {LEVEL_WITHIN_S:g} s",
                               took_s is not None and took_s <= LEVEL_WITHIN_S, "never level" if took_s is None else f"{took_s:.2f} s")
                else:
                    self.report.skip("software E-stop: the plate levels", "it was level already: hold an arrow when you press [e]")
            return
        # [c] was pressed
        if state is not None and not state["is_e_stop"]:
            self.check("software E-stop: it stayed still, with the targets still coming, until you pressed [c]",
                       soft["violation"] is None, soft["violation"] or "")
            self.check("software E-stop: [c] (clear_e_stop from the computer) ends it", True, f"{now_s - soft['clear_sent']:.2f} s")
            self.soft = None
        elif now_s - soft["clear_sent"] > CLEAR_WITHIN_S:
            self.check("software E-stop: [c] (clear_e_stop from the computer) ends it", False, f"still in E-stop after {CLEAR_WITHIN_S:g} s")
            self.soft = None

    def _evaluate_phys(self, now_s: float) -> None:
        phys, state = self.phys, self.state
        if not phys["level_done"] and now_s - phys["at"] >= LEVEL_WITHIN_S + 1.0:
            phys["level_done"] = True
            if phys["tilted"]:
                took_s = level_time(self.rig.samples_since(phys["at"]), phys["at"])
                self.check(f"physical E-stop: the plate is below {LEVEL_DEG:g} deg within {LEVEL_WITHIN_S:g} s",
                           took_s is not None and took_s <= LEVEL_WITHIN_S, "never level" if took_s is None else f"{took_s:.2f} s")
            else:
                self.report.skip("physical E-stop: the plate levels", "it was level already: hold an arrow when you press the button")
        if phys["clear_sent"] is None:
            if state is not None and now_s - phys["at"] >= LOCK_AFTER_S and phys["violation"] is None:
                if not state["is_e_stop"]:
                    phys["violation"] = "the E-stop ended without [c]"
                elif max_applied_deg(state) >= LEVEL_DEG:
                    phys["violation"] = f"the plate moved ({max_applied_deg(state):.1f} deg) during the E-stop"
            return
        # [c] was pressed
        if state is not None and not state["is_e_stop"]:
            self.check("physical E-stop: it stayed still, with the targets still coming, until you pressed [c]",
                       phys["violation"] is None, phys["violation"] or "")
            self.check("physical E-stop: [c] (clear_e_stop from the computer) ends it", True, f"{now_s - phys['clear_sent']:.2f} s")
            self.phys = None
        elif now_s - phys["clear_sent"] > CLEAR_WITHIN_S:
            self.say("Still in E-stop: is the button released? Let go of it and press [c] again.")
            phys["clear_sent"] = None

    # ------------------------------------------------------------ the end
    def finish(self) -> None:
        self.rig.set_target(None)
        if self.ai is not None:
            self.ai.stop()
        self._judge_visit()
        for mode in self.modes:
            if mode not in self.judged:
                self.report.skip(f"{mode} mode", "not judged: stay in the mode for a few seconds (mode button or [m])")
        for key, text in (("e_stop", "software E-stop [e]"), ("physical", "physical E-stop button")):
            if key not in self.did:
                self.report.skip(text, "not tried")
        if self.soft is not None:
            self.report.skip("software E-stop end", "[c] was not pressed")
        if self.phys is not None:
            self.report.skip("physical E-stop end", "[c] was not pressed")
        self.report.skip("plate level measured with the IMU", "the IMU is not used: the applied tilt and your eyes judge")
        print()
        self.report.check("you saw: the plate stopped at every E-stop and stayed still until [c], and each mode did what it should",
                          ask("Did the plate stop at every E-stop, stay still until clear, and does each mode do what it should?", self.args.yes))
        if self.args.led:
            self.report.check("you saw: the LEDs matched (white = simple, blue = ai, yellow = glove, red = E-stop, green never)",
                              ask("Did the LEDs match: white = simple, blue = ai, yellow = glove, red = E-stop, green never on? (all steady)", self.args.yes))

    def _draw(self, now_s: float) -> None:
        if now_s - self.last_draw_s < STATUS_PERIOD_S:
            return
        self.last_draw_s = now_s
        s = self.state
        if s is None:
            line = f"{now_s - self.t0:5.1f}s  NO DATA from the board"
        else:
            flag = "E-STOP" if s["is_e_stop"] else ""
            line = (f"{now_s - self.t0:5.1f}s {s['mode']:<6} {flag:<13} src={s['source']:<6} applied=({s['applied_tilt_x_deg']:+5.1f},"
                    f"{s['applied_tilt_y_deg']:+5.1f}) IMU=({s['tilt_x_deg']:+5.1f},{s['tilt_y_deg']:+5.1f}) "
                    + (self.ai.label() if self.ai is not None else f"arrow={self.arrow}"))
        print("\r" + line.ljust(LINE_WIDTH), end="", flush=True)


def run_live(rig: Rig, report: Report, args) -> None:
    rig.wait_ready()
    spec = rig.spec()
    print(__doc__.split("It starts at once", 1)[1].split("This works", 1)[0].rstrip())
    if not arrows_available() and not args.script and not args.arrow_script:
        print("  (the arrow keys need Windows: simple mode will only be level)")
    if args.script or args.arrow_script:
        keys = ScriptedKeys(args.script, args.arrow_script)
    else:
        keys = LiveKeys()
    live = Live(rig, report, args, keys, spec)
    rig.set_game("playing", "simple")
    try:
        while live.tick(time.monotonic()):
            time.sleep(TICK_S)
    finally:
        print()
    live.finish()


# ---------------------------------------------------------------- main
def fake_hand_steps() -> list[dict]:
    one_round = [{k: s[k] for k in ("hand_tilt_x_deg", "hand_tilt_y_deg", "hold_s")} for s in base.load_a_t2_fixture()["steps"]]
    round_s = sum(float(s["hold_s"]) for s in one_round)
    return one_round * max(1, math.ceil(FAKE_HAND_TOTAL_S / round_s))


def run_one(args) -> Report:
    report = Report("LIVE")
    print("\n=== LIVE ===")
    try:
        inject = None if args.skip_glove else fake_hand_steps()
        with LiveRig(args.bridge_port, args.broker_host, args.broker_port, inject) as rig:
            run_live(rig, report, args)
    except DemoError as error:
        report.check("the test could run", False, str(error))
    except KeyboardInterrupt:
        report.check("the test was not interrupted", False, "Ctrl+C")
    report.finish()
    return report


def tilt_arg(text: str) -> float:
    value = float(text)
    if not 0.0 < value <= MAX_TILT_DEG:
        raise argparse.ArgumentTypeError(f"use more than 0 and at most {MAX_TILT_DEG:g} deg")
    return value


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--bridge-port", required=True, help="serial port of the board, e.g. COM4 (or socket://127.0.0.1:7000 for the pretend board)")
    parser.add_argument("--tilt-deg", type=tilt_arg, default=DEFAULT_TILT_DEG, help="the angle of an arrow key (default 5, at most 12)")
    parser.add_argument("--yes", action="store_true", help="no questions: answer yes for you")
    parser.add_argument("--skip-glove", action="store_true", help="firmware without the fake glove: only the simple and ai modes")
    parser.add_argument("--led", action="store_true", help="the LED firmware: ask at the end if the LEDs matched the modes")
    parser.add_argument("--script", default="", help='self-test: keys without a person, e.g. "5:e,10:c,26:q"')
    parser.add_argument("--arrow-script", default="", help='self-test: arrows without a person, e.g. "2-8:up,10-14:left"')
    parser.add_argument("--broker-host", default=T.BROKER_HOST)
    parser.add_argument("--broker-port", type=int, default=T.BROKER_TCP_PORT)
    args = parser.parse_args()
    if not (MODULE_DIR / "bridge").is_dir():
        parser.error("there is no bridge/ folder here: update this branch from main first")

    report = run_one(args)
    print(f"\n=== Summary (IMU not used) ===\n  {report.name}: {report.outcome:<4}  {report.count('PASS')} passed, "
          f"{report.count('FAIL')} failed, {report.count('SKIP')} skipped")
    print("The servo power may still be ON: use the main switch.")
    return 0 if report.outcome == "PASS" else 1


if __name__ == "__main__":
    sys.exit(main())
