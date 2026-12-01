"""LineJoiner: the pieces of readline() (timeouts in the middle of a line) are joined to whole lines."""
import sys
from pathlib import Path

MODULE_DIR = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(MODULE_DIR / "tools"))

from line_joiner import LineJoiner  # noqa: E402


def test_a_whole_line_is_returned_at_once():
    assert LineJoiner().add(b"rx,1,100\n") == b"rx,1,100\n"


def test_nothing_is_returned_for_an_empty_read():
    assert LineJoiner().add(b"") is None


def test_the_pieces_of_a_cut_line_are_joined():
    joiner = LineJoiner()
    assert joiner.add(b"haptic_rx,") is None
    assert joiner.add(b"1,100") is None
    assert joiner.add(b"0\r\n") == b"haptic_rx,1,1000\r\n"


def test_the_next_line_starts_clean_after_a_joined_one():
    joiner = LineJoiner()
    joiner.add(b"a,")
    assert joiner.add(b"1\n") == b"a,1\n"
    assert joiner.add(b"b,2\n") == b"b,2\n"


def test_an_empty_read_in_the_middle_of_a_line_keeps_the_piece():
    joiner = LineJoiner()
    joiner.add(b"ok,")
    assert joiner.add(b"") is None
    assert joiner.add(b"x\n") == b"ok,x\n"
