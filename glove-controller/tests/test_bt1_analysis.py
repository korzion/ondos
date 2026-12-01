"""Tests of the B-T1 analysis (glove-controller/tools/bt1_analysis.py), of its PASS/FAIL in run_test.py and of the
serial capture. Run from the repository root:  python -m pytest glove-controller/tests -q"""
import os
import subprocess
import sys
import threading
from pathlib import Path

import pytest

MODULE_DIR = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(MODULE_DIR / "tools"))

from bt1_analysis import (  # noqa: E402
    CLOCK_MODULO_US,
    analyse,
    delays_ms,
    parse_glove_log,
    parse_receiver_log,
    percentile,
)

PERIOD_US = 20_000  # 50 Hz
CAPTURE_PACKETS = 3000  # 60 s


def make_logs(packet_count=CAPTURE_PACKETS, lost=(), rtt_half_us=5000, rx_start_us=1000, glove_start_us=500,
              extra_glove="", extra_receiver=""):
    """The two logs of a perfect link, with these seqs lost; every 10th seq that arrives is echoed."""
    glove, receiver = [], []
    for seq in range(packet_count):
        tx_us = (glove_start_us + seq * PERIOD_US) % CLOCK_MODULO_US
        glove.append(f"tx,{seq},{tx_us}")
        if seq in lost:
            continue
        receiver.append(f"rx,{seq},{(rx_start_us + seq * PERIOD_US) % CLOCK_MODULO_US},0.00,0.00,1")
        if seq % 10 == 0:
            glove.append(f"echo,{seq},{(tx_us + 2 * rtt_half_us) % CLOCK_MODULO_US}")
    return "\n".join(glove) + "\n" + extra_glove, "\n".join(receiver) + "\n" + extra_receiver


def result_of(**kwargs):
    glove_text, receiver_text = make_logs(**kwargs)
    return analyse(parse_glove_log(glove_text), parse_receiver_log(receiver_text))


# ------------------------------------------------------------------ numbers
def test_a_perfect_link():
    result = result_of(rtt_half_us=5000)
    assert result.sent_count == result.received_count == CAPTURE_PACKETS
    assert result.loss_percent == 0.0
    assert result.rate_hz == pytest.approx(50.0, abs=0.01)
    assert result.duration_s == pytest.approx((CAPTURE_PACKETS - 1) * 0.02)
    assert len(result.delay_ms) == CAPTURE_PACKETS // 10
    assert result.delay_p95_ms == pytest.approx(5.0)
    assert result.errors == () and result.duplicate_count == 0


def test_loss_counts_every_sent_seq_that_did_not_arrive():
    result = result_of(lost={5, 6, 1500, 2999})
    assert result.received_count == CAPTURE_PACKETS - 4
    assert result.loss_percent == pytest.approx(100.0 * 4 / CAPTURE_PACKETS)


def test_a_refused_send_is_a_lost_packet():
    glove_text, receiver_text = make_logs(packet_count=100)
    glove_text += "txfail,100,2500000\ntxfail,101,2520000\n"
    result = analyse(parse_glove_log(glove_text), parse_receiver_log(receiver_text))
    assert result.sent_count == 102 and result.received_count == 100
    assert result.loss_percent == pytest.approx(100.0 * 2 / 102)


def test_the_rate_follows_the_arrivals_not_the_sending():
    """Half of the packets arrive: the rate at the receiver is 25 Hz, although the glove sent 50 per second."""
    result = result_of(lost={seq for seq in range(CAPTURE_PACKETS) if seq % 2 == 1 and seq != CAPTURE_PACKETS - 1})
    assert result.rate_hz == pytest.approx(25.0, abs=0.05)


def test_the_clocks_may_wrap_during_the_capture():
    """Both micros() clocks wrap 30 s into the capture: the differences are modulo 2^32."""
    start_us = CLOCK_MODULO_US - 30_000_000
    result = result_of(glove_start_us=start_us, rx_start_us=start_us + 3000, rtt_half_us=7000)
    assert result.duration_s == pytest.approx((CAPTURE_PACKETS - 1) * 0.02)
    assert result.delay_p95_ms == pytest.approx(7.0)


