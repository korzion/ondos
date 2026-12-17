"""Unit tests for RecordingReader episode boundary resets (Issue #66, IF-09)."""
from __future__ import annotations

import json
import sys
import tempfile
from pathlib import Path

MODULE_DIR = Path(__file__).resolve().parents[2]
REPO_ROOT = MODULE_DIR.parent
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))
if str(MODULE_DIR) not in sys.path:
    sys.path.insert(0, str(MODULE_DIR))

from ai.recording_reader import RecordingReader, TrainingRow  # noqa: E402
from shared import topics as T  # noqa: E402

BASE_T_S = 1764849600.0
STEP_S = 0.02
ROUTE_DELAY_S = 0.001
CMD_DELAY_S = 0.005
GAME_ID = "20261204-140500"
MAZE_ID = "demo"
STALE_PLATFORM_OFFSET_S = (T.CONTROLLER_INPUT_MAX_AGE_MS / 1000.0) + 0.05


def _line(t_s: float, topic: str, msg: dict) -> str:
    return json.dumps({"t_recv_s": t_s, "topic": topic, "msg": msg})


def _context_lines(t_s: float) -> list[str]:
    maze = {
        "timestamp_s": t_s, "seq": 1, "version": 1, "writer": "vision",
        "maze_id": MAZE_ID, "source": "file_checked", "cell_size_mm": 40.0,
        "rows": 2, "cols": 2, "origin_x_mm": -40.0, "origin_y_mm": -40.0,
        "walls": [[14, 14], [9, 3]], "wall_thickness_mm": 4.0, "wall_height_mm": 10.0,
        "start_cell": {"row": 0, "col": 0}, "exit_cell": {"row": 0, "col": 1},
        "exit_x_mm": 20.0, "exit_y_mm": -20.0, "exit_radius_mm": 8.0, "ball_diameter_mm": 12.0,
        "target_cell": None,
    }
    dmap = {
        "timestamp_s": t_s, "seq": 1, "version": 1, "writer": "vision",
        "maze_id": MAZE_ID, "rows": 2, "cols": 2, "steps": [[3, 0], [2, 1]],
        "target_cell": None,
    }
    game = {
        "timestamp_s": t_s, "seq": 1, "version": 1, "writer": "game_manager",
        "state": "playing", "mode": "simple", "game_id": GAME_ID, "maze_id": MAZE_ID,
        "elapsed_s": 0.1, "cell": {"row": 0, "col": 0},
        "distance_to_exit_cells": 3, "progress_pct": 0.0, "result": "none",
    }
    return [
        json.dumps({
            "type": "header", "format_version": 1, "game_id": GAME_ID,
            "maze_id": MAZE_ID, "mode": "simple", "start_time_s": t_s, "git_commit": None,
        }),
        _line(t_s, T.VISION_MAZE, maze),
        _line(t_s, T.PLAN_DISTANCE_MAP, dmap),
        _line(t_s, T.GAME_STATE, game),
    ]


def _platform_line(t_s: float, seq: int) -> str:
    return _line(t_s, T.PLATFORM_STATE, {
        "timestamp_s": t_s, "seq": seq, "version": 1, "writer": "bridge",
        "tilt_x_deg": 1.0, "tilt_y_deg": -1.0,
        "applied_tilt_x_deg": 1.0, "applied_tilt_y_deg": -1.0,
        "source": "simple", "mode": "simple", "mode_button_presses": 0,
        "is_e_stop": False, "is_laptop_connected": True, "is_glove_connected": False,
        "fault": "none",
    })


def _ball_and_route_lines(
    t_s: float, seq: int, *, visible: bool = True, route_status: str = "valid"
) -> list[str]:
    ball = {
        "timestamp_s": t_s, "seq": seq, "version": 1, "writer": "vision",
        "x_mm": -18.0, "y_mm": -15.0, "vx_mm_s": 2.0, "vy_mm_s": 0.0,
        "is_visible": visible, "is_predicted": False, "is_on_exit": False,
        "frame_age_ms": 15.0,
        "meas_x_mm": -18.0 if visible else None,
        "meas_y_mm": -15.0 if visible else None,
    }
    route = {
        "timestamp_s": t_s, "seq": seq, "version": 1, "writer": "vision",
        "maze_id": MAZE_ID, "target_cell": None, "ball_seq": seq, "status": route_status,
        "ball_cell": {"row": 0, "col": 0},
        "target_points_mm": [[-20.0, 20.0]] if route_status == "valid" else [],
        "distance_to_exit_cells": 3 if route_status == "valid" else None,
    }
    return [_line(t_s, T.VISION_BALL, ball), _line(t_s + ROUTE_DELAY_S, T.PLAN_ROUTE, route)]


