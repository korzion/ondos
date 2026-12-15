"""Tests of the command view (auto-controller/tools/command_view.py).

TEST PLAN
No broker and no window are needed: the state gets the payload bytes as MQTT would deliver them and the time as a
number, and the drawing is an image whose pixels are checked.

1. Answered      a ball sample whose command comes is answered on that topic, with its tilt, and logged.
2. Not answered  a sample without a command is closed after the wait, with the ai/status shortly after the decision
                 as its reason; a sample that never gets a route takes the status one period later; a replayed
                 sample is not answered. Every ai/status from 40 ms before to 250 ms after the sample and its
                 route is kept with it (the rule of D-T4).
   New run       the first ball seq of the input coming again clears the outcomes (a second D-T4 run).
3. Maze         vision/maze gives the maze of the drawing, with the same fields as a maze file.
4. Drawing       the far row is on top; the arrow points in the direction of the tilt (D4: +x right, +y up on the
                 screen); a sample without a command gets the red cross; a bad message is logged, not raised.
"""
import json
import sys
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parents[1]))  # repo root, for `import shared`

import command_view as cv  # noqa: E402

from shared import topics as T  # noqa: E402

# A 2 x 2 maze of 40 mm cells around the board centre: x and y from -40 to +40 mm (the maze of D-T4).
MAZE = {"maze_id": "demo", "source": "file_checked", "cell_size_mm": 40.0, "rows": 2, "cols": 2,
        "origin_x_mm": -40.0, "origin_y_mm": -40.0, "walls": [[14, 14], [9, 3]], "wall_thickness_mm": 4.0,
        "wall_height_mm": 10.0, "start_cell": {"row": 0, "col": 0}, "exit_cell": {"row": 0, "col": 1},
        "exit_x_mm": 20.0, "exit_y_mm": -20.0, "exit_radius_mm": 8.0, "ball_diameter_mm": 12.7,
        "target_cell": None}
PX_PER_MM = cv.MAZE_PX / 80.0  # the maze is 80 mm wide and high
# the ball at scale (12.7 mm) would be 51 px in this small maze; it is drawn at most MAX_BALL_RADIUS_PX
BALL_RADIUS_PX = min(cv.MAX_BALL_RADIUS_PX, round(12.7 / 2 * PX_PER_MM))


def payload(writer: str, **fields) -> bytes:
    return json.dumps({"timestamp_s": 1796378400.0, "seq": 0, "version": 1, "writer": writer, **fields}).encode()


def ball(seq: int, x_mm: float = 0.0, y_mm: float = 0.0, writer: str = "vision") -> bytes:
    return payload(writer, seq=seq, x_mm=x_mm, y_mm=y_mm, vx_mm_s=0.0, vy_mm_s=0.0, is_visible=True,
                   is_predicted=False, is_on_exit=False, frame_age_ms=15.0, meas_x_mm=x_mm, meas_y_mm=y_mm)


def route(ball_seq: int) -> bytes:
    return payload("vision", maze_id="demo", target_cell=None, ball_seq=ball_seq, status="valid",
                   ball_cell={"row": 0, "col": 0},
                   target_points_mm=[[-20.0, 20.0], [20.0, 20.0]], distance_to_exit_cells=2)


def command(topic: str, ball_seq: int, x_deg: float, y_deg: float) -> bytes:
    extra = {"model_version": "ppo-20261201-2"} if topic == T.AI_TARGET_TILT else {}
    return payload("auto_controller", target_tilt_x_deg=x_deg, target_tilt_y_deg=y_deg, ball_seq=ball_seq,
                   maze_id="demo", **extra)


def status(value: str) -> bytes:
    return payload("auto_controller", active_controller="pid", status=value, policy=None, model_version=None,
                   target_points_mm=[[-20.0, 20.0]])


def play(state: cv.ViewState, events: list) -> cv.ViewState:
    for at_s, *message in events:
        state.message(*message, at_s) if message else state.tick(at_s)
    return state


def pixel(x_mm: float, y_mm: float) -> tuple[int, int]:
    """Expected pixel of a board point: x from the left margin, y from the top of the maze (the +40 mm edge)."""
    return (round(cv.MARGIN_PX + (x_mm + 40.0) * PX_PER_MM),
            round(cv.HEADER_PX + cv.MARGIN_PX + (40.0 - y_mm) * PX_PER_MM))


