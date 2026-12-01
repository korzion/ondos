"""Tests of B-T2 and B-T3: the session log, the analyses, the PASS/FAIL of run_test.py and the bench driver.
Run from the repository root:  python -m pytest glove-controller/tests -q"""
import subprocess
import sys
import threading
from pathlib import Path

import pytest

MODULE_DIR = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(MODULE_DIR / "tools"))

import bench_session  # noqa: E402
import bt2_analysis  # noqa: E402
import bt3_analysis  # noqa: E402
from bt2_analysis import CLOCK_MODULO_US, HapticCase  # noqa: E402
from session_log import LogEntry, format_entry, parse_log, split_by_source  # noqa: E402

CASES_CSV = ("pattern_id,intensity_pct,duration_ms,vibration_enabled\n"
             "1,100,0,1\n3,60,300,1\n2,100,0,0\n9,100,0,1\n4,0,0,1\n")


# ------------------------------------------------------------------ session log
def test_a_log_line_round_trips():
    entry = LogEntry(12.3456, "glove", "motor_on,3,4294967000")
    assert parse_log(format_entry(entry)) == [entry]


def test_a_garbled_log_line_is_skipped():
    text = "1.0\tglove\tok\nnot a line\nabc\tglove\tx\n2.0\tprinter\tx\n3.0\tpc\tgameinfo off\n"
    assert [e.text for e in parse_log(text)] == ["ok", "gameinfo off"]


def test_lines_are_read_in_the_order_of_their_time():
    text = "2.0\tglove\tb\n1.0\treceiver\ta\n2.0\tpc\tc\n"
    assert [e.text for e in parse_log(text)] == ["a", "b", "c"]


# ------------------------------------------------------------------ B-T2: cases
def test_the_cases_file_is_read():
    cases = bt2_analysis.parse_cases(CASES_CSV)
    assert cases[1] == HapticCase(3, 60, 300, True)
    assert [case.expects_motor for case in cases] == [True, True, False, False, False]


@pytest.mark.parametrize("pattern_id, intensity_pct, is_enabled, expected", [
    (1, 100, True, True), (4, 1, True, True), (1, 100, False, False), (1, 0, True, False),
    (5, 100, True, False), (9, 100, True, False), (2, 100, True, True),
])
def test_when_the_motor_is_expected_to_start(pattern_id, intensity_pct, is_enabled, expected):
    assert HapticCase(pattern_id, intensity_pct, 0, is_enabled).expects_motor is expected


@pytest.mark.parametrize("text, message", [
    ("pattern_id,intensity_pct,duration_ms\n1,100,0\n", "no column vibration_enabled"),
    ("pattern_id,intensity_pct,duration_ms,vibration_enabled\n0,100,0,1\n", "disconnected"),
    ("pattern_id,intensity_pct,duration_ms,vibration_enabled\n1,101,0,1\n", "intensity_pct 0-100"),
    ("pattern_id,intensity_pct,duration_ms,vibration_enabled\n1,100,70000,1\n", "duration_ms 0-65535"),
    ("pattern_id,intensity_pct,duration_ms,vibration_enabled\n1,100,0,maybe\n", "must be 0 or 1"),
    ("pattern_id,intensity_pct,duration_ms,vibration_enabled\nx,100,0,1\n", "line 2"),
])
def test_a_bad_cases_file_is_refused_with_the_reason(text, message):
    with pytest.raises(ValueError, match=message):
        bt2_analysis.parse_cases(text)


# ------------------------------------------------------------------ B-T2: analysis
def case_entries(index, case, rx_us=1000, motor_us=1500, t_s=0.0, extra=()):
    """The lines of one case: the marker, then what the glove printed."""
    entries = [LogEntry(t_s, "pc", f"case,{index},{case.pattern_id},{case.intensity_pct},{case.duration_ms},1")]
    if rx_us is not None:
        entries.append(LogEntry(t_s + 0.1, "glove", f"haptic_rx,{case.pattern_id},{rx_us}"))
    if motor_us is not None:
        entries.append(LogEntry(t_s + 0.1, "glove", f"motor_on,{case.pattern_id},{motor_us}"))
    return entries + list(extra)


