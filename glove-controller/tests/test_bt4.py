"""Tests of B-T4: the analysis, the PASS/FAIL of run_test.py and the bench driver. Run from the repository root:
python -m pytest glove-controller/tests -q"""
import subprocess
import sys
from pathlib import Path

import pytest

MODULE_DIR = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(MODULE_DIR / "tools"))

import bench_session  # noqa: E402
import bt4_analysis  # noqa: E402
from session_log import LogEntry, format_entry  # noqa: E402

SAMPLES = 30  # 0.6 s at 50 Hz


def phase_lines(name, mean_x, mean_y, t_s, is_calibrated=1, samples=SAMPLES):
    entries = [LogEntry(t_s, "pc", f"phase,{name}")]
    entries += [LogEntry(t_s + 0.01 * (i + 1), "receiver",
                         f"rx,{i},{i * 20000},{mean_x:.2f},{mean_y:.2f},{is_calibrated}") for i in range(samples)]
    entries.append(LogEntry(t_s + 0.01 * (samples + 1), "pc", "phase_end"))
    return entries


def good_capture(**overrides):
    """A good B-T4 capture; `overrides` maps a phase to (mean_x, mean_y) or to a dict of phase_lines arguments."""
    values = {"hold_a": (0.2, -0.3), "right": (15.0, 2.0), "left": (-14.0, -1.0), "forward": (1.0, 16.0),
              "back": (-1.0, -15.0), "position_b": (9.0, -6.0), "hold_b": (-0.4, 0.5)}
    values.update(overrides)
    entries = [LogEntry(0.1, "pc", "calibrate"), LogEntry(0.11, "receiver", "ok,calibrate,1000"),
               LogEntry(0.5, "glove", "motor_on,4,7000"),
               LogEntry(18.5, "pc", "calibrate"), LogEntry(18.51, "receiver", "ok,calibrate,2000"),
               LogEntry(18.9, "glove", "motor_on,4,9000")]
    for index, phase in enumerate(bt4_analysis.PHASES):
        value = values[phase]
        if value is None:
            continue
        arguments = value if isinstance(value, dict) else {"mean_x": value[0], "mean_y": value[1]}
        entries += phase_lines(phase, t_s=1.0 + 3.0 * index, **arguments)
    return entries


def write_capture(tmp_path, entries):
    (tmp_path / "capture.log").write_text("\n".join(format_entry(e) for e in entries) + "\n", encoding="utf-8")
    return tmp_path


def run_b_t4(directory=None):
    command = [sys.executable, str(MODULE_DIR / "run_test.py"), "B-T4"]
    if directory is not None:
        command += ["--input", str(directory)]
    completed = subprocess.run(command, capture_output=True, text=True, timeout=60)
    return completed.returncode, completed.stdout


def failed_lines(output):
    return [line for line in output.splitlines() if line.startswith("  FAIL")]


# ------------------------------------------------------------------ analysis
def test_the_mean_and_the_largest_value_of_a_phase_are_read():
    entries = [LogEntry(0, "pc", "phase,right"), LogEntry(0.1, "receiver", "rx,1,1,10.0,2.0,1"),
               LogEntry(0.2, "receiver", "rx,2,2,14.0,-4.0,1"), LogEntry(0.3, "pc", "phase_end")]
    reading = bt4_analysis.analyse(entries).readings["right"]
    assert (reading.sample_count, reading.mean_x_deg, reading.mean_y_deg) == (2, 12.0, -1.0)
    assert (reading.max_abs_x_deg, reading.max_abs_y_deg) == (14.0, 4.0)
    assert reading.is_calibrated_always


def test_lines_outside_a_phase_are_not_samples():
    entries = [LogEntry(0, "receiver", "rx,0,0,50.0,50.0,1"), LogEntry(1, "pc", "phase,right"),
               LogEntry(1.1, "receiver", "rx,1,1,10.0,0.0,1"), LogEntry(1.2, "pc", "phase_end"),
               LogEntry(2, "receiver", "rx,2,2,50.0,50.0,1")]
    assert bt4_analysis.analyse(entries).readings["right"].sample_count == 1


def test_glove_lines_are_not_samples():
    entries = [LogEntry(1, "pc", "phase,right"), LogEntry(1.1, "glove", "rx,1,1,10.0,0.0,1"),
               LogEntry(1.2, "pc", "phase_end")]
    assert bt4_analysis.analyse(entries).readings["right"].sample_count == 0


def test_is_calibrated_must_be_1_on_every_line():
    entries = phase_lines("hold_a", 0.0, 0.0, 0.0) + [LogEntry(5, "pc", "phase,hold_b"),
                                                       LogEntry(5.1, "receiver", "rx,1,1,0.0,0.0,0"),
                                                       LogEntry(5.2, "pc", "phase_end")]
    readings = bt4_analysis.analyse(entries).readings
    assert readings["hold_a"].is_calibrated_always and not readings["hold_b"].is_calibrated_always


