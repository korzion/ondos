"""Tests of B · Glove Controller (design document B.9).

    python run_test.py --list
    python run_test.py <TEST-ID> [--input DIR]

Inputs are in fixtures/<TEST-ID>/. Each test prints PASS or FAIL for every check;
see shared/testing/runner.py for the helpers (check, load_json, play_fixture, observe, checklist).
"""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))  # repo root, for `import shared`
sys.path.insert(0, str(Path(__file__).resolve().parent / "tools"))  # analysis of the serial logs

import bt2_analysis  # noqa: E402
import bt3_analysis  # noqa: E402
import bt4_analysis  # noqa: E402
from bt1_analysis import analyse, parse_glove_log, parse_receiver_log  # noqa: E402
from session_log import parse_log  # noqa: E402
from shared.testing import TestSuite  # noqa: E402

suite = TestSuite(__file__)


# B-R1 / B-T1: 50 ± 2 Hz, at most 2 % loss, 95th percentile of RTT/2 at most 30 ms.
B_T1_RATE_HZ = 50.0
B_T1_RATE_TOLERANCE_HZ = 2.0
B_T1_MAX_LOSS_PERCENT = 2.0
B_T1_MAX_DELAY_P95_MS = 30.0
# ASSUMPTION (#41): the method says "60 s" and "the receiver echoes every 10th one", but not how much a capture may
# differ from that. A person stops the logs by hand, so 58 s still counts; 5 echoes per second give 290 delays in
# 58 s, and 100 are enough for a 95th percentile. STARTING VALUES.
B_T1_MIN_DURATION_S = 58.0
B_T1_MIN_DELAY_SAMPLES = 100


@suite.test("B-T1", "Rate and delay", requirement="B-R1")
def b_t1(t):
    result = analyse(parse_glove_log(t.path("glove.log").read_text(encoding="utf-8", errors="replace")),
                     parse_receiver_log(t.path("receiver.log").read_text(encoding="utf-8", errors="replace")))
    t.check("no error lines in the logs", not result.errors, ", ".join(sorted(set(result.errors))))
    t.check(f"the capture lasts at least {B_T1_MIN_DURATION_S:.0f} s", result.duration_s >= B_T1_MIN_DURATION_S,
            f"{result.duration_s:.1f} s")
    rate_text = "no packets" if result.rate_hz is None else f"{result.rate_hz:.2f} Hz"
    t.check(f"rate {B_T1_RATE_HZ:.0f} ± {B_T1_RATE_TOLERANCE_HZ:.0f} Hz",
            result.rate_hz is not None and abs(result.rate_hz - B_T1_RATE_HZ) <= B_T1_RATE_TOLERANCE_HZ, rate_text)
    t.check(f"loss at most {B_T1_MAX_LOSS_PERCENT:.0f} %", result.loss_percent <= B_T1_MAX_LOSS_PERCENT,
            f"{result.loss_percent:.2f} % ({result.sent_count - result.received_count} of {result.sent_count} lost)")
    t.check("no seq arrives twice (one run, not two captures mixed)", result.duplicate_count == 0,
            f"{result.duplicate_count} repeated rx lines")
    t.check(f"at least {B_T1_MIN_DELAY_SAMPLES} delay samples", len(result.delay_ms) >= B_T1_MIN_DELAY_SAMPLES,
            f"{len(result.delay_ms)} echoes, {result.unmatched_echo_count} without a tx line")
    t.check(f"95th percentile of RTT/2 at most {B_T1_MAX_DELAY_P95_MS:.0f} ms",
            result.delay_p95_ms is not None and result.delay_p95_ms <= B_T1_MAX_DELAY_P95_MS,
            "no echoes" if result.delay_p95_ms is None else f"{result.delay_p95_ms:.1f} ms")


# B-R2 / B-T2: at most 100 ms from the arrival of a Haptic to the motor-on.
B_T2_MAX_DELAY_MS = 100.0


@suite.test("B-T2", "Vibration patterns", requirement="B-R2")
def b_t2(t):
    try:
        cases = bt2_analysis.parse_cases(t.path("haptic_cases.csv").read_text(encoding="utf-8"))
    except ValueError as error:
        t.check("haptic_cases.csv is valid", False, str(error))
        return
    t.check("haptic_cases.csv has cases", len(cases) > 0, f"{len(cases)} cases")
    entries = parse_log(t.path("capture.log").read_text(encoding="utf-8", errors="replace"))
    for result in bt2_analysis.analyse(cases, entries):
        case = result.case
        name = (f"case {result.index}: pattern {case.pattern_id}, {case.intensity_pct} %, {case.duration_ms} ms, "
                f"vibration {'on' if case.is_vibration_enabled else 'off'}")
        t.check(f"{name}: the glove got the packet (haptic_rx)", result.haptic_rx_count == 1,
                f"{result.haptic_rx_count} haptic_rx lines")
        if result.error_lines:
            t.check(f"{name}: no error lines", False, ", ".join(result.error_lines))
        if case.expects_motor:
            t.check(f"{name}: motor on within {B_T2_MAX_DELAY_MS:.0f} ms",
                    result.delay_ms is not None and result.delay_ms <= B_T2_MAX_DELAY_MS,
                    "no motor_on" if result.delay_ms is None else f"{result.delay_ms:.2f} ms")
        else:
            t.check(f"{name}: the motor stays off", result.motor_on_count == 0,
                    f"{result.motor_on_count} motor_on lines")


