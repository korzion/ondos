"""EventDetector on the example maze (2 x 2 cells of 40 mm, 4 mm walls, 12 mm ball, exit marker r = 8 mm at 20, -20).

Cell (0, 0) spans x -40..0 and y -40..0 and has walls on E, S and W; its E wall face is at x = -2.
Cell (1, 0) spans y 0..40 and has walls on N and W; its N wall face is at y = 38.
With wall_hit_margin_mm = 2 the ball (radius 6) is within reach of a face at 8 mm or less.
"""
from __future__ import annotations

import dataclasses
import math
import random

import pytest

from shared import topics as T
from shared.ball_filter import BallFilter
from vision.ball_state import BallState
from vision.event_detector import WALL_HIT_KIND, WALL_SIDES, EventDetector
from vision.tests.maze_layouts import maze_from_text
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


def test_a_contact_goes_on_into_the_next_cell_along_the_same_wall():
    """Cells (1, 0) and (1, 1) both have their N wall: a fast ball crossing between them still hits it once."""
    n_face_y_mm = 38.0
    samples = [ball(-19.0, n_face_y_mm - OUT_OF_REACH_MM - 7.0, vx_mm_s=FAST_MM_S, vy_mm_s=FAST_MM_S),
               ball(-12.0, n_face_y_mm - OUT_OF_REACH_MM, vx_mm_s=FAST_MM_S, vy_mm_s=FAST_MM_S),
               ball(-5.0, n_face_y_mm - IN_REACH_MM, vx_mm_s=FAST_MM_S, vy_mm_s=FAST_MM_S),
               ball(2.0, n_face_y_mm - IN_REACH_MM, vx_mm_s=FAST_MM_S, vy_mm_s=0.3 * FAST_MM_S)]
    hits = run(detector(), samples)
    assert [(hit["wall_side"], hit["cell"]) for hit in hits] == [("n", {"row": 1, "col": 1})]


def test_a_drop_after_the_ball_left_the_reach_still_counts_while_it_moves_towards_the_wall():
    """The filtered speed lags: it can drop only when the ball is back out of reach after the bounce."""
    samples = [ball(E_FACE_X_MM - OUT_OF_REACH_MM - 5.0, -20.0, vx_mm_s=FAST_MM_S),
               ball(E_FACE_X_MM - OUT_OF_REACH_MM, -20.0, vx_mm_s=FAST_MM_S),
               ball(E_FACE_X_MM - IN_REACH_MM, -20.0, vx_mm_s=FAST_MM_S),
               ball(E_FACE_X_MM - IN_REACH_MM - 2.0, -20.0, vx_mm_s=0.75 * FAST_MM_S),
               ball(E_FACE_X_MM - OUT_OF_REACH_MM, -20.0, vx_mm_s=0.2 * FAST_MM_S)]
    hits = run(detector(), samples)
    assert [(hit["wall_side"], hit["x_mm"]) for hit in hits] == [("e", E_FACE_X_MM - OUT_OF_REACH_MM)]


def test_a_bounce_between_two_frames_counts_when_the_last_step_would_have_reached_the_wall():
    """No frame within reach: 12 mm, then 12 mm again after bouncing back, at a step of 9 mm per frame."""
    samples = [ball(E_FACE_X_MM - 30.0, -20.0, vx_mm_s=FAST_MM_S),
               ball(E_FACE_X_MM - 21.0, -20.0, vx_mm_s=FAST_MM_S),
               ball(E_FACE_X_MM - OUT_OF_REACH_MM, -20.0, vx_mm_s=FAST_MM_S),
               ball(E_FACE_X_MM - OUT_OF_REACH_MM, -20.0, vx_mm_s=0.4 * FAST_MM_S)]
    hits = run(detector(), samples)
    assert [(hit["wall_side"], hit["cell"]) for hit in hits] == [("e", {"row": 0, "col": 0})]


def test_a_new_maze_starts_without_contacts():
    """A drop right after the maze changed is no hit of a wall of the old maze."""
    event_detector, maze = detector(), example_maze()
    for sample in hit_on_e_wall()[:3]:
        event_detector.update(sample, maze)
    new_maze = dataclasses.replace(maze, maze_id="other")
    assert event_detector.update(hit_on_e_wall()[3], new_maze)[1] == []


def test_the_event_values_are_the_interface_values():
    assert WALL_HIT_KIND in T.EVENT_KIND_VALUES
    assert {side.name for side in WALL_SIDES} == set(T.WALL_SIDE_VALUES)


# ------------------------------------------------------------ wall hits through the real BallFilter (#181)
# The open demo plate: 8 x 8 cells of 25 mm, outer walls only, written like the team mazes in maze_layouts.
OPEN_ROOM = """
#################
#x..............#
#...............#
#...............#
#...............#
#...............#
#...............#
#...............#
#...............#
#...............#
#...............#
#...............#
#...............#
#...............#
#...............#
#...............#
#######E#########
"""
ROOM_FACE_MM = 99.0  # its E wall face is at x = 99, its S wall face at y = -99
HALF = 0.5  # a ball radius is half its diameter
CAMERA_FPS_HZ = 30.0
MEAS_NOISE_MM = 0.5
RUNS = 20
START_X_MM = -90.0
RUN_AFTER_S = 1.0  # time the ball is followed after it reached the wall
ROW_CENTRES_Y_MM = (-62.5, -37.5, -12.5, 12.5, 37.5, 62.5)


def open_room():
    return maze_from_text("open-room", OPEN_ROOM)


