"""Writes the example recording of C-T2 (vision/ball lines only), until a real game is recorded.

    python vision/fixtures/C-T2/make_example.py            (from the repository root)

ASSUMPTION (#54): no game has been recorded with the camera yet. The example is 60 s of vision/ball at 30 per second
with frame_age_ms between 12 and 30 ms; the same seed always gives the same file.
"""
from __future__ import annotations

import json
import random
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[2]))  # repository root, for `import shared`

from shared import topics as T  # noqa: E402
from shared.interfaces import validate  # noqa: E402

SEED = 54
GAME_ID = "20261201-200000"  # game/state game_id format
START_TIME_S = 1796155200.0  # Unix time of the header
DURATION_S = 60.0
FRAME_RATE_HZ = 30.0
FRAME_AGE_MS = (12.0, 30.0)  # range of the example frame ages
BALL_STEP_MM = 0.5  # the ball wanders this much per frame


def ball_line(seq: int, t_s: float, x_mm: float, y_mm: float, age_ms: float) -> dict:
    msg = {"timestamp_s": t_s, "seq": seq, "version": 1, "writer": "vision", "x_mm": x_mm, "y_mm": y_mm,
           "vx_mm_s": 0.0, "vy_mm_s": 0.0, "is_visible": True, "is_predicted": False, "is_on_exit": False,
           "frame_age_ms": age_ms, "meas_x_mm": x_mm, "meas_y_mm": y_mm}
    validate(T.VISION_BALL, msg)
    return {"t_recv_s": t_s, "topic": T.VISION_BALL, "msg": msg}


def main() -> None:
    rng = random.Random(SEED)
    header = {"type": "header", "format_version": 1, "game_id": GAME_ID, "maze_id": "demo", "mode": "glove",
              "start_time_s": START_TIME_S, "git_commit": None}
    lines, x_mm, y_mm = [header], 0.0, 0.0
    for seq in range(int(DURATION_S * FRAME_RATE_HZ) + 1):
        x_mm += rng.uniform(-BALL_STEP_MM, BALL_STEP_MM)
        y_mm += rng.uniform(-BALL_STEP_MM, BALL_STEP_MM)
        t_s = round(START_TIME_S + seq / FRAME_RATE_HZ, 4)
        lines.append(ball_line(seq, t_s, round(x_mm, 2), round(y_mm, 2), round(rng.uniform(*FRAME_AGE_MS), 1)))
    (HERE / "recording.jsonl").write_text("".join(json.dumps(line) + "\n" for line in lines), encoding="utf-8")


if __name__ == "__main__":
    main()
