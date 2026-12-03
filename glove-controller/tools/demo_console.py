"""Demo console of the glove (Dec 4 demo, B.9): a numbered menu for the receiver test board and a readable log view.

The receiver board is on USB; the glove runs on its battery and talks to the board over ESP-NOW. A serial port can be
opened by one program only, so the menu owns the port and writes every line to a session log (the format of
session_log.py: PC time, source, text), and the log view follows that file in a second terminal. From glove-controller/:

    python tools/demo_console.py menu --receiver COM5      # terminal 1: the menu (/dev/ttyUSB0 on Linux)
    python tools/demo_console.py log                       # terminal 2: what the receiver prints

Both use the same file, by default ondos-glove-demo.log in the temp folder of the system (not in the repository);
--log FILE gives another. The receiver sends 50 tilt lines a second, so the view shows a few of them (--tilt-hz) with
the measured rate; commands, answers, errors and the start of the board are always shown.

Needs pyserial: pip install pyserial
"""
from __future__ import annotations

import argparse
import sys
import tempfile
import time
from collections import deque
from dataclasses import dataclass
from pathlib import Path

TOOLS_DIR = Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS_DIR.parents[1]))  # repository root, for `import shared`

from bench_session import SerialBench  # noqa: E402
from serial_port import DEFAULT_BAUD_RATE, open_port  # noqa: E402
from session_log import SOURCE_PC, SOURCE_RECEIVER, LogEntry, parse_log  # noqa: E402

from shared.protocol.packets import CODES  # noqa: E402

DEFAULT_LOG = Path(tempfile.gettempdir()) / "ondos-glove-demo.log"
DEFAULT_INTENSITY_PCT = 100
FULL_PATTERN_MS = 0  # duration_ms 0: the glove plays the whole pattern (HapticController, cap_ms_)
DEFAULT_TILT_HZ = 5.0
RATE_WINDOW_S = 1.0  # the tilt rate is counted over the last second
FOLLOW_POLL_S = 0.1
QUIT_KEY = "0"

# The shapes from the pattern table of IF-01 (Haptic), shown next to each menu entry.
PATTERN_SHAPES = {"not_moving": "two short pulses", "away_from_exit": "one medium pulse",
                  "mode_changed": "three short pulses", "calibrated": "one short pulse"}


@dataclass(frozen=True)
class MenuItem:
    key: str
    label: str
    command: str  # the receiver's serial command (glove-controller/receiver/README.md)


def menu_items(intensity_pct: int = DEFAULT_INTENSITY_PCT) -> list[MenuItem]:
    """The menu: one Haptic per pattern of IF-01, then the settings the receiver sends in GameInfo."""
    patterns = sorted(CODES["haptic_pattern"].items(), key=lambda item: item[1])
    entries = [(f"Haptic: {name:<15} ({PATTERN_SHAPES[name]})", f"haptic,{pattern_id},{intensity_pct},{FULL_PATTERN_MS}")
               for name, pattern_id in patterns]
    entries += [
        ("Vibration on", "vibration on"),
        ("Vibration off (a Haptic then gives no motor)", "vibration off"),
        ("Calibrate (hold the hand level)", "calibrate"),
        ("GameInfo off: the glove plays \"disconnected\" within 1 s", "gameinfo off"),
        ("GameInfo on", "gameinfo on"),
    ]
    return [MenuItem(str(number), label, command) for number, (label, command) in enumerate(entries, start=1)]


def find_item(items: list[MenuItem], key: str) -> MenuItem | None:
    return next((item for item in items if item.key == key.strip()), None)


def menu_text(items: list[MenuItem]) -> str:
    lines = [f" {item.key:>2}  {item.label}" for item in items]
    return "\n".join(["", *lines, f" {QUIT_KEY:>2}  Quit"])


