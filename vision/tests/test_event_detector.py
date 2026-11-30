"""EventDetector on the example maze (2 x 2 cells of 40 mm, 4 mm walls, 12 mm ball, exit marker r = 8 mm at 20, -20).

Cell (0, 0) spans x -40..0 and y -40..0 and has walls on E, S and W; its E wall face is at x = -2.
Cell (1, 0) spans y 0..40 and has walls on N and W; its N wall face is at y = 38.
With wall_hit_margin_mm = 2 the ball (radius 6) is within reach of a face at 8 mm or less.
"""
from __future__ import annotations

import pytest

from vision.ball_state import BallState
from vision.event_detector import EventDetector
from vision.tests.test_path_planner import example_maze
from vision.vision_variables import VisionVariables

EXIT_MM = (20.0, -20.0)
EXIT_RADIUS_MM = 8.0
OUTSIDE_EXIT_MM = 5.0  # C-R4: false 5 mm outside the marker
JUST_INSIDE_MM = 0.5
MARGIN_MM = 2.0
MIN_SPEED_MM_S = 30.0
FAST_MM_S = 200.0
SLOW_MM_S = 20.0
CELL_00_CENTRE_MM = (-20.0, -20.0)
E_FACE_X_MM = -2.0
OUT_OF_REACH_MM = 12.0  # distance from a wall face larger than radius + margin
IN_REACH_MM = 7.0


def detector(min_speed_mm_s: float = MIN_SPEED_MM_S) -> EventDetector:
    variables = VisionVariables.load()
    variables.apply({"wall_hit_margin_mm": MARGIN_MM, "wall_hit_min_speed_mm_s": min_speed_mm_s})
    return EventDetector(variables)


def ball(x_mm: float, y_mm: float, vx_mm_s: float = 0.0, vy_mm_s: float = 0.0, is_visible: bool = True,
         is_predicted: bool = False, meas_mm: tuple[float, float] | None = None) -> BallState:
    """A measured ball; meas_mm sets a measurement that differs from the filtered position."""
    meas_x_mm, meas_y_mm = (x_mm, y_mm) if meas_mm is None else meas_mm
    return BallState(x_mm=x_mm, y_mm=y_mm, vx_mm_s=vx_mm_s, vy_mm_s=vy_mm_s, is_visible=is_visible,
                     is_predicted=is_predicted, meas_x_mm=meas_x_mm, meas_y_mm=meas_y_mm)


def run(event_detector: EventDetector, samples: list[BallState]) -> list[dict]:
    """All wall hits found in these samples, in order."""
    maze = example_maze()
    return [event for sample in samples for event in event_detector.update(sample, maze)[1]]


def hit_on_e_wall() -> list[BallState]:
    """Fast towards the E wall of cell (0, 0); the speed drops sharply once the ball reaches it."""
    return [
        ball(E_FACE_X_MM - 2 * OUT_OF_REACH_MM, -20.0, vx_mm_s=FAST_MM_S),
        ball(E_FACE_X_MM - OUT_OF_REACH_MM, -20.0, vx_mm_s=FAST_MM_S),
        ball(E_FACE_X_MM - IN_REACH_MM, -20.0, vx_mm_s=FAST_MM_S),
        ball(E_FACE_X_MM - IN_REACH_MM + 1.0, -20.0, vx_mm_s=0.3 * FAST_MM_S),
        ball(E_FACE_X_MM - IN_REACH_MM, -20.0, vx_mm_s=-0.5 * FAST_MM_S),
    ]


# ------------------------------------------------------------ is_on_exit (C-R4)
@pytest.mark.parametrize("offset_mm", [(0.0, 0.0), (EXIT_RADIUS_MM - JUST_INSIDE_MM, 0.0),
                                       (0.0, -(EXIT_RADIUS_MM - JUST_INSIDE_MM))])
def test_ball_on_the_marker_is_on_exit(offset_mm):
    sample = ball(EXIT_MM[0] + offset_mm[0], EXIT_MM[1] + offset_mm[1])
    assert detector().update(sample, example_maze())[0] is True


@pytest.mark.parametrize("direction", [(1, 0), (-1, 0), (0, 1), (0, -1)])
def test_ball_5_mm_outside_the_marker_is_not_on_exit(direction):
    distance_mm = EXIT_RADIUS_MM + OUTSIDE_EXIT_MM
    sample = ball(EXIT_MM[0] + direction[0] * distance_mm, EXIT_MM[1] + direction[1] * distance_mm)
    assert detector().update(sample, example_maze())[0] is False


def test_is_on_exit_uses_the_measured_centre_not_the_filtered_one():
    outside_mm = (EXIT_MM[0], EXIT_MM[1] + EXIT_RADIUS_MM + OUTSIDE_EXIT_MM)
    maze = example_maze()
    assert detector().update(ball(*EXIT_MM, meas_mm=outside_mm), maze)[0] is False
    assert detector().update(ball(*outside_mm, meas_mm=EXIT_MM), maze)[0] is True