def _command_line(t_s: float, ball_seq: int, tilt_x: float, tilt_y: float) -> str:
    return _line(t_s, T.CONTROL_TARGET_TILT, {
        "timestamp_s": t_s, "seq": ball_seq, "version": 1, "writer": "auto_controller",
        "target_tilt_x_deg": tilt_x, "target_tilt_y_deg": tilt_y,
        "ball_seq": ball_seq, "maze_id": MAZE_ID,
    })


def _load_rows(lines: list[str]) -> list[TrainingRow]:
    with tempfile.TemporaryDirectory() as tmp_dir:
        rec_path = Path(tmp_dir) / "rec.jsonl"
        rec_path.write_text("\n".join(lines) + "\n", encoding="utf-8")
        return RecordingReader().training_rows(rec_path)


def test_dropped_ball_resets_episode_and_clears_prev_command() -> None:
    t0 = BASE_T_S
    lines = _context_lines(t0)
    lines += [_platform_line(t0 + STEP_S, 1)] + _ball_and_route_lines(t0 + STEP_S, 1)
    lines.append(_command_line(t0 + STEP_S + CMD_DELAY_S, 1, 2.5, -1.5))
    lines += [_platform_line(t0 + 2 * STEP_S, 2)] + _ball_and_route_lines(t0 + 2 * STEP_S, 2, visible=False)
    lines += [_platform_line(t0 + 3 * STEP_S, 3)] + _ball_and_route_lines(t0 + 3 * STEP_S, 3)

    rows = _load_rows(lines)
    assert [r.ball_seq for r in rows] == [1, 3]
    assert rows[0].is_episode_start is True
    assert rows[1].is_episode_start is True
    assert rows[1].prev_command_x_deg is None and rows[1].prev_command_y_deg is None


def test_no_path_and_stale_platform_reset_episode() -> None:
    t0 = BASE_T_S
    lines = _context_lines(t0)
    lines += [_platform_line(t0 + STEP_S, 1)] + _ball_and_route_lines(t0 + STEP_S, 1)
    lines.append(_command_line(t0 + STEP_S + CMD_DELAY_S, 1, 1.5, 0.5))
    lines += [_platform_line(t0 + 2 * STEP_S, 2)] + _ball_and_route_lines(t0 + 2 * STEP_S, 2, route_status="no_path")
    lines += [_platform_line(t0 + 3 * STEP_S, 3)] + _ball_and_route_lines(t0 + 3 * STEP_S, 3)
    lines.append(_command_line(t0 + 3 * STEP_S + CMD_DELAY_S, 3, -2.0, 3.0))
    t_stale = t0 + 3 * STEP_S + STALE_PLATFORM_OFFSET_S
    lines += _ball_and_route_lines(t_stale, 4)
    lines += [_platform_line(t_stale + STEP_S, 5)] + _ball_and_route_lines(t_stale + STEP_S, 5)

    rows = _load_rows(lines)
    assert [r.ball_seq for r in rows] == [1, 3, 5]
    for row in rows:
        assert row.is_episode_start is True
        assert row.prev_command_x_deg is None and row.prev_command_y_deg is None


def test_consecutive_kept_rows_preserve_episode_and_prev_command() -> None:
    t0 = BASE_T_S
    lines = _context_lines(t0)
    lines += [_platform_line(t0 + STEP_S, 1)] + _ball_and_route_lines(t0 + STEP_S, 1)
    lines.append(_command_line(t0 + STEP_S + CMD_DELAY_S, 1, 2.5, -1.5))
    lines += [_platform_line(t0 + 2 * STEP_S, 2)] + _ball_and_route_lines(t0 + 2 * STEP_S, 2)

    rows = _load_rows(lines)
    assert [r.ball_seq for r in rows] == [1, 2]
    assert rows[0].is_episode_start is True
    assert rows[1].is_episode_start is False
    assert (rows[1].prev_command_x_deg, rows[1].prev_command_y_deg) == (2.5, -1.5)


if __name__ == "__main__":
    tests = [
        test_dropped_ball_resets_episode_and_clears_prev_command,
        test_no_path_and_stale_platform_reset_episode,
        test_consecutive_kept_rows_preserve_episode_and_prev_command,
    ]
    for fn in tests:
        fn()
        print(f"  PASS  {fn.__name__}")
    print(f"RecordingReader unit tests: PASS ({len(tests)}/{len(tests)})")
