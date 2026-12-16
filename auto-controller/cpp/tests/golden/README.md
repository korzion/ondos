# RecordingReader Golden Comparison Data

Generated from Python `auto-controller/ai/recording_reader.py` (`RecordingReader`) for
`auto-controller/cpp/tests/recording_reader_comparison_test.cpp` (Issue #319 / PORTING.md section 10).

- `recording_reader_golden.json`: outputs for `auto-controller/fixtures/D-T6/recording_maze_change.jsonl` and three synthetic edge-case recordings (episode reset on dropped ball, `prev_command` ordering guard + replay filter, stale platform / e-stop / `source=none` imitation filter / stale route).
