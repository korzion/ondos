"""Writes the simulated game of C-T6: a recording (IF-09) and its wall hits, until a real recorded game exists.
run_test.py also uses it to write the synthetic camera clip of C-T6 (write_synthetic_clip).

    python vision/fixtures/C-T6/simulate_game.py            (from the repository root)

ASSUMPTION (#58): no real game has been recorded yet. This script rolls a ball on the demo plate (the maze of
maze.json) under a tilt that changes every few seconds, bounces it off the walls, measures it with camera noise and
dropped frames, and filters the measurement with the BallFilter of BallTracker, so the vision/ball lines look like
the ones VisionNode publishes. Every impact at least LABEL_MIN_HIT_SPEED_MM_S fast is written to the hits file, in
place of the hits a person would label from the video. The same seed always gives the same files.
"""
from __future__ import annotations

import json
import math
import random
import sys
from dataclasses import dataclass
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[2]))  # repository root, for `import shared` and `import vision`

from shared import topics as T  # noqa: E402
from shared.ball_filter import BallFilter  # noqa: E402
from shared.interfaces import validate  # noqa: E402
from shared.mazes import MazeGrid  # noqa: E402
from vision.vision_variables import VisionVariables  # noqa: E402

SEED = 58
# ASSUMPTION (#242): the impacts written as hits are those at least this fast. It is the starting value of
# wall_hit_min_speed_mm_s, written here so that the expected hits do not follow a change of Vision's default.
LABEL_MIN_HIT_SPEED_MM_S = 30.0
GAME_ID = "2026-11-30_10-00-00"  # game/state game_id format
START_TIME_S = 1796025600.0  # Unix time of the header; the recording is shifted to it
DURATION_S = 60.0
CAMERA_FPS_HZ = 30.0
PHYSICS_STEPS_PER_FRAME = 10
GRAVITY_MM_S2 = 9810.0
ROLLING_FACTOR = 5.0 / 7.0  # a solid ball rolling down a slope accelerates with 5/7 of g sin(tilt)
ROLLING_DRAG_PER_S = 0.4  # share of the speed lost per second while rolling
MAX_TILT_DEG = 3.0
TILT_HOLD_S = (1.5, 4.0)  # the tilt changes after a random time in this range
RESTITUTION = 0.5  # share of the speed towards a wall that the ball keeps after a bounce
REST_SPEED_MM_S = 10.0  # slower than this towards a wall, the ball stays at the wall instead of bouncing
MEAS_NOISE_MM = 0.5  # camera noise of the measured centre (one standard deviation)
DROPPED_FRAME_SHARE = 0.02  # share of frames in which the ball is not detected
VISION_DELAY_S = 0.02  # frame to vision/ball
RECORDER_DELAY_S = 0.002  # vision/ball to the Recorder
DECIMALS = 3
HALF = 0.5  # a radius is half a diameter; a wall face lies half the wall thickness inside the cell border
MS_PER_S = 1000.0
MAZE_FILE = HERE / "maze.json"
RECORDING_FILE = HERE / "simulated_game.jsonl"
HITS_FILE = HERE / "simulated_game_hits.json"
ROUNDED_FIELDS = ("x_mm", "y_mm", "vx_mm_s", "vy_mm_s", "meas_x_mm", "meas_y_mm")


@dataclass
class Ball:
    x_mm: float
    y_mm: float
    vx_mm_s: float = 0.0
    vy_mm_s: float = 0.0


class Envelopes:
    """IF-03 envelope of each message: seq per topic, the topic version and the writer."""

    def __init__(self) -> None:
        self._seq: dict[str, int] = {}

    def wrap(self, topic: str, fields: dict, timestamp_s: float, writer: str) -> dict:
        seq = self._seq.get(topic, 0)
        self._seq[topic] = seq + 1
        msg = {"timestamp_s": round(timestamp_s, DECIMALS + 3), "seq": seq,
               "version": T.topic_info(topic)["version"], "writer": writer, **fields}
        validate(topic, msg)
        return msg


def main() -> None:
    rng = random.Random(SEED)
    maze = MazeGrid.load(str(MAZE_FILE))
    variables = VisionVariables.load()
    ball_filter = BallFilter(variables.get("filter_noise"), variables.get("lost_timeout_ms"))
    envelopes = Envelopes()
    lines = [_line(0.0, T.VISION_MAZE, envelopes.wrap(T.VISION_MAZE, _maze_fields(), START_TIME_S, "vision"))]
    hits = []
    for t_s, ball, frame_hits in _game_frames(rng, maze, LABEL_MIN_HIT_SPEED_MM_S, DURATION_S):
        hits += frame_hits
        lines.append(_ball_line(ball, t_s, rng, ball_filter, envelopes))
    _write(lines, hits, maze)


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


