"""B-T1 capture with bench_session.py: both ports read from one script, then glove.log and receiver.log (#41, #218)."""
import sys
from pathlib import Path

MODULE_DIR = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(MODULE_DIR / "tools"))

import bench_session  # noqa: E402
from session_log import LogEntry, format_entry, split_by_source  # noqa: E402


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


class SilentPort:
    """A serial port that never has a line."""

    def readline(self):
        return b""

    def write(self, data):
        pass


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


def test_the_serial_bench_makes_the_folder_of_its_log(tmp_path):
    """--out may name a folder that does not exist yet (review of #218)."""
    out_file = tmp_path / "new" / "B-T1" / "capture.log"
    bench = bench_session.SerialBench(SilentPort(), SilentPort(), out_file)
    bench.stop()
    assert out_file.exists()
