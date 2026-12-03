"""Runs a bench test with the glove and the receiver board on USB and writes capture.log (see session_log.py).

    python bench_session.py B-T1 --glove GLOVE_PORT --receiver RECEIVER_PORT [--out FILE]
    python bench_session.py B-T2 --glove GLOVE_PORT --receiver RECEIVER_PORT [--out FILE] [--cases FILE]
    python bench_session.py B-T3 --glove GLOVE_PORT --receiver RECEIVER_PORT [--out FILE]
    python bench_session.py B-T4 --glove GLOVE_PORT --receiver RECEIVER_PORT [--out FILE]

Then: python run_test.py B-T1 (or B-T2, B-T3, B-T4) from glove-controller/. Needs pyserial: pip install pyserial

B-T1 reads both ports for 65 s and then writes the glove lines to glove.log and the receiver lines to receiver.log, next
to capture.log. Both ports are read the whole time: the B-T1 build of the glove prints a line for every packet and,
when nobody reads its port, it waits on Serial and sends only every few seconds (bench 2026-12-01).

B-T2 sends the receiver `vibration on|off` and `haptic,<id>,<pct>,<ms>` for every row of
fixtures/B-T2/haptic_cases.csv. B-T3 sends `gameinfo on`, waits, `gameinfo off`, waits. B-T4 asks you to hold the glove
in positions and press Enter (calibrate, tilt right, left, forward, back, move to position B, calibrate again).
Both ports are opened with DTR and RTS off (serial_port.py).
Keep this script running (the receiver log open) the whole time: a native-USB receiver (ESP32-S3) stops when nobody
reads its port.
"""
from __future__ import annotations

import argparse
import sys
import threading
import time
from pathlib import Path
from typing import Callable

from bt2_analysis import CASE_MARKER, HapticCase, parse_cases
from serial_port import DEFAULT_BAUD_RATE, open_port
from line_joiner import LineJoiner
from session_log import SOURCE_GLOVE, SOURCE_PC, SOURCE_RECEIVER, LogEntry, format_entry, split_by_source

MODULE_DIR = Path(__file__).resolve().parents[1]

# ASSUMPTION (#42): GameInfo goes out at 5 Hz, so a changed `vibration` setting reaches the glove within 200 ms; 3
# periods are waited before the Haptic is sent. STARTING VALUE.
VIBRATION_SETTLE_S = 0.6
# The longest natural pattern is the "disconnected" one (1 s) and a pattern is cut at duration_ms; the tail is for the
# last lines of the glove to arrive. STARTING VALUES.
PATTERN_MAX_S = 1.0
CASE_TAIL_S = 0.5
# B-T3: GameInfo flows for this long before it is stopped (the glove is connected and quiet), and the capture goes on
# this long after `gameinfo off` (1 s limit + time to see GloveData go on).
CONNECTED_SETTLE_S = 3.0
AFTER_OFF_S = 3.0
# B-T1: 60 s of the test (B-T1 needs at least 58 s) plus a margin for the start and the end.
B_T1_CAPTURE_S = 65.0
B_T1_LOG_NAMES = {SOURCE_GLOVE: "glove.log", SOURCE_RECEIVER: "receiver.log"}


class Bench:
    """What the test drivers need: write a command to the receiver, note something, wait, ask the operator."""

    def ask(self, message: str) -> None:
        raise NotImplementedError

    def note(self, text: str) -> None:
        raise NotImplementedError

    def send(self, command: str) -> None:
        raise NotImplementedError

    def wait(self, seconds: float) -> None:
        raise NotImplementedError


def run_b_t1(bench: Bench) -> None:
    """Both ports are read for B_T1_CAPTURE_S; the glove sends GloveData by itself, nothing is sent to the receiver."""
    bench.ask("Put the glove and the receiver 1 m apart (glove flashed with esp32-c3-bt1). Do not press RST while the "
              f"capture runs. Press Enter to start the {B_T1_CAPTURE_S:.0f} s capture.")
    bench.note("b_t1_start")
    bench.wait(B_T1_CAPTURE_S)
    bench.note("b_t1_end")