def _ball_line(ball: Ball, t_s: float, rng: random.Random, ball_filter: BallFilter, envelopes: Envelopes) -> dict:
    """The vision/ball message of one camera frame, as the Recorder writes it."""
    is_detected = rng.random() >= DROPPED_FRAME_SHARE
    meas_x_mm = ball.x_mm + rng.gauss(0.0, MEAS_NOISE_MM) if is_detected else None
    meas_y_mm = ball.y_mm + rng.gauss(0.0, MEAS_NOISE_MM) if is_detected else None
    estimate = ball_filter.update(meas_x_mm, meas_y_mm, t_s)
    fields = {
        "x_mm": estimate.x_mm, "y_mm": estimate.y_mm, "vx_mm_s": estimate.vx_mm_s, "vy_mm_s": estimate.vy_mm_s,
        "is_visible": estimate.is_visible, "is_predicted": estimate.is_predicted, "is_on_exit": False,
        "frame_age_ms": VISION_DELAY_S * MS_PER_S, "meas_x_mm": meas_x_mm, "meas_y_mm": meas_y_mm,
    }
    fields = {key: round(value, DECIMALS) if key in ROUNDED_FIELDS and value is not None else value
              for key, value in fields.items()}
    published_s = START_TIME_S + t_s + VISION_DELAY_S
    msg = envelopes.wrap(T.VISION_BALL, fields, published_s, "vision")
    return _line(t_s + VISION_DELAY_S + RECORDER_DELAY_S, T.VISION_BALL, msg)


def _line(t_s: float, topic: str, msg: dict) -> dict:
    return {"t_recv_s": round(START_TIME_S + t_s, DECIMALS + 3), "topic": topic, "msg": msg}


def _maze_fields() -> dict:
    """vision/maze of the simulated game: the maze file, read from a file (IF-04 source)."""
    fields = json.loads(MAZE_FILE.read_text(encoding="utf-8"))
    return {**fields, "source": "file"}


def _write(lines: list[dict], hits: list[dict], maze: MazeGrid) -> None:
    header = {"type": "header", "format_version": 1, "game_id": GAME_ID, "maze_id": maze.maze_id,
              "mode": "glove", "start_time_s": START_TIME_S, "git_commit": None}
    with RECORDING_FILE.open("w", encoding="utf-8", newline="\n") as file:
        for line in [header, *lines]:
            file.write(json.dumps(line, separators=(",", ":")) + "\n")
    labels = {"recording": RECORDING_FILE.name,
              "labelled_by": "simulate_game.py (simulated impacts, not labelled by hand)", "hits": hits}
    HITS_FILE.write_text(json.dumps(labels, indent=2) + "\n", encoding="utf-8", newline="\n")
    print(f"{RECORDING_FILE.name}: {len(lines)} messages, {DURATION_S:g} s; {HITS_FILE.name}: {len(hits)} hits")


# ASSUMPTION (#242): until a game is recorded with the camera, C-T6 also plays a synthetic clip through VisionNode.
# It is the simulated game above, drawn as camera frames (the plate of maze.json, its markers and the ball) with
# camera noise. The plate is still and level for still_s at the start, so that Vision can calibrate and read the
# maze, then the game starts. The hits are the impacts of the simulation, as in the recording.
def write_synthetic_clip(clip_dir: Path, synthetic: dict) -> tuple[MazeGrid, list[dict]]:
    """Writes the clip folder (as `python -m vision --record` does) and returns its maze and its hits; the t_s of a
    hit is counted from the first frame."""
    from vision.board_calibrator import BoardCalibrator
    from vision.tests.camera_frames import Lighting, apply_lighting, camera_frame, outline_mm, polygon_mask
    from vision.tests.clip_helpers import write_clip
    from vision.tests.maze_layouts import BALL_HSV, bgr_of
    from vision.vision_config import load_vision_config

    rng = random.Random(synthetic["seed"])
    maze = MazeGrid.load(str(MAZE_FILE))
    config = load_vision_config()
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


if __name__ == "__main__":
    main()