def test_the_delay_is_the_difference_of_the_two_glove_times():
    case = HapticCase(1, 100, 0, True)
    result = bt2_analysis.analyse([case], case_entries(0, case, rx_us=10_000, motor_us=10_750))[0]
    assert result.delay_ms == pytest.approx(0.75) and result.haptic_rx_count == 1 and result.motor_on_count == 1


def test_the_delay_across_the_wrap_of_the_glove_clock():
    case = HapticCase(2, 100, 0, True)
    entries = case_entries(0, case, rx_us=CLOCK_MODULO_US - 200, motor_us=400)
    assert bt2_analysis.analyse([case], entries)[0].delay_ms == pytest.approx(0.6)


def test_a_slow_motor_is_measured():
    case = HapticCase(1, 100, 0, True)
    assert bt2_analysis.analyse([case], case_entries(0, case, rx_us=0, motor_us=150_000))[0].delay_ms == 150.0


def test_a_case_without_a_motor_on_has_no_delay():
    case = HapticCase(1, 100, 0, True)
    result = bt2_analysis.analyse([case], case_entries(0, case, motor_us=None))[0]
    assert result.delay_ms is None and result.motor_on_count == 0


def test_the_lines_of_each_case_stay_with_their_case():
    first, second = HapticCase(1, 100, 0, True), HapticCase(2, 100, 0, False)
    entries = case_entries(0, first, 100, 600) + case_entries(1, second, 5000, None, t_s=2.0)
    results = bt2_analysis.analyse([first, second], entries)
    assert (results[0].motor_on_count, results[1].motor_on_count) == (1, 0)
    assert (results[0].haptic_rx_count, results[1].haptic_rx_count) == (1, 1)


def test_a_motor_on_of_another_pattern_is_not_this_case():
    case = HapticCase(1, 100, 0, False)
    other = LogEntry(0.2, "glove", "motor_on,3,9000")
    result = bt2_analysis.analyse([case], case_entries(0, case, motor_us=None, extra=[other]))[0]
    assert result.delay_ms is None and result.motor_on_count == 1


def test_a_haptic_rx_of_another_pattern_is_not_the_haptic_of_the_case():
    case = HapticCase(1, 100, 0, True)
    other = LogEntry(0.05, "glove", "haptic_rx,3,500")
    result = bt2_analysis.analyse([case], case_entries(0, case, rx_us=10_000, motor_us=10_400, extra=[other]))[0]
    assert result.haptic_rx_count == 1 and result.delay_ms == pytest.approx(0.4)


def test_a_motor_on_while_vibration_is_off_is_counted():
    case = HapticCase(1, 100, 0, False)
    assert bt2_analysis.analyse([case], case_entries(0, case))[0].motor_on_count == 1


def test_a_haptic_that_never_arrived_is_visible():
    case = HapticCase(1, 100, 0, True)
    assert bt2_analysis.analyse([case], case_entries(0, case, rx_us=None, motor_us=None))[0].haptic_rx_count == 0


def test_a_case_that_was_never_run_has_nothing():
    case = HapticCase(1, 100, 0, True)
    result = bt2_analysis.analyse([case], [])[0]
    assert result.haptic_rx_count == 0 and result.motor_on_count == 0


def test_error_lines_of_the_glove_belong_to_the_running_case():
    case = HapticCase(1, 100, 0, True)
    entries = case_entries(0, case, extra=[LogEntry(0.3, "glove", "err,echo_queue_full")])
    assert bt2_analysis.analyse([case], entries)[0].error_lines == ["glove: err,echo_queue_full"]


def test_error_lines_of_the_receiver_belong_to_the_running_case():
    case = HapticCase(1, 100, 0, True)
    entries = case_entries(0, case, extra=[LogEntry(0.3, "receiver", "err,haptic_send")])
    assert bt2_analysis.analyse([case], entries)[0].error_lines == ["receiver: err,haptic_send"]


def test_receiver_lines_do_not_count_as_glove_lines():
    case = HapticCase(1, 100, 0, False)
    entries = case_entries(0, case, motor_us=None, extra=[LogEntry(0.3, "receiver", "motor_on,1,5")])
    assert bt2_analysis.analyse([case], entries)[0].motor_on_count == 0