class LogView:
    """Turns session log entries into the lines of the log view. Knows nothing of files, so it is tested alone."""

    def __init__(self, tilt_hz: float = DEFAULT_TILT_HZ) -> None:
        self._tilt_period_s = 1.0 / tilt_hz
        self._last_tilt_s: float | None = None
        self._tilt_times: deque[float] = deque()

    def line(self, entry: LogEntry) -> str | None:
        """The line for one entry, or None for a tilt line that is not shown."""
        if entry.source == SOURCE_PC:
            return _format(entry.t_s, "PC ->", entry.text)
        if entry.source != SOURCE_RECEIVER:
            return None
        fields = entry.text.split(",")
        if fields[0] == "rx":
            return self._tilt_line(entry.t_s, fields)
        if fields[0] == "ok" and len(fields) > 1:
            return _format(entry.t_s, "RECEIVER", f"ok, {fields[1]} done")
        if fields[0] == "err":
            return _format(entry.t_s, "RECEIVER", f"ERROR {','.join(fields[1:])}")
        if fields[0] == "ready" and len(fields) > 1:
            return _format(entry.t_s, "RECEIVER", f"board started, MAC {fields[1]}")
        return _format(entry.t_s, "RECEIVER", entry.text)

    def _tilt_line(self, t_s: float, fields: list[str]) -> str | None:
        """Every rx line counts for the rate; only one per tilt period is shown."""
        self._tilt_times.append(t_s)
        while self._tilt_times[0] < t_s - RATE_WINDOW_S:
            self._tilt_times.popleft()
        if self._last_tilt_s is not None and t_s - self._last_tilt_s < self._tilt_period_s:
            return None
        self._last_tilt_s = t_s
        try:  # rx,<seq>,<t_us>,<tilt_x_deg>,<tilt_y_deg>,<is_calibrated>
            seq, tilt_x, tilt_y, is_calibrated = int(fields[1]), float(fields[3]), float(fields[4]), fields[5] == "1"
        except (IndexError, ValueError):
            return _format(t_s, "GLOVE", "unreadable tilt line: " + ",".join(fields))
        state = "calibrated" if is_calibrated else "not calibrated"
        return _format(t_s, "GLOVE", f"tilt x {tilt_x:+6.2f} deg  y {tilt_y:+6.2f} deg  | packet {seq} | "
                                     f"{self._rate_text()} | {state}")

    def _rate_text(self) -> str:
        """The rate from the gaps between the tilt lines of the last second ("-" until there are two)."""
        span_s = self._tilt_times[-1] - self._tilt_times[0]
        if span_s <= 0:
            return "- Hz"
        return f"{round((len(self._tilt_times) - 1) / span_s)} Hz"


def _format(t_s: float, label: str, text: str) -> str:
    return f"{t_s:9.3f} s  {label:>8}  {text}"


class LogFollower:
    """Reads the lines added to the log file since the last call; starts again when the menu starts a new file."""

    def __init__(self, path: Path) -> None:
        self._path = path
        self._position = 0  # in bytes: a text-mode tell() cannot be compared with the size of the file
        self._pending = b""

    def new_lines(self) -> tuple[list[str], bool]:
        """The whole lines added since the last call, and whether the file was started again (a new session)."""
        if not self._path.exists():
            return [], False
        is_new_session = self._path.stat().st_size < self._position
        if is_new_session:
            self._position, self._pending = 0, b""
        with open(self._path, "rb") as file:
            file.seek(self._position)
            data = self._pending + file.read()
            self._position = file.tell()
        *lines, self._pending = data.split(b"\n")  # the last piece is not finished yet
        return [line.decode("utf-8", errors="replace") for line in lines], is_new_session


def run_menu(receiver_port: str, log_path: Path, intensity_pct: int, baud: int) -> int:
    items = menu_items(intensity_pct)
    receiver = open_port(receiver_port, baud)
    session = SerialBench(None, receiver, log_path)
    session.start()  # the port is read the whole time, also while the menu waits for a key
    print(f"Receiver on {receiver_port}. The log is in {log_path}; follow it in another terminal with:\n"
          f"    python tools/demo_console.py log" + ("" if log_path == DEFAULT_LOG else f" --log {log_path}"))
    try:
        while True:
            print(menu_text(items))
            key = input("> ").strip()
            if key == QUIT_KEY:
                break
            item = find_item(items, key)
            if item is None:
                print(f"no entry {key!r}")
                continue
            session.send(item.command)
            print(f"sent: {item.command}")
    except (KeyboardInterrupt, EOFError):
        pass
    finally:
        session.stop()
        receiver.close()
    return 0


def run_log(log_path: Path, tilt_hz: float) -> int:
    follower, view = LogFollower(log_path), LogView(tilt_hz)
    print(f"Following {log_path} (Ctrl+C to stop). Start the menu in another terminal.")
    try:
        while True:
            lines, is_new_session = follower.new_lines()
            if is_new_session:
                view = LogView(tilt_hz)
                print("-- the menu started a new session")
            for entry in parse_log("\n".join(lines)):
                text = view.line(entry)
                if text is not None:
                    print(text, flush=True)
            time.sleep(FOLLOW_POLL_S)
    except KeyboardInterrupt:
        return 0


def parse_args(argv: list[str] | None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="Glove demo: a menu for the receiver board and a log view.")
    commands = parser.add_subparsers(dest="part", required=True)
    menu = commands.add_parser("menu", help="send the receiver's commands from a numbered menu")
    menu.add_argument("--receiver", required=True, help="serial port of the receiver board, e.g. COM5 or /dev/ttyUSB0")
    menu.add_argument("--intensity", type=int, default=DEFAULT_INTENSITY_PCT, choices=range(0, 101),
                      metavar="0-100", help="intensity_pct of the Haptic commands")
    menu.add_argument("--baud", type=int, default=DEFAULT_BAUD_RATE)
    log = commands.add_parser("log", help="show the receiver's lines while the menu runs")
    log.add_argument("--tilt-hz", type=float, default=DEFAULT_TILT_HZ, help="tilt lines shown per second")
    for part in (menu, log):
        part.add_argument("--log", type=Path, default=DEFAULT_LOG, help="the session log file")
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    if args.part == "menu":
        return run_menu(args.receiver, args.log, args.intensity, args.baud)
    return run_log(args.log, args.tilt_hz)


if __name__ == "__main__":
    sys.exit(main())