def colour_at(image: np.ndarray, point: tuple[int, int]) -> tuple[int, ...]:
    return tuple(int(v) for v in image[point[1], point[0]])


# ---------------------------------------------------------------- 1. Answered
def test_a_sample_with_a_command_is_answered_with_its_tilt():
    state = play(cv.ViewState(), [
        (1.00, T.VISION_BALL, ball(7)), (1.01, T.PLAN_ROUTE, route(7)),
        (1.02, T.CONTROL_TARGET_TILT, command(T.CONTROL_TARGET_TILT, 7, -0.1, 1.4)),
    ])

    assert (state.shown.seq, state.shown.command_topic) == (7, T.CONTROL_TARGET_TILT)
    assert (state.answered_count, state.not_answered_count) == (1, 0)
    assert state.log[-1] == "seq 7  answered on control/target_tilt | x -0.10 y +1.40 deg"


# ---------------------------------------------------------------- 2. Not answered
def test_a_sample_without_a_command_takes_the_status_right_after_the_decision():
    state = play(cv.ViewState(), [
        (0.90, T.AI_STATUS, status("active")),
        (1.00, T.VISION_BALL, ball(105)), (1.01, T.PLAN_ROUTE, route(105)),
        (1.03, T.AI_STATUS, status("e_stop")),     # the decision on 105
        (1.10,),
        (1.20, T.AI_STATUS, status("stale_game")),  # later: not about 105
        (1.40,),
    ])

    assert state.shown.seq == 105 and state.shown.command_topic is None
    assert state.log[-1] == "seq 105  NO COMMAND | ai/status e_stop"
    assert state.not_answered_count == 1


def test_a_sample_is_not_closed_before_its_command_can_still_come():
    state = play(cv.ViewState(), [(1.00, T.VISION_BALL, ball(5)), (1.01, T.PLAN_ROUTE, route(5)), (1.2,)])

    assert state.shown is None and not state.log


def test_a_sample_that_never_gets_a_route_takes_the_status_one_period_later():
    state = play(cv.ViewState(), [
        (0.90, T.AI_STATUS, status("stale_platform")),
        (1.00, T.VISION_BALL, ball(9)),
        (1.07, T.AI_STATUS, status("no_path")),     # within one ai/status period: about sample 9
        (1.27, T.AI_STATUS, status("stale_game")),  # later: not about it
        (1.6,),
    ])

    assert state.log[-1] == "seq 9  NO COMMAND | ai/status no_path"


def test_a_route_that_comes_late_moves_the_decision_to_its_arrival():
    state = play(cv.ViewState(), [
        (0.90, T.AI_STATUS, status("stale_game")),
        (1.00, T.VISION_BALL, ball(7)), (1.15,),   # one period passes without a route
        (1.36, T.PLAN_ROUTE, route(7)),
        (1.37, T.AI_STATUS, status("ball_lost")),  # the decision on sample 7
        (1.50, T.AI_STATUS, status("stale_platform")),
        (1.8,),
    ])

    assert state.log[-1] == "seq 7  NO COMMAND | ai/status ball_lost"


def test_the_statuses_around_the_decision_are_kept_with_the_sample():
    state = play(cv.ViewState(), [
        (1.00, T.VISION_BALL, ball(5)),
        (1.07, T.AI_STATUS, status("idle")),       # 40 ms before the decision: still in the window
        (1.11, T.PLAN_ROUTE, route(5)),            # the decision on sample 5
        (1.30, T.AI_STATUS, status("e_stop")),     # 190 ms after: in the window
        (1.37, T.AI_STATUS, status("stale_game")),  # 260 ms after: outside
        (1.6,),
    ])

    assert state.outcomes[5].statuses_seen == ("idle", "e_stop")


def test_the_first_seq_coming_again_starts_a_new_run():
    state = cv.ViewState(first_seq=99)
    first_run = [(1.00, T.VISION_BALL, ball(99)), (1.01, T.PLAN_ROUTE, route(99)),
                 (1.02, T.CONTROL_TARGET_TILT, command(T.CONTROL_TARGET_TILT, 99, 1.0, 1.0)),
                 (2.00, T.VISION_BALL, ball(100)), (2.6,)]
    play(state, first_run)
    assert set(state.outcomes) == {99, 100} and state.answered_count == 1

    play(state, [(10.00, T.VISION_BALL, ball(99)), (10.6,)])  # the input is played again

    assert set(state.outcomes) == {99}
    assert (state.answered_count, state.not_answered_count) == (0, 1)


