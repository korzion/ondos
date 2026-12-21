"""The simulated game of C-T6: a ball rolling on the demo plate, and its synthetic camera clip, until a real recorded
game exists. run_test.py uses it to write the synthetic camera clip of C-T6 (write_synthetic_clip).

ASSUMPTION (#58): no real game has been recorded yet. The ball rolls on the demo plate (the maze of maze.json) under a
tilt that changes every few seconds and bounces off the walls; every impact at least LABEL_MIN_HIT_SPEED_MM_S fast is a
hit, in place of the hits a person would label from the video. The same seed always gives the same game.

The recording of the fixture (simulated_game.jsonl and simulated_game_hits.json) was written once from this game with
camera noise, dropped frames and BallTracker's BallFilter; how is in README.md. Its one-time writer was deleted with
the C++ port (#307); vision/cpp/tests/c_t6_simulation.cpp is the C++ version of this file.
"""
from __future__ import annotations

import math
import random
import sys
from dataclasses import dataclass
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[2]))  # repository root, for `import shared` and `import vision`

from shared.mazes import MazeGrid  # noqa: E402

# ASSUMPTION (#242): the impacts written as hits are those at least this fast. It is the starting value of
# wall_hit_min_speed_mm_s, written here so that the expected hits do not follow a change of Vision's default.
LABEL_MIN_HIT_SPEED_MM_S = 30.0
CAMERA_FPS_HZ = 30.0
PHYSICS_STEPS_PER_FRAME = 10
GRAVITY_MM_S2 = 9810.0
ROLLING_FACTOR = 5.0 / 7.0  # a solid ball rolling down a slope accelerates with 5/7 of g sin(tilt)
ROLLING_DRAG_PER_S = 0.4  # share of the speed lost per second while rolling
MAX_TILT_DEG = 3.0
TILT_HOLD_S = (1.5, 4.0)  # the tilt changes after a random time in this range
RESTITUTION = 0.5  # share of the speed towards a wall that the ball keeps after a bounce
REST_SPEED_MM_S = 10.0  # slower than this towards a wall, the ball stays at the wall instead of bouncing
DECIMALS = 3
HALF = 0.5  # a radius is half a diameter; a wall face lies half the wall thickness inside the cell border
MAZE_FILE = HERE / "maze.json"


@dataclass
class Ball:
    x_mm: float
    y_mm: float
    vx_mm_s: float = 0.0
    vy_mm_s: float = 0.0


def _game_frames(rng: random.Random, maze: MazeGrid, min_hit_speed_mm_s: float, duration_s: float):
    """The game frame by frame: (time of the frame, the ball, the hits since the last frame). The ball starts at rest
    in the start cell at time 0; the first frame comes one frame period later."""
    start_x_mm, start_y_mm = maze.cell_centre_mm(*maze.start_cell)
    ball = Ball(start_x_mm, start_y_mm)
    tilt_deg, next_tilt_change_s = (0.0, 0.0), 0.0
    frame_dt_s = 1.0 / CAMERA_FPS_HZ
    for frame in range(1, round(duration_s * CAMERA_FPS_HZ) + 1):
        t_s = frame * frame_dt_s
        if t_s >= next_tilt_change_s:
            tilt_deg = (rng.uniform(-MAX_TILT_DEG, MAX_TILT_DEG), rng.uniform(-MAX_TILT_DEG, MAX_TILT_DEG))
            next_tilt_change_s = t_s + rng.uniform(*TILT_HOLD_S)
        frame_hits = []
        for step in range(PHYSICS_STEPS_PER_FRAME):
            step_t_s = t_s - frame_dt_s + (step + 1) * frame_dt_s / PHYSICS_STEPS_PER_FRAME
            for side, speed_mm_s in _roll(ball, tilt_deg, frame_dt_s / PHYSICS_STEPS_PER_FRAME, maze):
                if speed_mm_s >= min_hit_speed_mm_s:
                    frame_hits.append({"t_s": round(step_t_s, DECIMALS), "wall_side": side})
        yield t_s, ball, frame_hits


def _roll(ball: Ball, tilt_deg: tuple[float, float], dt_s: float, maze: MazeGrid) -> list[tuple[str, float]]:
    """One physics step; returns the (wall side, speed towards it) of every bounce in it."""
    for axis, tilt in zip("xy", tilt_deg):
        speed = getattr(ball, f"v{axis}_mm_s")
        speed += ROLLING_FACTOR * GRAVITY_MM_S2 * math.sin(math.radians(tilt)) * dt_s
        speed *= 1.0 - ROLLING_DRAG_PER_S * dt_s
        setattr(ball, f"v{axis}_mm_s", speed)
    ball.x_mm += ball.vx_mm_s * dt_s
    ball.y_mm += ball.vy_mm_s * dt_s
    return _bounce(ball, maze)