# ------------------------------------------------------------------ B-T3
def rx_lines(start_s, end_s, step_s=0.02):
    entries, t_s, seq = [], start_s, 0
    while t_s <= end_s:
        entries.append(LogEntry(t_s, "receiver", f"rx,{seq},{int(t_s * 1e6)},0.00,0.00,1"))
        t_s, seq = t_s + step_s, seq + 1
    return entries


def disconnect_log(off_s=3.0, pattern_after_s=0.9, rx_until_s=6.0, rx_gap=None, pattern_before_s=None, with_ok=True):
    entries = [LogEntry(0.1, "pc", "gameinfo on")] + rx_lines(0.2, rx_until_s)
    if rx_gap is not None:
        entries = [e for e in entries if not (rx_gap[0] < e.t_s < rx_gap[1])]
    entries.append(LogEntry(off_s, "pc", "gameinfo off"))
    if with_ok:
        entries.append(LogEntry(off_s + 0.01, "receiver", "ok,gameinfo_off,1"))
    if pattern_after_s is not None:
        entries.append(LogEntry(off_s + pattern_after_s, "glove", "motor_on,0,123456"))
    if pattern_before_s is not None:
        entries.append(LogEntry(pattern_before_s, "glove", "motor_on,0,100"))
    return sorted(entries, key=lambda e: e.t_s)


def test_a_good_disconnect():
    result = bt3_analysis.analyse(disconnect_log())
    assert result.pattern_delay_s == pytest.approx(0.9) and result.has_ok_for_off
    assert result.max_gap_s == pytest.approx(0.02, abs=1e-6) and result.rx_after_pattern_count > 100
    assert result.time_after_pattern_s == pytest.approx(2.1) and not result.is_pattern_played_before_off


def test_the_time_starts_at_gameinfo_off_not_at_the_start_of_the_capture():
    assert bt3_analysis.analyse(disconnect_log(off_s=4.0, pattern_after_s=0.7, rx_until_s=7.0)).pattern_delay_s == \
        pytest.approx(0.7)


def test_a_late_pattern_is_measured():
    assert bt3_analysis.analyse(disconnect_log(pattern_after_s=1.3)).pattern_delay_s == pytest.approx(1.3)


def test_no_pattern_means_no_delay():
    result = bt3_analysis.analyse(disconnect_log(pattern_after_s=None))
    assert result.pattern_delay_s is None and result.rx_after_pattern_count == 0


def test_a_pattern_in_the_second_before_gameinfo_off_is_a_failure_of_the_glove():
    result = bt3_analysis.analyse(disconnect_log(pattern_before_s=2.0))
    assert result.is_pattern_played_before_off


def test_a_pattern_long_before_gameinfo_off_is_the_start_of_the_glove_not_a_failure():
    assert not bt3_analysis.analyse(disconnect_log(pattern_before_s=0.3)).is_pattern_played_before_off


def test_the_longest_gap_between_rx_lines_is_found():
    result = bt3_analysis.analyse(disconnect_log(rx_gap=(4.0, 4.4)))
    assert 0.4 < result.max_gap_s < 0.5


def test_the_time_from_gameinfo_off_to_the_first_rx_line_is_a_gap_too():
    result = bt3_analysis.analyse(disconnect_log(rx_gap=(3.0, 3.6)))
    assert 0.6 < result.max_gap_s < 0.7


def test_rx_that_stops_after_the_pattern_leaves_a_gap_to_the_end_of_the_capture():
    result = bt3_analysis.analyse(disconnect_log(rx_until_s=4.0) + [LogEntry(6.0, "pc", "gameinfo on")])
    assert result.max_gap_s == pytest.approx(2.0, abs=0.05)


def test_no_rx_lines_at_all_have_no_gap():
    entries = [LogEntry(1.0, "pc", "gameinfo off"), LogEntry(1.9, "glove", "motor_on,0,5")]
    assert bt3_analysis.analyse(entries).max_gap_s is None


def test_a_log_without_gameinfo_off():
    result = bt3_analysis.analyse(rx_lines(0.0, 1.0))
    assert not result.has_gameinfo_off and result.pattern_delay_s is None


def test_a_motor_on_of_another_pattern_is_not_the_disconnected_pattern():
    entries = disconnect_log(pattern_after_s=None) + [LogEntry(3.5, "glove", "motor_on,2,5")]
    assert bt3_analysis.analyse(entries).pattern_delay_s is None


