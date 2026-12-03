"""Tests of the sim view (auto-controller/tools/sim_view.py).

TEST PLAN
1. Playback   the frame shown at a time is the last one that started by then; after the end the last frame stays.
2. Results    the line under a maze gives the time, the wall hits and the tilt while playing, the result at the end.
3. Drawing    the panel draws the ball at its board position and the arrow in the direction of the tilt.
4. Episode    the PID Controller plays one D-T2 case in TrainEnv: the ball starts in the start cell of the maze file,
              the times count up and the episode ends at the exit or at the time limit. Skipped without the AI
              packages (auto-controller/ai/requirements.txt).
"""
import json
import sys
from pathlib import Path

import pytest

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parents[1]))  # repo root, for `import shared`

pytest.importorskip("pybullet")
pytest.importorskip("stable_baselines3")

import command_view as view  # noqa: E402
import sim_view as sv  # noqa: E402

from shared.mazes import MazeGrid  # noqa: E402

REPO_ROOT = HERE.parents[1]
DEMO_MAZE = MazeGrid.load(str(REPO_ROOT / "shared" / "mazes" / "demo.json"))


def frame(time_s: float, x_mm: float = 0.0, y_mm: float = 0.0, tilt_x: float = 0.0, tilt_y: float = 0.0,
          wall_hits: int = 0) -> sv.Frame:
    return sv.Frame(time_s, x_mm, y_mm, (), tilt_x, tilt_y, wall_hits)


def episode(*frames: sv.Frame, reached_exit: bool = True) -> sv.Episode:
    return sv.Episode("PID", "test", tuple(frames), reached_exit, max_tilt_deg=4.0)


# ---------------------------------------------------------------- 1. Playback
def test_the_frame_shown_is_the_last_one_started():
    played = episode(frame(0.0), frame(0.033), frame(0.066))

    assert sv.frame_at(played, 0.0)[0] == 0
    assert sv.frame_at(played, 0.05)[0] == 1
    assert sv.frame_at(played, 0.066)[0] == 2
    assert sv.frame_at(played, 99.0)[0] == 2


# ---------------------------------------------------------------- 2. Results
def test_the_result_line_while_playing_and_at_the_end():
    played = episode(frame(0.0), frame(12.34, tilt_x=1.25, tilt_y=-0.5, wall_hits=3))

    assert sv._result_line(played, played.frames[0], is_over=False) == (
        "  0.0 s | wall hits 0 | tilt x +0.0 y +0.0 deg (limit 4.0)")
    assert sv._result_line(played, played.frames[1], is_over=True) == " 12.3 s | wall hits 3 | REACHED THE EXIT"
    missed = episode(frame(120.0), reached_exit=False)
    assert sv._result_line(missed, missed.frames[0], is_over=True).endswith("did not reach the exit (time limit)")


# ---------------------------------------------------------------- 3. Drawing
def test_the_panel_draws_the_ball_and_the_arrow_of_the_tilt():
    # the centre of cell (4, 4) of the demo maze: origin -100 mm + 4.5 cells of 25 mm
    x_mm = y_mm = -100.0 + 4.5 * 25.0
    image = sv.render_panel(episode(frame(0.0, x_mm, y_mm, tilt_x=4.0)), DEMO_MAZE, 0.0)
    px_per_mm = view.MAZE_PX / 200.0  # the demo maze is 8 x 25 mm
    centre = (round(view.MARGIN_PX + (x_mm + 100.0) * px_per_mm),
              round(view.HEADER_PX + view.MARGIN_PX + (100.0 - y_mm) * px_per_mm))
    radius_px = max(view.MIN_BALL_RADIUS_PX, round(DEMO_MAZE.ball_diameter_mm / 2 * px_per_mm))

    assert tuple(int(v) for v in image[centre[1], centre[0]]) == view.BALL_COLOUR
    # 4 deg at the 4 deg limit is the full arrow, to the right (+x); a point halfway along it
    on_arrow = (centre[0] + radius_px + view.ARROW_FULL_TILT_PX // 2, centre[1])
    assert tuple(int(v) for v in image[on_arrow[1], on_arrow[0]]) == sv.PANEL_COLOURS["PID"]


# ---------------------------------------------------------------- 4. Episode
def test_the_pid_controller_plays_a_d_t2_case():
    params = json.loads((REPO_ROOT / "auto-controller" / "fixtures" / "D-T2" / "params.json").read_text("utf-8"))
    config = sv.load_train_env_config()
    pid = sv.PIDController(params["pid_settings"], config.max_tilt_deg)

    played = sv.play_episode("PID", "test", pid, DEMO_MAZE, params["first_seed"], config)

    start_row, start_col = 7, 0  # start_cell of shared/mazes/demo.json
    assert DEMO_MAZE.cell_of(played.frames[0].x_mm, played.frames[0].y_mm) == (start_row, start_col)
    times = [f.time_s for f in played.frames]
    assert times == sorted(times) and times[0] == 0.0
    assert played.reached_exit or times[-1] >= config.time_limit_s
    assert all(abs(f.tilt_x_deg) <= config.max_tilt_deg + 1e-6 for f in played.frames)