def _bounce(ball: Ball, maze: MazeGrid) -> list[tuple[str, float]]:
    """Keeps the ball inside the outer walls (the only walls of the simulated plate)."""
    radius_mm = HALF * maze.ball_diameter_mm
    low_x = maze.origin_x_mm + HALF * maze.wall_thickness_mm + radius_mm
    low_y = maze.origin_y_mm + HALF * maze.wall_thickness_mm + radius_mm
    high_x = maze.origin_x_mm + maze.cols * maze.cell_size_mm - HALF * maze.wall_thickness_mm - radius_mm
    high_y = maze.origin_y_mm + maze.rows * maze.cell_size_mm - HALF * maze.wall_thickness_mm - radius_mm
    bounces = []
    for axis, low, high, low_side, high_side in (("x", low_x, high_x, "w", "e"), ("y", low_y, high_y, "s", "n")):
        position, speed = getattr(ball, f"{axis}_mm"), getattr(ball, f"v{axis}_mm_s")
        if position > high and speed > 0:
            bounces.append((high_side, speed))
            position, speed = high, _speed_after_bounce(speed)
        elif position < low and speed < 0:
            bounces.append((low_side, -speed))
            position, speed = low, _speed_after_bounce(speed)
        setattr(ball, f"{axis}_mm", min(max(position, low), high))
        setattr(ball, f"v{axis}_mm_s", speed)
    return bounces


def _speed_after_bounce(speed_mm_s: float) -> float:
    return 0.0 if abs(speed_mm_s) < REST_SPEED_MM_S else -RESTITUTION * speed_mm_s


# ASSUMPTION (#242): until a game is recorded with the camera, C-T6 also plays a synthetic clip through VisionNode.
# It is the simulated game above, drawn as camera frames (the plate of maze.json, its markers and the ball) with
# camera noise. The plate is still and level for still_s at the start, so that Vision can calibrate and read the
# maze, then the game starts. The hits are the impacts of the simulation, as in the recording.
def write_synthetic_clip(clip_dir: Path, synthetic: dict, config) -> tuple[MazeGrid, list[dict]]:
    """Writes the clip folder (as `python -m vision --record` does) with the plate and camera of config (a
    VisionConfig) and returns its maze and its hits; the t_s of a hit is counted from the first frame."""
    from vision.board_calibrator import BoardCalibrator
    from vision.tests.camera_frames import Lighting, apply_lighting, camera_frame, outline_mm, polygon_mask
    from vision.tests.clip_helpers import write_clip
    from vision.tests.maze_layouts import BALL_HSV, bgr_of

    rng = random.Random(synthetic["seed"])
    maze = MazeGrid.load(str(MAZE_FILE))
    plate = camera_frame(maze, config)  # the frame without the ball; the ball is drawn on a copy of it
    _, camera_height_mm = BoardCalibrator(config).calibrate(plate)
    # The ball centre is half a diameter above the plate, so a camera above the board centre sees it further out
    # (BallTracker corrects this); the frames draw it where the camera sees it.
    seen_further_out = camera_height_mm / (camera_height_mm - HALF * maze.ball_diameter_mm)
    ball_bgr = bgr_of(BALL_HSV)
    ball_radius_mm = HALF * maze.ball_diameter_mm  # the size Vision expects (maze.json, variables.json)
    still_frames = round(synthetic["still_s"] * CAMERA_FPS_HZ)
    start_mm = maze.cell_centre_mm(*maze.start_cell)
    positions_mm, hits = [start_mm] * still_frames, []
    start_of_game_s = (still_frames - 1) / CAMERA_FPS_HZ  # the game's time 0 is the last still frame
    for _, ball, frame_hits in _game_frames(rng, maze, LABEL_MIN_HIT_SPEED_MM_S, synthetic["game_s"]):
        positions_mm.append((ball.x_mm, ball.y_mm))
        hits += [{**hit, "t_s": round(start_of_game_s + hit["t_s"], DECIMALS)} for hit in frame_hits]
    frames = []
    for frame_index, ball_mm in enumerate(positions_mm):
        frame = plate.copy()
        seen_mm = (ball_mm[0] * seen_further_out, ball_mm[1] * seen_further_out)
        ball = polygon_mask([outline_mm(seen_mm, ball_radius_mm, ball_radius_mm)], config, frame.shape)
        frame[ball > 0] = ball_bgr
        frames.append(apply_lighting(frame, Lighting(noise_sigma=synthetic["noise_sigma"],
                                                     seed=synthetic["seed"] + frame_index)))
    write_clip(clip_dir, frames, CAMERA_FPS_HZ)
    return maze, hits