def test_err_lines_of_both_boards_are_collected():
    entries = disconnect_log() + [LogEntry(1.0, "glove", "err,esp_now_init"),
                                  LogEntry(1.1, "receiver", "err,rx_queue_full")]
    assert bt3_analysis.analyse(entries).errors == ["glove: err,esp_now_init", "receiver: err,rx_queue_full"]


# ------------------------------------------------------------------ run_test.py B-T2 and B-T3
def run_test(test_id, directory=None):
    command = [sys.executable, str(MODULE_DIR / "run_test.py"), test_id]
    if directory is not None:
        command += ["--input", str(directory)]
    completed = subprocess.run(command, capture_output=True, text=True, timeout=60)
    return completed.returncode, completed.stdout


def failed_lines(output):
    return [line for line in output.splitlines() if line.startswith("  FAIL")]


@pytest.mark.parametrize("test_id", ["B-T2", "B-T3"])
def test_the_example_capture_of_the_fixtures_passes(test_id):
    code, output = run_test(test_id)
    assert code == 0 and f"{test_id}: PASS" in output, output


def write_b_t3(tmp_path, entries):
    (tmp_path / "capture.log").write_text("\n".join(format_entry(e) for e in entries) + "\n", encoding="utf-8")


@pytest.mark.parametrize("name, kwargs, failing_check", [
    ("late", {"pattern_after_s": 1.1}, "the disconnected pattern within 1.02 s"),
    ("never", {"pattern_after_s": None}, "the disconnected pattern within 1.02 s"),
    ("early", {"pattern_before_s": 2.5}, "the glove was quiet while GameInfo flowed"),
    ("gap", {"rx_gap": (4.0, 4.35)}, "no gap between rx lines above 300 ms"),
    ("no ok", {"with_ok": False}, "the receiver confirmed gameinfo off"),
    ("short", {"rx_until_s": 3.9}, "GloveData keeps arriving"),
])
def test_b_t3_fails_a_bad_capture_on_the_right_check(tmp_path, name, kwargs, failing_check):
    write_b_t3(tmp_path, disconnect_log(**kwargs))
    code, output = run_test("B-T3", tmp_path)
    assert code == 1 and "B-T3: FAIL" in output, name
    assert any(failing_check in line for line in failed_lines(output)), output


def test_b_t3_passes_the_limit_with_the_margin(tmp_path):
    write_b_t3(tmp_path, disconnect_log(pattern_after_s=1.015))
    assert run_test("B-T3", tmp_path)[0] == 0


def b_t2_directory(tmp_path, motor_delay_us=500, drop_haptic_rx=False, motor_when_off=False, error=False,
                   receiver_error=False):
    cases = bt2_analysis.parse_cases(CASES_CSV)
    (tmp_path / "haptic_cases.csv").write_text(CASES_CSV, encoding="utf-8")
    entries = []
    for index, case in enumerate(cases):
        t_s = index * 2.0
        entries.append(LogEntry(t_s, "pc", f"case,{index},{case.pattern_id}"))
        if not (drop_haptic_rx and index == 0):
            entries.append(LogEntry(t_s + 0.1, "glove", f"haptic_rx,{case.pattern_id},1000"))
        if case.expects_motor or (motor_when_off and index == 2):
            entries.append(LogEntry(t_s + 0.1, "glove", f"motor_on,{case.pattern_id},{1000 + motor_delay_us}"))
        if error and index == 1:
            entries.append(LogEntry(t_s + 0.2, "glove", "err,echo_queue_full"))
        if receiver_error and index == 1:
            entries.append(LogEntry(t_s + 0.2, "receiver", "err,haptic_send"))
    (tmp_path / "capture.log").write_text("\n".join(format_entry(e) for e in entries) + "\n", encoding="utf-8")
    return tmp_path


def test_b_t2_passes_a_good_capture(tmp_path):
    assert run_test("B-T2", b_t2_directory(tmp_path))[0] == 0


