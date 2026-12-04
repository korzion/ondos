"""Tests of vision/tools/demo_commands.py: which files it sends, and when."""
from __future__ import annotations

import pytest

from shared.tools.replay.replay import load_fixture
from vision.tools.demo_commands import command_schedule, run_schedule


class FakeTime:
    """A clock that only moves when somebody sleeps."""

    def __init__(self) -> None:
        self.now_s = 100.0

    def clock(self) -> float:
        return self.now_s

    def sleep(self, seconds: float) -> None:
        self.now_s += seconds


def test_the_schedule_is_the_plate_variables_then_calibrate_camera_then_read_maze():
    schedule = command_schedule(read_maze_after_s=10.0)

    assert [(delay_s, path.name) for delay_s, path in schedule] == [
        (1.0, "variables.jsonl"), (3.0, "calibrate_camera.jsonl"), (10.0, "read_maze.jsonl")]


def test_every_file_of_the_schedule_is_a_fixture_of_the_repository():
    for _, path in command_schedule(read_maze_after_s=10.0):
        assert load_fixture(path)


def test_read_maze_cannot_be_asked_for_before_the_calibration():
    with pytest.raises(ValueError, match="read_maze"):
        command_schedule(read_maze_after_s=3.0)


def test_each_file_is_sent_at_its_time_after_the_start():
    time, sent = FakeTime(), []

    run_schedule(command_schedule(read_maze_after_s=10.0), lambda path: sent.append((time.clock() - 100.0, path.name)),
                 clock=time.clock, sleep=time.sleep)

    assert sent == [(1.0, "variables.jsonl"), (3.0, "calibrate_camera.jsonl"), (10.0, "read_maze.jsonl")]


def test_a_slow_send_does_not_move_the_files_after_it():
    """Sending takes a moment (a connection is opened): the next file still goes at its own time."""
    time, sent = FakeTime(), []

    def slow_send(path) -> None:
        sent.append((time.clock() - 100.0, path.name))
        time.sleep(0.5)

    run_schedule(command_schedule(read_maze_after_s=10.0), slow_send, clock=time.clock, sleep=time.sleep)

    assert [at_s for at_s, _ in sent] == [1.0, 3.0, 10.0]
