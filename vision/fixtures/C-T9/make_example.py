"""Writes the example recording of C-T9 (vision/edit_state lines only), until a real game is recorded.

    python vision/fixtures/C-T9/make_example.py            (from the repository root)

ASSUMPTION (#61): no game has been recorded with the camera yet. The example is 5 min of vision/edit_state, repeated
every second (IF-04), always clear: what a game without a hand on the plate gives.
"""
from __future__ import annotations

import json
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[2]))  # repository root, for `import shared`

from shared import topics as T  # noqa: E402
from shared.interfaces import validate  # noqa: E402

GAME_ID = "20261201-201000"  # game/state game_id format
MAZE_ID = "demo"
START_TIME_S = 1796155800.0  # Unix time of the header
DURATION_S = 302  # a little over 5 min, as a real recording of a 5 min game
REPEAT_S = 1.0  # IF-04: vision/edit_state is repeated every second


def edit_state_line(seq: int, t_s: float) -> dict:
    msg = {"timestamp_s": t_s, "seq": seq, "version": 1, "writer": "vision", "state": "clear", "reason": None,
           "maze_id": MAZE_ID, "game_id": GAME_ID}
    validate(T.VISION_EDIT_STATE, msg)
    return {"t_recv_s": t_s, "topic": T.VISION_EDIT_STATE, "msg": msg}


def main() -> None:
    header = {"type": "header", "format_version": 1, "game_id": GAME_ID, "maze_id": MAZE_ID, "mode": "glove",
              "start_time_s": START_TIME_S, "git_commit": None}
    lines = [header] + [edit_state_line(seq, START_TIME_S + seq * REPEAT_S) for seq in range(int(DURATION_S) + 1)]
    (HERE / "recording.jsonl").write_text("".join(json.dumps(line) + "\n" for line in lines), encoding="utf-8")


if __name__ == "__main__":
    main()