def test_the_two_clocks_do_not_need_to_agree():
    assert result_of(glove_start_us=0, rx_start_us=3_000_000_000).rate_hz == pytest.approx(50.0, abs=0.01)


def test_a_packet_that_arrives_twice_counts_once():
    glove_text, receiver_text = make_logs(packet_count=100)
    receiver_text += "rx,7,999999,0.00,0.00,1\n"
    result = analyse(parse_glove_log(glove_text), parse_receiver_log(receiver_text))
    assert result.duplicate_count == 1 and result.received_count == 100


def test_a_second_arrival_of_a_seq_does_not_change_the_duration_or_the_rate():
    glove_text, receiver_text = make_logs(packet_count=100)
    first = analyse(parse_glove_log(glove_text), parse_receiver_log(receiver_text))
    later = analyse(parse_glove_log(glove_text), parse_receiver_log(receiver_text + "rx,7,99999999,0.00,0.00,1\n"))
    assert later.duration_s == first.duration_s and later.rate_hz == first.rate_hz


def test_the_receiver_log_may_hold_seqs_the_glove_never_sent():
    glove_text, receiver_text = make_logs(packet_count=100, extra_receiver="rx,5000,12345,0.00,0.00,1\n")
    result = analyse(parse_glove_log(glove_text), parse_receiver_log(receiver_text))
    assert result.received_count == 100 and result.loss_percent == 0.0


# ------------------------------------------------------------------ delay
def test_delay_is_half_of_the_round_trip_on_the_glove_clock():
    glove = parse_glove_log("tx,10,1000000\necho,10,1012000\n")
    assert delays_ms(glove) == ([6.0], 0)


def test_delay_across_the_wrap_of_the_glove_clock():
    glove = parse_glove_log(f"tx,10,{CLOCK_MODULO_US - 2000}\necho,10,6000\n")
    assert delays_ms(glove) == ([4.0], 0)


def test_an_echo_is_matched_to_the_tx_of_its_own_seq():
    glove = parse_glove_log("tx,10,1000\ntx,11,21000\necho,10,11000\n")
    assert delays_ms(glove) == ([5.0], 0)


def test_an_echo_is_matched_to_the_latest_tx_of_its_seq():
    """The seq starts again after 65 536 packets (or a reset): the echo belongs to the tx just before it."""
    glove = parse_glove_log("tx,10,1000\ntx,10,500000\necho,10,505000\n")
    assert delays_ms(glove) == ([2.5], 0)


def test_an_echo_without_a_tx_line_is_counted_and_not_measured():
    assert delays_ms(parse_glove_log("echo,10,5000\n")) == ([], 1)


def test_percentile_is_the_nearest_rank():
    values = [float(n) for n in range(1, 101)]
    assert percentile(values, 95.0) == 95.0
    assert percentile([3.0, 1.0, 2.0], 95.0) == 3.0
    assert percentile([7.0], 95.0) == 7.0
    assert percentile([float(n) for n in range(1, 21)], 95.0) == 19.0


def glove_log_with_delays_ms(delays_ms_list):
    lines = []
    for index, delay_ms in enumerate(delays_ms_list):
        seq, tx_us = index * 10, index * 1000
        lines += [f"tx,{seq},{tx_us}", f"echo,{seq},{tx_us + int(2000 * delay_ms)}"]
    return parse_glove_log("\n".join(lines))


def test_five_slow_echoes_of_100_do_not_move_the_95th_percentile():
    delays, _ = delays_ms(glove_log_with_delays_ms([5.0] * 95 + [40.0] * 5))
    assert percentile(delays, 95.0) == 5.0


def test_six_slow_echoes_of_100_move_the_95th_percentile():
    delays, _ = delays_ms(glove_log_with_delays_ms([5.0] * 94 + [40.0] * 6))
    assert percentile(delays, 95.0) == 40.0