def write_b_t1_logs(capture_file: Path) -> dict[str, Path]:
    """Writes glove.log and receiver.log (what run_test.py B-T1 reads) next to capture_file; returns their paths."""
    texts = split_by_source(capture_file.read_text(encoding="utf-8"))
    paths = {}
    for source, name in B_T1_LOG_NAMES.items():
        path = capture_file.parent / name
        path.write_text("".join(text + "\n" for text in texts[source]), encoding="utf-8")
        paths[source] = path
    return paths


def run_b_t2(bench: Bench, cases: list[HapticCase]) -> None:
    for index, case in enumerate(cases):
        bench.note(f"{CASE_MARKER},{index},{case.pattern_id},{case.intensity_pct},{case.duration_ms},"
                   f"{int(case.is_vibration_enabled)}")
        bench.send("vibration on" if case.is_vibration_enabled else "vibration off")
        bench.wait(VIBRATION_SETTLE_S)
        bench.send(f"haptic,{case.pattern_id},{case.intensity_pct},{case.duration_ms}")
        bench.wait(max(case.duration_ms / 1000.0, PATTERN_MAX_S) + CASE_TAIL_S)
    bench.send("vibration on")  # leave the receiver as it starts


def run_b_t3(bench: Bench) -> None:
    bench.send("gameinfo on")
    bench.wait(CONNECTED_SETTLE_S)
    bench.send("gameinfo off")
    bench.wait(AFTER_OFF_S)
    bench.send("gameinfo on")  # the glove is connected again


# B-T4: the receiver raises calibrate_request for 1 s (5 GameInfo), then the glove calibrates; the position is measured
# after this settle time. STARTING VALUES.
CALIBRATE_SETTLE_S = 2.5
HOLD_MEASURE_S = 3.0  # a held position
TILT_SETTLE_S = 0.5  # after Enter: the hand is steady
TILT_MEASURE_S = 2.0

B_T4_TILT_PROMPTS = (
    ("right", "Tilt the hand RIGHT (right side down) and hold it"),
    ("left", "Tilt the hand LEFT (left side down) and hold it"),
    ("forward", "Tilt the hand FORWARD (fingers down) and hold it"),
    ("back", "Tilt the hand BACK (fingers up) and hold it"),
)


def run_b_t4(bench: Bench) -> None:
    """Calibrate in position A; tilt right, left, forward, back; go to position B (not calibrated yet) and calibrate.

    Vibration is switched on first: the glove plays the Calibrated pattern (`motor_on,4`) after each calibration."""
    bench.send("vibration on")
    bench.wait(VIBRATION_SETTLE_S)
    bench.ask("Rest the glove still in position A (on a fixed surface, not in the hand). Press Enter to calibrate")
    bench.send("calibrate")
    bench.wait(CALIBRATE_SETTLE_S)
    _measure(bench, "hold_a", HOLD_MEASURE_S)
    for phase, prompt in B_T4_TILT_PROMPTS:
        bench.ask(f"{prompt}, then press Enter")
        bench.wait(TILT_SETTLE_S)
        _measure(bench, phase, TILT_MEASURE_S)
    bench.ask("Put the glove in a different position B (at least 5 degrees away from A) and keep it still. Press Enter")
    bench.wait(TILT_SETTLE_S)
    _measure(bench, "position_b", TILT_MEASURE_S)
    bench.send("calibrate")
    bench.wait(CALIBRATE_SETTLE_S)
    _measure(bench, "hold_b", HOLD_MEASURE_S)


def _measure(bench: Bench, phase: str, seconds: float) -> None:
    bench.note(f"phase,{phase}")
    bench.wait(seconds)
    bench.note("phase_end")