@pytest.mark.parametrize("sample", [
    ball(*EXIT_MM, is_predicted=True),
    ball(*EXIT_MM, is_visible=False),
    BallState(*EXIT_MM, 0.0, 0.0, is_visible=True, is_predicted=False, meas_x_mm=None, meas_y_mm=None),
])
def test_a_ball_without_a_measurement_is_not_on_exit_and_has_no_events(sample):
    assert detector().update(sample, example_maze()) == (False, [])


# ------------------------------------------------------------ wall hits (C-R6)
def test_a_fast_ball_stopped_by_a_wall_is_one_hit():
    hits = run(detector(), hit_on_e_wall())
    assert hits == [{"kind": "wall_hit", "cell": {"row": 0, "col": 0}, "x_mm": E_FACE_X_MM - IN_REACH_MM + 1.0,
                     "y_mm": -20.0, "wall_side": "e", "impact_speed_mm_s": FAST_MM_S}]


def test_a_second_contact_after_leaving_the_wall_is_a_second_hit():
    away = [ball(E_FACE_X_MM - OUT_OF_REACH_MM, -20.0, vx_mm_s=-FAST_MM_S)]
    assert len(run(detector(), hit_on_e_wall() + away + hit_on_e_wall())) == 2


def test_the_speed_just_before_the_ball_reaches_the_wall_counts_as_the_impact_speed():
    """The filtered speed can already have dropped in the first frame within reach."""
    samples = [ball(E_FACE_X_MM - OUT_OF_REACH_MM, -20.0, vx_mm_s=FAST_MM_S),
               ball(E_FACE_X_MM - IN_REACH_MM, -20.0, vx_mm_s=0.4 * FAST_MM_S)]
    assert [hit["impact_speed_mm_s"] for hit in run(detector(), samples)] == [FAST_MM_S]


def test_a_ball_rolling_along_a_wall_is_no_hit():
    """Within reach of the S wall of cell (0, 0) the whole time, but moving along it."""
    s_face_y_mm = -38.0
    samples = [ball(x_mm, s_face_y_mm + IN_REACH_MM, vx_mm_s=FAST_MM_S) for x_mm in (-30.0, -25.0, -20.0, -15.0)]
    samples.append(ball(-12.0, s_face_y_mm + IN_REACH_MM))
    assert run(detector(), samples) == []


def test_a_slow_ball_stopping_at_a_wall_is_no_hit():
    samples = [ball(E_FACE_X_MM - OUT_OF_REACH_MM, -20.0, vx_mm_s=SLOW_MM_S),
               ball(E_FACE_X_MM - IN_REACH_MM, -20.0, vx_mm_s=SLOW_MM_S),
               ball(E_FACE_X_MM - IN_REACH_MM + 1.0, -20.0)]
    assert run(detector(), samples) == []


def test_the_minimum_speed_is_read_on_every_update():
    """wall_hit_min_speed_mm_s is a live variable (C.7)."""
    assert run(detector(min_speed_mm_s=2 * FAST_MM_S), hit_on_e_wall()) == []


def test_no_hit_where_the_cell_has_no_wall():
    """Cell (0, 0) is open to the north: a ball stopping near that border hits nothing."""
    samples = [ball(-20.0, -14.0, vy_mm_s=FAST_MM_S), ball(-20.0, -7.0, vy_mm_s=FAST_MM_S), ball(-20.0, -6.0)]
    assert run(detector(), samples) == []


@pytest.mark.parametrize(("side", "cell", "start_mm", "velocity"), [
    ("n", {"row": 1, "col": 0}, (-20.0, 20.0), (0, 1)),
    ("e", {"row": 0, "col": 0}, CELL_00_CENTRE_MM, (1, 0)),
    ("s", {"row": 0, "col": 0}, CELL_00_CENTRE_MM, (0, -1)),
    ("w", {"row": 0, "col": 0}, CELL_00_CENTRE_MM, (-1, 0)),
])
def test_a_hit_names_the_side_of_the_wall(side, cell, start_mm, velocity):
    """From the cell centre the wall face is 18 mm away: the ball reaches it in the third sample."""
    dx, dy = velocity
    steps_mm = (0.0, 6.0, 11.0, 12.0)
    speeds_mm_s = (FAST_MM_S, FAST_MM_S, FAST_MM_S, 0.0)
    samples = [ball(start_mm[0] + dx * step_mm, start_mm[1] + dy * step_mm,
                    vx_mm_s=dx * speed_mm_s, vy_mm_s=dy * speed_mm_s)
               for step_mm, speed_mm_s in zip(steps_mm, speeds_mm_s)]
    hits = run(detector(), samples)
    assert [(hit["wall_side"], hit["cell"]) for hit in hits] == [(side, cell)]
