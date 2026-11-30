"""Tests of C · Vision (design document C.9).

    python run_test.py --list
    python run_test.py <TEST-ID> [--input DIR]

Inputs are in fixtures/<TEST-ID>/. Each test prints PASS or FAIL for every check;
see shared/testing/runner.py for the helpers (check, load_json, play_fixture, observe, checklist).
"""
import math
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))  # repo root, for `import shared`

from shared.testing import TestSuite  # noqa: E402

suite = TestSuite(__file__)


@suite.test("C-T1", "Position accuracy", requirement="C-R1")
def c_t1(t):
    t.not_implemented()


@suite.test("C-T2", "Delay", requirement="C-R2")
def c_t2(t):
    t.not_implemented()


@suite.test("C-T3", "Maze scan", requirement="C-R3")
def c_t3(t):
    t.not_implemented()


# ------------------------------------------------------------ C-T4
C_T4_FULL_TURN_DEG = 360.0
C_T4_ROLL_SPEED_MM_S = 50.0  # the rolling ball moves slowly; the exit decision does not use the speed
C_T4_HALF = 0.5  # the maze centre is half the maze size from its origin corner


def _load_c_t4_maze(t, maze_file: str):
    """Maze file of C-T4: a name in the input folder, or a path from the repository root."""
    from shared.mazes import MazeGrid

    path = t.path(maze_file)
    if not path.exists():
        path = Path(__file__).resolve().parents[1] / maze_file
    return MazeGrid.load(str(path))


# ASSUMPTION (#56): the design document does not say how the ball is moved. The test gives EventDetector the ball
# samples BallTracker would give, so the result depends only on the exit decision, not on the camera.
def _c_t4_ball(maze, distance_mm: float, angle_deg: float, is_visible: bool = True, is_predicted: bool = False,
               is_rolling_in: bool = False):
    """A ball sample at this distance from the exit marker centre, in this direction.

    It moves away from the marker centre, or towards it when is_rolling_in."""
    from vision.ball_state import BallState

    dx, dy = math.cos(math.radians(angle_deg)), math.sin(math.radians(angle_deg))
    x_mm, y_mm = maze.exit_x_mm + distance_mm * dx, maze.exit_y_mm + distance_mm * dy
    speed_mm_s = -C_T4_ROLL_SPEED_MM_S if is_rolling_in else C_T4_ROLL_SPEED_MM_S
    is_measured = is_visible and not is_predicted
    return BallState(x_mm=x_mm, y_mm=y_mm, vx_mm_s=speed_mm_s * dx, vy_mm_s=speed_mm_s * dy,
                     is_visible=is_visible, is_predicted=is_predicted,
                     meas_x_mm=x_mm if is_measured else None, meas_y_mm=y_mm if is_measured else None)


def _c_t4_is_on_exit(maze, sample) -> bool:
    """is_on_exit of one sample, from a new EventDetector with the default variables of Vision."""
    from vision.event_detector import EventDetector
    from vision.vision_variables import VisionVariables

    return EventDetector(VisionVariables.load()).update(sample, maze)[0]


def _check_c_t4_distance(t, maze, distance_mm: float, angles_deg: list[float], label: str) -> None:
    """The ball at this distance from the marker centre, in every direction: true exactly when it is on the marker."""
    expected = distance_mm <= maze.exit_radius_mm
    results = [_c_t4_is_on_exit(maze, _c_t4_ball(maze, distance_mm, angle_deg)) for angle_deg in angles_deg]
    correct = sum(result == expected for result in results)
    t.check(f"{label} ({distance_mm:g} mm from the centre): is_on_exit {str(expected).lower()}",
            correct == len(results), f"{correct} of {len(results)} directions")


def _c_t4_roll_in_distances_mm(outside_distance_mm: float, step_mm: float) -> list[float]:
    """Distances from the marker centre on the way in: from outside_distance_mm exactly to 0, every step_mm."""
    steps_before_centre = math.ceil(outside_distance_mm / step_mm)
    return [outside_distance_mm - i * step_mm for i in range(steps_before_centre)] + [0.0]


def _check_c_t4_roll(t, maze, outside_distance_mm: float, step_mm: float) -> None:
    """Method of C-R4: the ball rolls from next to the marker (on the side of the maze centre) onto it and back."""
    centre_x_mm = maze.origin_x_mm + C_T4_HALF * maze.cols * maze.cell_size_mm
    centre_y_mm = maze.origin_y_mm + C_T4_HALF * maze.rows * maze.cell_size_mm
    angle_deg = math.degrees(math.atan2(centre_y_mm - maze.exit_y_mm, centre_x_mm - maze.exit_x_mm))
    distances_in_mm = _c_t4_roll_in_distances_mm(outside_distance_mm, step_mm)
    path = ([(d, True) for d in distances_in_mm] +                      # rolling in, towards the marker centre
            [(d, False) for d in reversed(distances_in_mm[:-1])])        # rolling out again, away from it
    wrong = [round(d, 3) for d, is_rolling_in in path
             if _c_t4_is_on_exit(maze, _c_t4_ball(maze, d, angle_deg, is_rolling_in=is_rolling_in))
             != (d <= maze.exit_radius_mm)]
    t.check("ball rolled onto the marker and off again: is_on_exit true exactly while on the marker", not wrong,
            f"{len(path)} samples every {step_mm:g} mm, from {outside_distance_mm:g} mm"
            + (f", wrong at {wrong} mm" if wrong else ""))


@suite.test("C-T4", "Exit detection", requirement="C-R4")
def c_t4(t):
    params = t.load_json("params.json")
    maze = _load_c_t4_maze(t, params["maze_file"])
    print(f"  maze {maze.maze_id}: exit marker at ({maze.exit_x_mm:g}, {maze.exit_y_mm:g}) mm, "
          f"radius {maze.exit_radius_mm:g} mm")
    angles_deg = [i * C_T4_FULL_TURN_DEG / params["directions"] for i in range(params["directions"])]
    for distance_mm in params["distances_mm"]:
        _check_c_t4_distance(t, maze, distance_mm, angles_deg, "ball placed")
    outside_distance_mm = maze.exit_radius_mm + params["outside_mm"]
    outside_label = f"ball {params['outside_mm']:g} mm outside the marker"
    _check_c_t4_distance(t, maze, outside_distance_mm, angles_deg, outside_label)
    _check_c_t4_roll(t, maze, outside_distance_mm, params["roll_step_mm"])
    # IF-04: is_on_exit is false while the ball is predicted or not visible, even on the marker
    t.check("predicted ball on the marker: is_on_exit false",
            _c_t4_is_on_exit(maze, _c_t4_ball(maze, 0.0, 0.0, is_predicted=True)) is False)
    t.check("lost ball on the marker: is_on_exit false",
            _c_t4_is_on_exit(maze, _c_t4_ball(maze, 0.0, 0.0, is_visible=False)) is False)


@suite.test("C-T5", "Lost ball", requirement="C-R5")
def c_t5(t):
    t.not_implemented()


@suite.test("C-T6", "Wall hits", requirement="C-R6")
def c_t6(t):
    t.not_implemented()


@suite.test("C-T7", "Route", requirement="C-R7")
def c_t7(t):
    t.not_implemented()


@suite.test("C-T8", "Maze change", requirement="C-R8")
def c_t8(t):
    t.not_implemented()


@suite.test("C-T9", "False pauses", requirement="C-R9")
def c_t9(t):
    t.not_implemented()


if __name__ == "__main__":
    suite.main()
