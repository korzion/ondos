"""Writes the simulated game of C-T6: a recording (IF-09) and its wall hits, until a real recorded game exists.

    python vision/fixtures/C-T6/simulate_game.py            (from the repository root)

ASSUMPTION (#58): no real game has been recorded yet. This script rolls a ball on the demo plate (the maze of
maze.json) under a tilt that changes every few seconds, bounces it off the walls, measures it with camera noise and
dropped frames, and filters the measurement with the BallFilter of BallTracker, so the vision/ball lines look like
the ones VisionNode publishes. Every impact faster than wall_hit_min_speed_mm_s is written to the hits file, in place
of the hits a person would label from the video. The same seed always gives the same files.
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
    min_hit_speed_mm_s = variables.get("wall_hit_min_speed_mm_s")
    envelopes = Envelopes()
    start_x_mm, start_y_mm = maze.cell_centre_mm(*maze.start_cell)
    ball = Ball(start_x_mm, start_y_mm)
    lines = [_line(0.0, T.VISION_MAZE, envelopes.wrap(T.VISION_MAZE, _maze_fields(), START_TIME_S, "vision"))]
    hits = []
    tilt_deg, next_tilt_change_s = (0.0, 0.0), 0.0
    frame_dt_s = 1.0 / CAMERA_FPS_HZ
    for frame in range(1, round(DURATION_S * CAMERA_FPS_HZ) + 1):
        t_s = frame * frame_dt_s
        if t_s >= next_tilt_change_s:
            tilt_deg = (rng.uniform(-MAX_TILT_DEG, MAX_TILT_DEG), rng.uniform(-MAX_TILT_DEG, MAX_TILT_DEG))
            next_tilt_change_s = t_s + rng.uniform(*TILT_HOLD_S)
        for step in range(PHYSICS_STEPS_PER_FRAME):
            step_t_s = t_s - frame_dt_s + (step + 1) * frame_dt_s / PHYSICS_STEPS_PER_FRAME
            for side, speed_mm_s in _roll(ball, tilt_deg, frame_dt_s / PHYSICS_STEPS_PER_FRAME, maze):
                if speed_mm_s >= min_hit_speed_mm_s:
                    hits.append({"t_s": round(step_t_s, DECIMALS), "wall_side": side})
        lines.append(_ball_line(ball, t_s, rng, ball_filter, envelopes))
    _write(lines, hits, maze)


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


if __name__ == "__main__":
    main()