@suite.test("B-T3", "Disconnect", requirement="B-R4")
def b_t3(t):
    result = bt3_analysis.analyse(parse_log(t.path("capture.log").read_text(encoding="utf-8", errors="replace")))
    t.check("no error lines in the logs", not result.errors, ", ".join(sorted(set(result.errors))))
    if not t.check("the script stopped GameInfo (gameinfo off)", result.has_gameinfo_off):
        return
    t.check("the receiver confirmed gameinfo off (ok line)", result.has_ok_for_off)
    t.check("the glove was quiet while GameInfo flowed", not result.is_pattern_played_before_off)
    limit_s = bt3_analysis.DISCONNECT_LIMIT_S + bt3_analysis.MEASUREMENT_MARGIN_S
    t.check(f"the disconnected pattern within {limit_s:.2f} s of gameinfo off",
            result.pattern_delay_s is not None and result.pattern_delay_s <= limit_s,
            "no pattern" if result.pattern_delay_s is None else f"{result.pattern_delay_s:.3f} s")
    t.check(f"GloveData keeps arriving for {bt3_analysis.MIN_TIME_AFTER_PATTERN_S:.0f} s after the pattern",
            result.rx_after_pattern_count > 0 and result.time_after_pattern_s >= bt3_analysis.MIN_TIME_AFTER_PATTERN_S,
            f"{result.rx_after_pattern_count} rx lines, {result.time_after_pattern_s:.1f} s")
    t.check(f"no gap between rx lines above {bt3_analysis.MAX_GLOVE_DATA_GAP_S * 1000:.0f} ms",
            result.max_gap_s is not None and result.max_gap_s < bt3_analysis.MAX_GLOVE_DATA_GAP_S,
            "no rx lines" if result.max_gap_s is None else f"longest gap {result.max_gap_s * 1000:.0f} ms")


@suite.test("B-T4", "Calibration and signs", requirement="B-R3")
def b_t4(t):
    result = bt4_analysis.analyse(parse_log(t.path("capture.log").read_text(encoding="utf-8", errors="replace")))
    t.check("no error lines in the logs", not result.errors, ", ".join(sorted(set(result.errors))))
    t.check("the receiver raised calibrate twice (ok,calibrate)", result.calibrate_ack_count >= 2,
            f"{result.calibrate_ack_count} ok lines")
    t.check("the glove played the Calibrated pattern (motor_on,4) after each calibrate",
            len(result.calibrate_motor_on) >= 2 and all(result.calibrate_motor_on),
            f"{sum(result.calibrate_motor_on)} of {len(result.calibrate_motor_on)} calibrate commands")
    for phase in bt4_analysis.PHASES:
        reading = result.readings.get(phase)
        samples = 0 if reading is None else reading.sample_count
        if not t.check(f"{phase}: at least {bt4_analysis.MIN_SAMPLES} GloveData samples",
                       samples >= bt4_analysis.MIN_SAMPLES, f"{samples} samples"):
            continue
        if phase in (bt4_analysis.PHASE_HOLD_A, bt4_analysis.PHASE_HOLD_B):
            limit = bt4_analysis.HELD_LIMIT_DEG
            t.check(f"{phase}: the held position reads 0 ± {limit:.0f}°",
                    abs(reading.mean_x_deg) <= limit and abs(reading.mean_y_deg) <= limit,
                    f"x {reading.mean_x_deg:+.2f}°, y {reading.mean_y_deg:+.2f}°")
            t.check(f"{phase}: is_calibrated is 1", reading.is_calibrated_always)
        elif phase in bt4_analysis.TILT_PHASES:
            axis, sign = bt4_analysis.TILT_PHASES[phase]
            other_axis = bt4_analysis.AXIS_Y if axis == bt4_analysis.AXIS_X else bt4_analysis.AXIS_X
            change = sign * bt4_analysis.tilt_change_deg(reading, axis)
            cross = abs(bt4_analysis.tilt_change_deg(reading, other_axis))
            t.check(f"{phase}: {axis} goes {'positive' if sign > 0 else 'negative'} by at least "
                    f"{bt4_analysis.MIN_TILT_DEG:.0f}°", change >= bt4_analysis.MIN_TILT_DEG,
                    f"{axis} {sign * change:+.2f}°")
            t.check(f"{phase}: the other axis ({other_axis}) changes less", cross < change,
                    f"{other_axis} {bt4_analysis.tilt_change_deg(reading, other_axis):+.2f}°")
        else:
            difference = bt4_analysis.position_b_difference_deg(reading)
            t.check(f"{phase}: position B reads at least {bt4_analysis.MIN_POSITION_B_DIFFERENCE_DEG:.0f}° away from "
                    "the first zero", difference >= bt4_analysis.MIN_POSITION_B_DIFFERENCE_DEG,
                    f"x {reading.mean_x_deg:+.2f}°, y {reading.mean_y_deg:+.2f}°")


if __name__ == "__main__":
    suite.main()