@pytest.mark.parametrize("name, kwargs, failing_check", [
    ("slow motor", {"motor_delay_us": 120_000}, "motor on within 100 ms"),
    ("packet lost", {"drop_haptic_rx": True}, "the glove got the packet"),
    ("motor with vibration off", {"motor_when_off": True}, "the motor stays off"),
    ("error line", {"error": True}, "no error lines"),
    ("error line of the receiver", {"receiver_error": True}, "no error lines"),
])
def test_b_t2_fails_a_bad_capture_on_the_right_check(tmp_path, name, kwargs, failing_check):
    code, output = run_test("B-T2", b_t2_directory(tmp_path, **kwargs))
    assert code == 1 and "B-T2: FAIL" in output, name
    assert any(failing_check in line for line in failed_lines(output)), output


def test_b_t2_fails_a_bad_cases_file_and_says_why(tmp_path):
    b_t2_directory(tmp_path)
    (tmp_path / "haptic_cases.csv").write_text("pattern_id,intensity_pct,duration_ms,vibration_enabled\n0,100,0,1\n")
    code, output = run_test("B-T2", tmp_path)
    assert code == 1 and "disconnected" in output


def test_b_t2_fails_without_the_capture(tmp_path):
    (tmp_path / "haptic_cases.csv").write_text(CASES_CSV)
    assert run_test("B-T2", tmp_path)[0] == 1


# ------------------------------------------------------------------ bench driver
class FakeBench(bench_session.Bench):
    def __init__(self):
        self.calls = []

    def note(self, text):
        self.calls.append(("note", text))

    def send(self, command):
        self.calls.append(("send", command))

    def wait(self, seconds):
        self.calls.append(("wait", seconds))


def test_b_t2_sends_the_vibration_setting_before_every_haptic_and_waits_for_it():
    bench = FakeBench()
    bench_session.run_b_t2(bench, [HapticCase(1, 100, 0, True), HapticCase(3, 60, 300, False)])
    assert bench.calls[:5] == [
        ("note", "case,0,1,100,0,1"), ("send", "vibration on"), ("wait", bench_session.VIBRATION_SETTLE_S),
        ("send", "haptic,1,100,0"), ("wait", bench_session.PATTERN_MAX_S + bench_session.CASE_TAIL_S)]
    assert bench.calls[5:10] == [
        ("note", "case,1,3,60,300,0"), ("send", "vibration off"), ("wait", bench_session.VIBRATION_SETTLE_S),
        ("send", "haptic,3,60,300"), ("wait", bench_session.PATTERN_MAX_S + bench_session.CASE_TAIL_S)]
    assert bench.calls[-1] == ("send", "vibration on")


def test_b_t2_waits_for_a_long_duration():
    bench = FakeBench()
    bench_session.run_b_t2(bench, [HapticCase(1, 100, 3000, True)])
    assert ("wait", 3.0 + bench_session.CASE_TAIL_S) in bench.calls


def test_b_t3_stops_gameinfo_after_it_has_flowed_and_starts_it_again():
    bench = FakeBench()
    bench_session.run_b_t3(bench)
    assert bench.calls == [("send", "gameinfo on"), ("wait", bench_session.CONNECTED_SETTLE_S),
                           ("send", "gameinfo off"), ("wait", bench_session.AFTER_OFF_S), ("send", "gameinfo on")]
    assert bench_session.CONNECTED_SETTLE_S > bt3_analysis.QUIET_BEFORE_OFF_S
    assert bench_session.AFTER_OFF_S >= bt3_analysis.DISCONNECT_LIMIT_S + bt3_analysis.MIN_TIME_AFTER_PATTERN_S


class FakePort:
    """A serial port that gives the prepared lines (one per readline) and then nothing; records what is written."""

    def __init__(self, lines):
        self._lines = list(lines)
        self.written = []

    def readline(self):
        if self._lines:
            return self._lines.pop(0)
        threading.Event().wait(0.005)  # a quiet port: readline() returns after its timeout
        return b""

    def write(self, data):
        self.written.append(data)


