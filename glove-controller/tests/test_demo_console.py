"""Demo console of the glove (tools/demo_console.py): the menu, the log view and the file it follows.

TEST PLAN (no board and no serial port needed)
1. Menu       one Haptic per IF-01 pattern with its number from shared/protocol, the full pattern (duration 0) at the
              given intensity, then vibration, calibrate and GameInfo; the keys are unique; an unknown key finds nothing.
2. Log view   PC commands and the receiver's ok/err/ready lines are always shown; of the 50 Hz tilt lines only a few
              are shown, with the rate counted from all of them; a broken tilt line is shown as such.
3. Follower   gives only whole new lines; a file started again by a new menu session is read from its start.
4. Session    SerialBench runs with the receiver alone (no glove port) and logs what the receiver prints.
"""
import sys
import time
from pathlib import Path

MODULE_DIR = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(MODULE_DIR / "tools"))

import demo_console  # noqa: E402
from bench_session import SerialBench  # noqa: E402
from session_log import LogEntry, parse_log  # noqa: E402

PATTERN_IDS = {"not_moving": 1, "away_from_exit": 2, "mode_changed": 3, "calibrated": 4}  # IF-01, Haptic table


def receiver(t_s: float, text: str) -> LogEntry:
    return LogEntry(t_s, "receiver", text)


# 1. Menu ---------------------------------------------------------------------------------------------------------

def test_the_menu_has_one_full_haptic_per_pattern_then_the_settings() -> None:
    items = demo_console.menu_items(intensity_pct=80)
    commands = [item.command for item in items]
    assert commands[:4] == [f"haptic,{pattern_id},80,0" for pattern_id in PATTERN_IDS.values()]
    assert commands[4:] == ["vibration on", "vibration off", "calibrate", "gameinfo off", "gameinfo on"]
    for item, name in zip(items, PATTERN_IDS):
        assert name in item.label


def test_the_keys_are_unique_and_quit_is_not_one_of_them() -> None:
    keys = [item.key for item in demo_console.menu_items()]
    assert len(keys) == len(set(keys))
    assert demo_console.QUIT_KEY not in keys


def test_a_key_finds_its_item_and_an_unknown_key_finds_nothing() -> None:
    items = demo_console.menu_items()
    assert demo_console.find_item(items, " 8 ").command == "gameinfo off"
    assert demo_console.find_item(items, "42") is None
    assert demo_console.find_item(items, "") is None


# 2. Log view -----------------------------------------------------------------------------------------------------

def test_commands_and_answers_are_always_shown() -> None:
    view = demo_console.LogView()
    lines = [view.line(entry) for entry in (LogEntry(1.0, "pc", "haptic,1,100,0"), receiver(1.01, "ok,haptic,123"),
                                            receiver(1.02, "err,vibrate"), receiver(0.0, "ready,20:50:0D:2A:11:1C"))]
    assert lines[0].endswith("PC ->  haptic,1,100,0")
    assert lines[1].endswith("RECEIVER  ok, haptic done")
    assert lines[2].endswith("RECEIVER  ERROR vibrate")
    assert lines[3].endswith("RECEIVER  board started, MAC 20:50:0D:2A:11:1C")


def test_only_a_few_tilt_lines_are_shown_with_the_rate_of_all() -> None:
    view = demo_console.LogView(tilt_hz=5)
    shown = [view.line(receiver(10 + n * 0.02, f"rx,{n},{n * 20000},5.54,-1.34,1")) for n in range(100)]
    shown = [line for line in shown if line is not None]
    assert len(shown) == 10  # 2 s of 50 Hz at 5 lines a second
    assert "tilt x  +5.54 deg  y  -1.34 deg" in shown[-1]
    assert "| 50 Hz |" in shown[-1] and "calibrated" in shown[-1]


def test_a_broken_tilt_line_is_shown_as_unreadable() -> None:
    line = demo_console.LogView().line(receiver(1.0, "rx,7,abc"))
    assert "unreadable tilt line: rx,7,abc" in line


# 3. Follower -----------------------------------------------------------------------------------------------------

def test_the_follower_gives_whole_new_lines_and_restarts_with_a_new_file(tmp_path: Path) -> None:
    log = tmp_path / "demo.log"
    follower = demo_console.LogFollower(log)
    assert follower.new_lines() == ([], False)  # the menu has not started yet
    log.write_bytes(b"0.1000\tpc\tcalibrate\n0.2000\treceiver\tok,cal")
    assert follower.new_lines() == (["0.1000\tpc\tcalibrate"], False)
    with open(log, "ab") as file:
        file.write(b"ibrate,5\n")
    assert follower.new_lines() == (["0.2000\treceiver\tok,calibrate,5"], False)
    log.write_bytes(b"0.0500\tpc\tgameinfo off\n")  # a new menu session writes the file again
    lines, is_new_session = follower.new_lines()
    assert is_new_session and lines == ["0.0500\tpc\tgameinfo off"]


# 4. Session ------------------------------------------------------------------------------------------------------

class ScriptedPort:
    """A receiver port that prints the given lines once, then stays quiet; keeps what it is sent."""

    def __init__(self, lines: list[bytes]) -> None:
        self._lines = list(lines)
        self.written: list[bytes] = []

    def readline(self) -> bytes:
        if self._lines:
            return self._lines.pop(0)
        time.sleep(0.01)
        return b""

    def write(self, data: bytes) -> None:
        self.written.append(data)


def test_the_session_runs_with_the_receiver_alone(tmp_path: Path) -> None:
    port = ScriptedPort([b"ready,20:50:0D:2A:11:1C\n", b"rx,1,100,0.50,-0.25,0\n"])
    log = tmp_path / "demo.log"
    session = SerialBench(None, port, log)
    session.start()
    session.send("calibrate")
    deadline = time.monotonic() + 2
    while session.line_counts["receiver"] < 2 and time.monotonic() < deadline:
        time.sleep(0.01)
    session.stop()
    entries = parse_log(log.read_text(encoding="utf-8"))
    assert port.written == [b"calibrate\n"]
    assert [(entry.source, entry.text) for entry in entries if entry.source == "pc"] == [("pc", "calibrate")]
    assert [entry.text for entry in entries if entry.source == "receiver"] == ["ready,20:50:0D:2A:11:1C",
                                                                              "rx,1,100,0.50,-0.25,0"]
    assert session.line_counts["glove"] == 0