# ------------------------------------------------------------------ parsing
def test_garbled_and_foreign_lines_are_ignored():
    text = "ready,20:50:0d:2a:11:1c\n\nx,5,5\ntx,abc,5\ntx,5\ntx,70000,5\n7,12\n" + "ok,gameinfo_on,55\n" + "tx,3,100\n"
    assert parse_glove_log(text).sent_seqs == [3]
    assert parse_receiver_log("rx,1\nrx,x,1,0,0,1\nrx,2,50,0.0,0.0,1\n").arrival_t_us == [50]


def test_error_lines_are_collected_with_their_board():
    glove_errors = parse_glove_log("err,echo_queue_full\nerr,esp_now_init\n").errors
    assert glove_errors == ["glove: echo_queue_full", "glove: esp_now_init"]
    assert parse_receiver_log("err,echo_send\n").errors == ["receiver: echo_send"]


def test_empty_logs_do_not_crash_and_fail():
    result = analyse(parse_glove_log(""), parse_receiver_log(""))
    assert result.loss_percent == 100.0 and result.rate_hz is None and result.delay_p95_ms is None


# ------------------------------------------------------------------ run_test.py B-T1
def run_b_t1(tmp_path, glove_text, receiver_text):
    (tmp_path / "glove.log").write_text(glove_text, encoding="utf-8")
    (tmp_path / "receiver.log").write_text(receiver_text, encoding="utf-8")
    completed = subprocess.run([sys.executable, str(MODULE_DIR / "run_test.py"), "B-T1", "--input", str(tmp_path)],
                               capture_output=True, text=True, timeout=60)
    return completed.returncode, completed.stdout


def test_run_test_passes_the_example_capture_of_the_fixtures():
    completed = subprocess.run([sys.executable, str(MODULE_DIR / "run_test.py"), "B-T1"],
                               capture_output=True, text=True, timeout=60)
    assert completed.returncode == 0, completed.stdout
    assert "B-T1: PASS" in completed.stdout


def test_run_test_passes_a_good_capture(tmp_path):
    code, output = run_b_t1(tmp_path, *make_logs(lost={10, 20}))
    assert code == 0 and "B-T1: PASS" in output


@pytest.mark.parametrize("name, kwargs, failing_check", [
    ("3 % loss", {"lost": set(range(0, 90 * 10, 10))}, "loss at most 2 %"),
    ("slow link", {"rtt_half_us": 35_000}, "95th percentile of RTT/2"),
    ("too short", {"packet_count": 2000}, "the capture lasts at least 58 s"),
    ("error line of the glove", {"extra_glove": "err,echo_queue_full\n"}, "no error lines in the logs"),
    ("error line of the receiver", {"extra_receiver": "err,echo_send\n"}, "no error lines in the logs"),
])
def test_run_test_fails_a_bad_capture_on_the_right_check(tmp_path, name, kwargs, failing_check):
    code, output = run_b_t1(tmp_path, *make_logs(**kwargs))
    failed = [line for line in output.splitlines() if line.startswith("  FAIL")]
    assert code == 1 and "B-T1: FAIL" in output, name
    assert any(failing_check in line for line in failed), output


def test_run_test_fails_when_two_runs_are_mixed_in_the_receiver_log(tmp_path):
    """Old arrivals from before a reset repeat seqs: the loss would look smaller, so the test must fail."""
    glove_text, receiver_text = make_logs(lost=set(range(0, CAPTURE_PACKETS, 10)))
    old_run = "\n".join(f"rx,{seq},{seq * PERIOD_US},0.00,0.00,1" for seq in range(0, 300, 5)) + "\n"
    code, output = run_b_t1(tmp_path, glove_text, old_run + receiver_text)
    assert code == 1
    assert any(line.startswith("  FAIL") and "no seq arrives twice" in line for line in output.splitlines()), output