def test_one_line_without_is_calibrated_in_a_phase_is_enough_to_fail_it():
    entries = [LogEntry(0, "pc", "phase,hold_a"), LogEntry(0.1, "receiver", "rx,1,1,0.0,0.0,1"),
               LogEntry(0.2, "receiver", "rx,2,2,0.0,0.0,0"), LogEntry(0.3, "receiver", "rx,3,3,0.0,0.0,1"),
               LogEntry(0.4, "pc", "phase_end")]
    assert not bt4_analysis.analyse(entries).readings["hold_a"].is_calibrated_always


def test_garbled_rx_lines_are_skipped():
    entries = [LogEntry(0, "pc", "phase,right"), LogEntry(0.1, "receiver", "rx,1,1,abc,2.0,1"),
               LogEntry(0.2, "receiver", "rx,1,1,3.0"), LogEntry(0.3, "receiver", "rx,1,1,5.0,1.0,1"),
               LogEntry(0.4, "pc", "phase_end")]
    assert bt4_analysis.analyse(entries).readings["right"].sample_count == 1


def test_the_receiver_acknowledgements_of_calibrate_are_counted_and_errors_collected():
    result = bt4_analysis.analyse(good_capture() + [LogEntry(1, "receiver", "err,rx_queue_full"),
                                                    LogEntry(1, "glove", "err,x")])
    assert result.calibrate_ack_count == 2 and result.errors == ["receiver: err,rx_queue_full", "glove: err,x"]


def test_the_position_b_difference_is_the_larger_axis():
    reading = bt4_analysis.PhaseReading(sample_count=1, mean_x_deg=-3.0, mean_y_deg=7.0)
    assert bt4_analysis.position_b_difference_deg(reading) == 7.0


def test_a_phase_that_is_not_in_the_capture_is_not_in_the_result():
    assert "back" not in bt4_analysis.analyse(good_capture(back=None)).readings


# ------------------------------------------------------------------ run_test.py B-T4
def test_the_example_capture_of_the_fixtures_passes():
    code, output = run_b_t4()
    assert code == 0 and "B-T4: PASS" in output, output


def test_a_good_capture_passes(tmp_path):
    code, output = run_b_t4(write_capture(tmp_path, good_capture()))
    assert code == 0, output


@pytest.mark.parametrize("name, overrides, failing_check", [
    ("zero is off in A", {"hold_a": (1.5, 0.0)}, "hold_a: the held position reads 0"),
    ("zero is off in A on y", {"hold_a": (0.0, -1.5)}, "hold_a: the held position reads 0"),
    ("zero is off in B", {"hold_b": (0.2, 1.2)}, "hold_b: the held position reads 0"),
    ("not calibrated in B", {"hold_b": {"mean_x": 0.0, "mean_y": 0.0, "is_calibrated": 0}},
     "hold_b: is_calibrated is 1"),
    ("right has the wrong sign", {"right": (-15.0, 2.0)}, "right: x goes positive"),
    ("left has the wrong sign", {"left": (14.0, -1.0)}, "left: x goes negative"),
    ("forward has the wrong sign", {"forward": (1.0, -16.0)}, "forward: y goes positive"),
    ("back has the wrong sign", {"back": (-1.0, 15.0)}, "back: y goes negative"),
    ("tilt too small", {"right": (6.0, 0.5)}, "right: x goes positive by at least 10"),
    ("right moves the wrong axis", {"right": (11.0, 14.0)}, "right: the other axis (y) changes less"),
    ("forward moves the wrong axis", {"forward": (17.0, 12.0)}, "forward: the other axis (x) changes less"),
    ("axes swapped", {"right": (1.0, 16.0)}, "right: x goes positive"),
    ("B is the same as A", {"position_b": (1.0, -2.0)}, "position_b: position B reads at least 5"),
    ("too few samples", {"left": {"mean_x": -14.0, "mean_y": -1.0, "samples": 10}},
     "left: at least 20 GloveData samples"),
    ("a phase is missing", {"back": None}, "back: at least 20 GloveData samples"),
])
def test_a_bad_capture_fails_on_the_right_check(tmp_path, name, overrides, failing_check):
    code, output = run_b_t4(write_capture(tmp_path, good_capture(**overrides)))
    assert code == 1 and "B-T4: FAIL" in output, name
    assert any(failing_check in line for line in failed_lines(output)), output


@pytest.mark.parametrize("hold, passes", [((0.95, -0.95), True), ((1.05, 0.0), False)])
def test_the_held_limit_is_one_degree(tmp_path, hold, passes):
    assert (run_b_t4(write_capture(tmp_path, good_capture(hold_a=hold)))[0] == 0) is passes


@pytest.mark.parametrize("tilt, passes", [(10.5, True), (9.5, False)])
def test_the_smallest_tilt_is_ten_degrees(tmp_path, tilt, passes):
    assert (run_b_t4(write_capture(tmp_path, good_capture(right=(tilt, 0.0))))[0] == 0) is passes


