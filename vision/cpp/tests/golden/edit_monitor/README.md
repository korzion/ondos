# Golden data of EditMonitor and EditStateFlow

Used by `tests/edit_monitor_comparison_test.cpp` (issue #305). Made once with the Python `EditMonitor` (`vision/edit_monitor.py`, which runs `EditDetector` and `EditStateFlow`) and kept with the way it was made (PORTING.md, section 17, Cut list, item 2: a generator that only produced data once is deleted, its data stays).

## Files

- `python_edit_monitor_golden.json`: two scenarios, the fake plate (200 × 200 mm) and the camera frames of the synthetic plate (300 × 300 mm). The frames and the mazes are those of `../edit_detector/` (see its README).

Each scenario has the variables at the start (the defaults of `VisionVariables`), what the monitor published at start (`first_published`) and its steps:

| Step | What it does |
| --- | --- |
| `submit` | hand over a frame (`frame`, `markers`, `ball`; no frame and 0 markers when the markers are not seen) and run one round of the thread (`process_pending`) |
| `process` | one round of the thread without a frame (the 1 Hz repeat) |
| `clock` | advance the fake clock (it starts at 100 s) |
| `set_maze` | the maze of the last valid scan |
| `manual` | read_maze (`begin_manual_scan`) |
| `succeeded` | the end of the running scan with a valid maze (`maze`, its `maze_id`, `has_path`) |
| `failed` | the end of the running scan without a maze (`reason`, or none) |
| `variables` | a change of the variables, used from the next frame on |

After each step it has the fields published during the step (`state`, `maze_id`, `reason`) and how often, so far, a scan was requested, a scan cancelled and the routes stopped. The steps cover a hand and its rescan, the 1 Hz repeat, a hand during an automatic scan (cancel and the late end of the scan), a failed scan and no retry, read_maze with a hand and without a path, the exit of the maze, hidden markers, a failure without a reason, and detection switched off and on.

How it was made: a Python script built the `EditMonitor` with `VisionVariables.load()`, a fake clock and functions that record what they get, published the first state as `start()` does (without starting the thread), ran the steps (the end of a scan as a `ScanOutcome` with the loaded maze or with the reason) and wrote the results with `json.dumps(..., indent=1)`.