def test_run_test_names_the_repeated_lines_in_the_detail(tmp_path):
    glove_text, receiver_text = make_logs()
    repeated = "\n".join(f"rx,{seq},{seq * PERIOD_US},0.00,0.00,1" for seq in (1, 2, 3)) + "\n"
    code, output = run_b_t1(tmp_path, glove_text, receiver_text + repeated)
    assert code == 1 and "3 repeated rx lines" in output, output


def test_run_test_fails_a_rate_that_is_too_low(tmp_path):
    """Every 20th packet is missing from the receiver and also the 3000 sent: 5 % loss and about 47.5 Hz."""
    code, output = run_b_t1(tmp_path, *make_logs(lost=set(range(5, CAPTURE_PACKETS, 20))))
    assert code == 1
    assert any(line.startswith("  FAIL") and "rate 50" in line for line in output.splitlines()), output


def test_run_test_fails_without_the_log_files(tmp_path):
    completed = subprocess.run([sys.executable, str(MODULE_DIR / "run_test.py"), "B-T1", "--input", str(tmp_path)],
                               capture_output=True, text=True, timeout=60)
    assert completed.returncode == 1 and "B-T1: FAIL" in completed.stdout


# ------------------------------------------------------------------ capture_serial.py
def test_capture_writes_the_lines_of_a_port_until_the_time_is_over(tmp_path):
    pytest.importorskip("serial")
    pytest.importorskip("pty")
    import pty
    import time

    import capture_serial

    master_fd, slave_fd = pty.openpty()
    port = os.ttyname(slave_fd)

    def device():
        time.sleep(0.3)
        os.write(master_fd, b"tx,1,100\r\necho,1,2100\r\npartial")

    thread = threading.Thread(target=device)
    thread.start()
    out_file = tmp_path / "glove.log"
    line_count = capture_serial.capture(port, out_file, seconds=1.0, baud=115200)
    thread.join()
    os.close(master_fd)
    os.close(slave_fd)
    assert line_count == 2
    assert out_file.read_text() == "tx,1,100\necho,1,2100\n"


def test_capture_opens_the_port_with_dtr_and_rts_off(tmp_path, monkeypatch):
    """serial.Serial(port, baud) opens with DTR and RTS on, which resets the native USB boards."""
    serial = pytest.importorskip("serial")
    import capture_serial

    states_at_open = []

    class FakePort:
        def __init__(self):
            self.dtr = True
            self.rts = True
            self.port = self.baudrate = self.timeout = None

        def open(self):
            states_at_open.append((self.dtr, self.rts, self.port, self.baudrate))

        def readline(self):
            return b""

        def __enter__(self):
            return self

        def __exit__(self, *args):
            return False

    monkeypatch.setattr(serial, "Serial", FakePort)
    capture_serial.capture("/dev/test", tmp_path / "x.log", seconds=0.1, baud=115200)
    assert states_at_open == [(False, False, "/dev/test", 115200)]


def test_capture_joins_a_line_that_the_timeout_cut_in_two(tmp_path, monkeypatch):
    """readline() returns 'tx,1,' when its 0.2 s timeout hits in the middle of a line; the rest comes next."""
    serial = pytest.importorskip("serial")
    import capture_serial

    pieces = [b"tx,1,", b"100\r\n", b"echo,1,", b"2100\n", b"unfinished"]

    class FakePort:
        def __init__(self):
            self.dtr = self.rts = True
            self.port = self.baudrate = self.timeout = None

        def open(self):
            pass

        def readline(self):
            return pieces.pop(0) if pieces else b""

        def __enter__(self):
            return self

        def __exit__(self, *args):
            return False

    monkeypatch.setattr(serial, "Serial", FakePort)
    out_file = tmp_path / "x.log"
    assert capture_serial.capture("/dev/test", out_file, seconds=0.1, baud=115200) == 2
    assert out_file.read_text(encoding="utf-8") == "tx,1,100\necho,1,2100\n"
