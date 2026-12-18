# Golden data of the RecordingReader comparison test

Used by `recording_reader_comparison_test.cpp` (issue #319). The data was generated once from the Python `RecordingReader` (`auto-controller/ai/recording_reader.py`) on `main` (commit with PR #363 merged, so `target_cell` is present on `vision/maze`, `plan/distance_map`, and `plan/route`) and kept here without committing a one-off generator script (PORTING.md, section 17, Cut list, item 2).

## `recording_reader_golden.json`

| Key | Input | What it verifies |
| --- | --- | --- |
| `d_t6_fixture` | `auto-controller/fixtures/D-T6/recording_maze_change.jsonl` | Maze change, paused states, `replay`, `ball_not_visible`, `maze_mismatch`, `invalid_route`, `stale_route`, `route_mismatch`, `stale_platform_state`, `prev_command`, `imitation_rows`. |
| `synthetic_cases.cut_last_line_and_bad_lines` | Embedded JSONL with truncated final line, non-JSON line, malformed `recording_line` objects, invalid `vision/ball` payload | Bad/cut body lines increment `excluded.invalid_message` without discarding valid rows. |
| `synthetic_cases.missing_and_stale_context` | Embedded JSONL missing each prerequisite in turn, `is_e_stop`, then `game/state` older than `GAME_STATE_MAX_AGE_MS` | `missing_game_state`, `missing_maze`, `missing_distance_map`, `missing_route`, `missing_platform_state`, `platform_fault_or_estop`, `stale_game_state`. |
| `synthetic_cases.out_of_order_and_nearest_route` | Embedded JSONL with future lines placed earlier in file order, two `plan/route` candidates for one `ball_seq`, reordered `control/target_tilt` | `t_recv_s` sorting without future leakage, nearest `route` selection, `cmd.ball_seq < ball_seq` guard. |
| `synthetic_cases.episode_resets_and_imitation_filter` | Embedded JSONL mixing `source` (`simple`, `none`, `glove`, `ai`), `replay`, dropped ball, `no_path`, and stale `platform/state` | Episode reset boundaries, stale marking, and `imitation_rows()` filtering. |

`invalid_ball` and `invalid_platform_state` (non-finite float guards) remain `0` here because standard RFC-8259 JSON fixtures cannot carry `NaN` or `Infinity`. `target_mismatch` (D-R6) is tested directly in `recording_reader_test.cpp` because Python `RecordingReader` did not yet split by `target_cell`.