def test_a_replayed_sample_is_not_answered():
    state = play(cv.ViewState(), [(1.00, T.VISION_BALL, ball(113, writer="replay")), (1.5,)])

    assert state.log[-1] == "seq 113  NO COMMAND | replayed sample (D ignores replay)"


# ---------------------------------------------------------------- 3. Maze
def test_vision_maze_gives_the_maze():
    state = play(cv.ViewState(), [(0.0, T.VISION_MAZE, payload("vision", **MAZE))])

    assert (state.maze.maze_id, state.maze.rows, state.maze.cols) == ("demo", 2, 2)
    assert state.maze.walls == ((14, 14), (9, 3))
    assert (state.maze.start_cell, state.maze.exit_cell) == ((0, 0), (0, 1))


# ---------------------------------------------------------------- 4. Drawing
def answered_state(x_deg: float, y_deg: float) -> cv.ViewState:
    return play(cv.ViewState(), [
        (0.0, T.VISION_MAZE, payload("vision", **MAZE)),
        (1.00, T.VISION_BALL, ball(1)), (1.01, T.PLAN_ROUTE, route(1)),
        (1.02, T.AI_TARGET_TILT, command(T.AI_TARGET_TILT, 1, x_deg, y_deg)),
    ])


def test_the_arrow_points_in_the_direction_of_the_tilt():
    green = cv.ARROW_COLOURS[T.AI_TARGET_TILT]
    centre = pixel(0.0, 0.0)
    radius_px = BALL_RADIUS_PX  # the arrow starts at the edge of the ball
    # 5 deg of the default 10 deg limit is half the full arrow; a point halfway along it
    on_arrow_px = radius_px + cv.ARROW_FULL_TILT_PX // 4

    right = cv.render(answered_state(5.0, 0.0))
    assert colour_at(right, (centre[0] + on_arrow_px, centre[1])) == green
    assert colour_at(right, (centre[0] - on_arrow_px, centre[1])) != green

    up = cv.render(answered_state(0.0, 5.0))  # +y is away from the operator: up on the screen
    assert colour_at(up, (centre[0], centre[1] - on_arrow_px)) == green
    assert colour_at(up, (centre[0], centre[1] + on_arrow_px)) != green


def test_a_small_tilt_still_gets_an_arrow_outside_the_ball():
    green = cv.ARROW_COLOURS[T.AI_TARGET_TILT]
    centre = pixel(0.0, 0.0)
    radius_px = BALL_RADIUS_PX
    image = cv.render(answered_state(0.2, 0.0))  # 0.2 deg alone would be 3 px long
    assert colour_at(image, (centre[0] + radius_px + 10, centre[1])) == green


def test_the_far_row_is_drawn_on_top():
    image = cv.render(answered_state(0.0, 0.0))
    # cell (1, 0) has wall flags 9 = N + W: its north wall is the top edge of the maze, y = +40 mm
    assert colour_at(image, pixel(-20.0, 40.0)) == cv.WALL_COLOUR
    # the middle of the left column between rows 0 and 1 is open (no S wall in (1, 0), no N wall in (0, 0))
    assert colour_at(image, pixel(-30.0, 0.0)) != cv.WALL_COLOUR


def test_a_sample_without_a_command_gets_the_red_cross():
    state = play(cv.ViewState(), [
        (0.0, T.VISION_MAZE, payload("vision", **MAZE)),
        (0.9, T.AI_STATUS, status("e_stop")),
        (1.00, T.VISION_BALL, ball(2)), (1.01, T.PLAN_ROUTE, route(2)), (1.5,),
    ])
    image = cv.render(state)
    radius = BALL_RADIUS_PX
    centre = pixel(0.0, 0.0)
    corner = (centre[0] + radius + 5, centre[1] + radius + 5)  # on the cross, outside the ball
    assert colour_at(image, corner) == cv.NO_COMMAND_COLOUR


def test_a_bad_message_is_logged_not_raised():
    state = cv.ViewState()
    state.message(T.AI_STATUS, b"not json", 1.0)
    state.message(T.AI_STATUS, status("flying"), 1.1)

    assert len(state.log) == 2 and all(line.startswith("!! bad ai/status") for line in state.log)
    cv.render(state)  # nothing to draw yet but the log