class SerialBench(Bench):
    """The two ports of the glove and the receiver; every line they print goes to the log file with the PC time.
    glove may be None: the demo console (demo_console.py) has only the receiver on USB."""

    def __init__(self, glove, receiver, out_file: Path, clock: Callable[[], float] = time.monotonic,
                 sleep: Callable[[float], None] = time.sleep) -> None:
        ports = {SOURCE_GLOVE: glove, SOURCE_RECEIVER: receiver}
        self._ports = {source: port for source, port in ports.items() if port is not None}
        self._clock = clock
        self._sleep = sleep
        self._start_s = clock()
        self._lock = threading.Lock()
        self._is_running = threading.Event()
        self._threads: list[threading.Thread] = []
        out_file.parent.mkdir(parents=True, exist_ok=True)  # --out may name a folder that does not exist yet
        self._out = open(out_file, "w", encoding="utf-8")
        self.line_counts = {SOURCE_GLOVE: 0, SOURCE_RECEIVER: 0}

    def start(self) -> None:
        self._is_running.set()
        for source, port in self._ports.items():
            thread = threading.Thread(target=self._read_loop, args=(source, port), daemon=True)
            thread.start()
            self._threads.append(thread)

    def stop(self) -> None:
        self._is_running.clear()
        for thread in self._threads:
            thread.join(timeout=2)
        self._out.close()

    def note(self, text: str) -> None:
        self._write(SOURCE_PC, text)

    def send(self, command: str) -> None:
        self.note(command)  # before the write: the time of the command is not later than the moment it takes effect
        self._ports[SOURCE_RECEIVER].write((command + "\n").encode("utf-8"))

    def wait(self, seconds: float) -> None:
        self._sleep(seconds)

    def ask(self, message: str) -> None:
        input(f"\n>>> {message}\n")

    def _read_loop(self, source: str, port) -> None:
        joiner = LineJoiner()  # the 0.2 s timeout can hit in the middle of a line: the rest comes with the next read
        while self._is_running.is_set():
            raw = joiner.add(port.readline())
            if raw is None:
                continue  # nothing yet, or a line that is not finished
            received_s = self._clock()  # taken as soon as the line is there
            text = raw.decode("utf-8", errors="replace").strip()
            if text:
                self._write(source, text, received_s)
                self.line_counts[source] += 1

    def _write(self, source: str, text: str, t_s: float | None = None) -> None:
        t_s = self._clock() if t_s is None else t_s
        with self._lock:
            self._out.write(format_entry(LogEntry(t_s - self._start_s, source, text)) + "\n")
            self._out.flush()


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Run a bench test with the glove and the receiver and log it.")
    parser.add_argument("test_id", choices=("B-T1", "B-T2", "B-T3", "B-T4"))
    parser.add_argument("--glove", required=True, help="serial port of the glove, e.g. /dev/cu.usbmodem1101 or COM5")
    parser.add_argument("--receiver", required=True, help="serial port of the receiver board")
    parser.add_argument("--out", type=Path, help="default: fixtures/<TEST-ID>/capture.log")
    parser.add_argument("--cases", type=Path, help="B-T2 only; default: fixtures/B-T2/haptic_cases.csv")
    parser.add_argument("--baud", type=int, default=DEFAULT_BAUD_RATE)
    args = parser.parse_args(argv)

    out_file = args.out or MODULE_DIR / "fixtures" / args.test_id / "capture.log"
    cases = None
    if args.test_id == "B-T2":
        cases = parse_cases((args.cases or MODULE_DIR / "fixtures" / "B-T2" / "haptic_cases.csv").read_text("utf-8"))
    glove, receiver = open_port(args.glove, args.baud), open_port(args.receiver, args.baud)
    bench = SerialBench(glove, receiver, out_file)
    bench.start()
    try:
        if args.test_id == "B-T1":
            run_b_t1(bench)
        elif cases is not None:
            run_b_t2(bench, cases)
        elif args.test_id == "B-T3":
            run_b_t3(bench)
        else:
            run_b_t4(bench)
        bench.wait(0.5)
    except KeyboardInterrupt:
        pass
    finally:
        bench.stop()
        glove.close()
        receiver.close()
    print(f"{bench.line_counts[SOURCE_GLOVE]} glove lines and {bench.line_counts[SOURCE_RECEIVER]} receiver lines "
          f"written to {out_file}")
    if args.test_id == "B-T1":
        for path in write_b_t1_logs(out_file).values():
            print(f"written: {path}")
    return 0 if bench.line_counts[SOURCE_GLOVE] and bench.line_counts[SOURCE_RECEIVER] else 1


if __name__ == "__main__":
    sys.exit(main())