def test_the_serial_bench_logs_every_line_with_the_pc_time_and_the_commands_it_sends(tmp_path):
    times = iter(x / 10 for x in range(1, 200))
    lock = threading.Lock()

    def clock():
        with lock:
            return next(times)

    glove = FakePort([b"haptic_rx,1,100\r\n", b"motor_on,1,6", b"x\n"])
    receiver = FakePort([b"ok,haptic,5\n", b"\n"])
    log_file = tmp_path / "capture.log"
    bench = bench_session.SerialBench(glove, receiver, log_file, clock=clock, sleep=lambda seconds: None)
    bench.start()
    deadline = 0
    while (bench.line_counts["glove"] < 2 or bench.line_counts["receiver"] < 1) and deadline < 200:
        threading.Event().wait(0.01)
        deadline += 1
    bench.send("haptic,1,100,0")
    bench.stop()
    entries = parse_log(log_file.read_text(encoding="utf-8"))
    by_source = {}
    for entry in entries:
        by_source.setdefault(entry.source, []).append(entry.text)
    assert by_source["glove"] == ["haptic_rx,1,100", "motor_on,1,6x"]  # a line cut by the timeout is joined
    assert by_source["receiver"] == ["ok,haptic,5"]
    assert by_source["pc"] == ["haptic,1,100,0"]
    assert receiver.written == [b"haptic,1,100,0\n"] and glove.written == []
    assert [e.t_s for e in entries] == sorted(e.t_s for e in entries)


@pytest.mark.parametrize("motor_delay_us, passes", [(100_000, True), (101_000, False)])
def test_b_t2_limit_is_100_ms_including_100(tmp_path, motor_delay_us, passes):
    assert (run_test("B-T2", b_t2_directory(tmp_path, motor_delay_us=motor_delay_us))[0] == 0) is passes


@pytest.mark.parametrize("removed_s, passes", [(0.25, True), (0.33, False)])
def test_b_t3_gap_limit_is_300_ms(tmp_path, removed_s, passes):
    """Removing the lines of 4.005 s + removed_s leaves a gap of about removed_s + 0.01 s."""
    write_b_t3(tmp_path, disconnect_log(rx_gap=(4.005, 4.005 + removed_s)))
    assert (run_test("B-T3", tmp_path)[0] == 0) is passes


def test_the_glove_and_receiver_texts_are_split_in_the_order_of_the_file():
    text = "\n".join([
        format_entry(LogEntry(0.0, "pc", "b_t1_start")),
        format_entry(LogEntry(0.02, "receiver", "rx,2,100,0.00,0.00,1")),
        format_entry(LogEntry(0.01, "glove", "tx,1,50")),  # written later than a newer line: the file order is kept
        format_entry(LogEntry(0.03, "glove", "tx,2,70")),
        "0.04\tglove",  # cut off
        "0.045\tusb\tnoise",  # not a source of the log
        format_entry(LogEntry(0.05, "receiver", "rx,1,300,0.00,0.00,1")),
    ])
    texts = split_by_source(text)
    assert texts == {"glove": ["tx,1,50", "tx,2,70"], "receiver": ["rx,2,100,0.00,0.00,1", "rx,1,300,0.00,0.00,1"]}


def test_b_t1_asks_then_only_waits_for_the_capture():
    bench = FakeBench()
    bench.ask = lambda message: bench.calls.append(("ask", message))
    bench_session.run_b_t1(bench)
    assert [kind for kind, _ in bench.calls] == ["ask", "note", "wait", "note"]
    assert ("wait", bench_session.B_T1_CAPTURE_S) in bench.calls
    assert bench_session.B_T1_CAPTURE_S >= 58 + 5  # the test needs 58 s; the rest is for the start and the end


def test_the_b_t1_session_writes_the_two_logs_that_run_test_reads(tmp_path):
    capture = tmp_path / "capture.log"
    glove_text, receiver_text = "tx,1,1000\ntx,2,21000\necho,1,4000\n", "rx,1,500,0.00,0.00,1\nrx,2,20500,0.00,0.00,1\n"
    entries = [LogEntry(0.0, "pc", "b_t1_start")]
    entries += [LogEntry(0.1 + i / 100, "glove", line) for i, line in enumerate(glove_text.splitlines())]
    entries += [LogEntry(0.2 + i / 100, "receiver", line) for i, line in enumerate(receiver_text.splitlines())]
    capture.write_text("".join(format_entry(e) + "\n" for e in entries), encoding="utf-8")
    paths = bench_session.write_b_t1_logs(capture)
    assert paths["glove"].read_text(encoding="utf-8") == glove_text
    assert paths["receiver"].read_text(encoding="utf-8") == receiver_text
    assert {p.name for p in paths.values()} == {"glove.log", "receiver.log"}