def test_the_glove_must_play_the_calibrated_pattern_after_each_calibrate(tmp_path):
    without_first = [e for e in good_capture() if e.text != "motor_on,4,7000"]
    without_second = [e for e in good_capture() if e.text != "motor_on,4,9000"]
    for entries in (without_first, without_second):
        code, output = run_b_t4(write_capture(tmp_path, entries))
        assert code == 1 and any("Calibrated pattern" in line for line in failed_lines(output)), output


def test_a_motor_on_of_another_pattern_is_not_the_calibrated_pattern():
    entries = [LogEntry(e.t_s, e.source, "motor_on,1,7000") if e.text == "motor_on,4,7000" else e
               for e in good_capture()]
    assert bt4_analysis.analyse(entries).calibrate_motor_on == [False, True]


def test_the_calibrated_pattern_must_come_after_the_command_and_before_the_next_phase():
    early = [LogEntry(0.05, "glove", "motor_on,4,1")]  # before any calibrate: belongs to nothing
    late = [LogEntry(1.5, "glove", "motor_on,4,2")]  # hold_a has started at 1.0
    entries = [e for e in good_capture() if e.text != "motor_on,4,7000"] + early + late
    entries.sort(key=lambda e: e.t_s)
    assert bt4_analysis.analyse(entries).calibrate_motor_on == [False, True]


def test_the_motor_lines_of_the_receiver_do_not_count():
    entries = [LogEntry(e.t_s, "receiver", e.text) if e.text == "motor_on,4,7000" else e for e in good_capture()]
    assert bt4_analysis.analyse(entries).calibrate_motor_on == [False, True]


def test_one_calibrate_command_is_not_enough(tmp_path):
    entries = [e for e in good_capture() if e.text != "ok,calibrate,2000"]
    code, output = run_b_t4(write_capture(tmp_path, entries))
    assert code == 1 and any("raised calibrate twice" in line for line in failed_lines(output))


def test_an_error_line_fails_the_test(tmp_path):
    code, output = run_b_t4(write_capture(tmp_path, good_capture() + [LogEntry(5, "receiver", "err,echo_send")]))
    assert code == 1 and any("no error lines" in line for line in failed_lines(output))


def test_a_missing_capture_fails(tmp_path):
    assert run_b_t4(tmp_path)[0] == 1


# ------------------------------------------------------------------ bench driver
class FakeBench(bench_session.Bench):
    def __init__(self):
        self.calls = []

    def ask(self, message):
        self.calls.append(("ask", message))

    def note(self, text):
        self.calls.append(("note", text))

    def send(self, command):
        self.calls.append(("send", command))

    def wait(self, seconds):
        self.calls.append(("wait", seconds))


def test_the_b_t4_driver_runs_the_phases_in_the_order_of_the_analysis():
    bench = FakeBench()
    bench_session.run_b_t4(bench)
    notes = [text for kind, text in bench.calls if kind == "note" and text != "phase_end"]
    assert notes == [f"phase,{phase}" for phase in bt4_analysis.PHASES]
    assert [text for kind, text in bench.calls if kind == "send"] == ["vibration on", "calibrate", "calibrate"]
    assert sum(1 for kind, _ in bench.calls if kind == "ask") == 6  # A, right, left, forward, back, B


def test_every_phase_is_closed_and_the_calibration_comes_before_hold_a_and_hold_b():
    bench = FakeBench()
    bench_session.run_b_t4(bench)
    kinds = [(kind, text) for kind, text in bench.calls if kind in ("send", "note")]
    assert kinds.count(("note", "phase_end")) == len(bt4_analysis.PHASES)
    assert kinds.index(("send", "calibrate")) < kinds.index(("note", "phase,hold_a"))
    second_calibrate = len(kinds) - 1 - kinds[::-1].index(("send", "calibrate"))
    assert kinds.index(("note", "phase,position_b")) < second_calibrate < kinds.index(("note", "phase,hold_b"))


def test_the_calibration_gets_time_to_settle_before_a_held_position_is_measured():
    bench = FakeBench()
    bench_session.run_b_t4(bench)
    first_send = bench.calls.index(("send", "calibrate"))
    assert bench.calls[first_send + 1] == ("wait", bench_session.CALIBRATE_SETTLE_S)
    assert bench_session.CALIBRATE_SETTLE_S > 1.0  # calibrate_request stays 1 for 1 s on the receiver


def test_vibration_is_switched_on_and_settled_before_the_operator_is_asked():
    """The glove plays the Calibrated pattern only with vibration on (and the setting travels in GameInfo, 5 Hz)."""
    bench = FakeBench()
    bench_session.run_b_t4(bench)
    assert bench.calls[0] == ("send", "vibration on")
    assert bench.calls[1] == ("wait", bench_session.VIBRATION_SETTLE_S)
    assert bench.calls[2][0] == "ask"