def filtered_run(maze, position_at_s, seed: int, duration_s: float) -> int:
    """Number of wall hits when a ball at position_at_s(t) = (x_mm, y_mm) is measured at 30 fps with camera noise
    and filtered by the BallFilter of BallTracker, as VisionNode does it."""
    rng = random.Random(seed)
    variables = VisionVariables.load()
    ball_filter = BallFilter(variables.get("filter_noise"), variables.get("lost_timeout_ms"))
    event_detector = EventDetector(variables)
    phase_s = rng.random() / CAMERA_FPS_HZ  # where the bounce falls between two frames
    hits = 0
    for frame in range(round(duration_s * CAMERA_FPS_HZ)):
        t_s = phase_s + frame / CAMERA_FPS_HZ
        x_mm, y_mm = position_at_s(t_s)
        meas_x_mm, meas_y_mm = x_mm + rng.gauss(0.0, MEAS_NOISE_MM), y_mm + rng.gauss(0.0, MEAS_NOISE_MM)
        estimate = ball_filter.update(meas_x_mm, meas_y_mm, t_s)
        state = BallState(estimate.x_mm, estimate.y_mm, estimate.vx_mm_s, estimate.vy_mm_s, estimate.is_visible,
                          estimate.is_predicted, meas_x_mm, meas_y_mm)
        hits += len(event_detector.update(state, maze)[1])
    return hits


@pytest.mark.parametrize("speed_mm_s", [100.0, 200.0, 300.0, 400.0, 500.0])
@pytest.mark.parametrize("speed_kept", [0.0, 0.3, 0.6])
def test_a_ball_rolling_into_a_wall_through_the_ball_filter_is_one_hit(speed_mm_s, speed_kept):
    """It stops at the E wall or bounces back with this share of its speed; every run gives exactly one hit."""
    maze = open_room()
    contact_x_mm = ROOM_FACE_MM - HALF * maze.ball_diameter_mm
    contact_s = (contact_x_mm - START_X_MM) / speed_mm_s

    def x_at_s(t_s: float) -> float:
        if t_s < contact_s:
            return START_X_MM + speed_mm_s * t_s
        return contact_x_mm - speed_kept * speed_mm_s * (t_s - contact_s)

    hits = [filtered_run(maze, lambda t_s, seed=seed: (x_at_s(t_s), ROW_CENTRES_Y_MM[seed % len(ROW_CENTRES_Y_MM)]),
                         seed, contact_s + RUN_AFTER_S) for seed in range(RUNS)]
    assert hits == [1] * RUNS


@pytest.mark.parametrize("speed_mm_s", [100.0, 300.0, 500.0])
def test_a_ball_rolling_along_a_wall_through_the_ball_filter_is_no_hit(speed_mm_s):
    """Along the S wall, 1 mm from touching it, from the W side of the plate to the middle."""
    maze = open_room()
    y_mm = -ROOM_FACE_MM + HALF * maze.ball_diameter_mm + 1.0
    hits = [filtered_run(maze, lambda t_s: (START_X_MM + speed_mm_s * t_s, y_mm), seed, -START_X_MM / speed_mm_s)
            for seed in range(RUNS)]
    assert hits == [0] * RUNS


# Example maze: the E wall of (0, 0) ends at y = 0; the centre of (1, 1) is 18 mm from its E wall face.
EXAMPLE_BALL_RADIUS_MM = 6.0
PRESSED_GAP_MM = 0.5
WALL_END_MM = (E_FACE_X_MM - EXAMPLE_BALL_RADIUS_MM - PRESSED_GAP_MM, 0.0)  # against the E wall of (0, 0), at its end
OPEN_CELL_CENTRE_MM = (20.0, 20.0)  # centre of (1, 1)
ALONG_WALL_MM = 30.0
BRAKE_MM = 10.0


@pytest.mark.parametrize("speed_mm_s", [60.0, 100.0, 150.0])
def test_a_ball_leaving_a_wall_end_and_braking_in_an_open_cell_is_no_hit(speed_mm_s):
    """North along the E wall of (0, 0); where it ends, straight east into (1, 1), braking to a stop at its centre,
    far from any wall (#181 review). The contact with the E wall must not last until the braking."""
    start_x_mm, start_y_mm = WALL_END_MM
    to_x_mm, to_y_mm = OPEN_CELL_CENTRE_MM[0] - start_x_mm, OPEN_CELL_CENTRE_MM[1] - start_y_mm
    leg_mm = math.hypot(to_x_mm, to_y_mm)
    along_s = ALONG_WALL_MM / speed_mm_s
    cruise_s = (leg_mm - BRAKE_MM) / speed_mm_s
    brake_s = 2 * BRAKE_MM / speed_mm_s  # uniform braking from speed_mm_s to 0 over BRAKE_MM takes 2 d / v

    def distance_on_leg_mm(t_s: float) -> float:
        if t_s < cruise_s:
            return speed_mm_s * t_s
        braking_s = min(t_s - cruise_s, brake_s)
        return leg_mm - BRAKE_MM + speed_mm_s * braking_s - speed_mm_s * braking_s ** 2 / (2 * brake_s)

    def position_at_s(t_s: float) -> tuple[float, float]:
        if t_s < along_s:
            return start_x_mm, start_y_mm - ALONG_WALL_MM + speed_mm_s * t_s
        share = distance_on_leg_mm(t_s - along_s) / leg_mm
        return start_x_mm + share * to_x_mm, start_y_mm + share * to_y_mm

    hits = [filtered_run(example_maze(), position_at_s, seed, along_s + cruise_s + brake_s + RUN_AFTER_S)
            for seed in range(RUNS)]
    assert hits == [0] * RUNS
