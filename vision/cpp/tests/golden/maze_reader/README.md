# Golden data of MazeReader and MazeScanPath

Used by `tests/maze_reader_comparison_test.cpp` (issue #302). Made once with the Python `MazeReader` (`vision/maze_reader.py`) and `MazeScanPath` (`vision/maze_scan_path.py`), and kept with the way it was made (PORTING.md, section 17, Cut list, item 2: a generator that only produced data once is deleted, its data stays).

## Files

The images are the inputs: both sides read the same PNG files (600 x 600, the scan size of MazeReader: 2 px per mm over the 300 mm plate). They are given to a stub calibrator that hands them back as the rectified image.

| Files | Made by Python with |
| --- | --- |
| `maze-1.png` … `maze-6.png` | `maze_layouts.scene(maze)` of the six team mazes |
| `maze-N-parallax-400.png`, `maze-N-parallax-250.png` | `scene(maze, camera_height_mm=400 or 250)`: only the wall tops, shifted outward |
| `maze-2-ball-on-edge.png`, `maze-2-ball-on-edge-past-zero.png` | `scene(maze-2, ball_mm=<the first open E edge>)` with `BALL_HSV` and `BALL_HSV_PAST_ZERO` |
| `maze-1-ball-on-exit.png` | `scene(maze-1, ball_mm=<the exit centre>)` |
| `maze-1-exit-missing.png` | `scene(maze-1, exit_side_mm=2)` |
| `maze-1-exit-outside.png` | `scene(maze-1, exit_mm=(125, 0))`: on the plate, outside the grid |
| `maze-1-moved.png`, `maze-3-moved.png` | `scene()` of the maze with the E wall of cell (3, 3) switched |
| `camera-maze-4.png` | `camera_frames.camera_frame(maze-4, synthetic plate)`, rectified by `BoardCalibrator.rectify(frame, (600, 600))` |
| `camera-maze-5-pose-light.png` | the same with `CameraPose(12, -8, 3°, 0.0004 /mm, 1.3 px/mm)` and `Lighting(gain 0.8, offset 10, blur 1.2 px)` |
| `camera-maze-6-ball.png` | the same with `CameraPose(rotation -2°)`, `Lighting(blur 0.8 px)` and the ball at (0, 0) |
| `python_maze_reader_golden.json` | The steps and what Python gave, see below |

`python_maze_reader_golden.json` has:

- `mazes`: the six mazes of `maze_layouts.all_mazes()`, the maze files of the scenarios and of `match`.
- `reader_cases` (85): every image with the stub calibrator at camera height none, 400 and 250 mm, and `maze-1` also without markers. Each case has the `ball_diameter_mm` variable (12.5 for `maze-2`, else the default), the scanned maze (all its fields) or null, `last_failure_reason`, and the `maze_id` that `match` found among the six mazes.
- `scan_path_scenarios` (3): the maze files in the folder, whether the plate is level, the steps (`start`, `cancel`, `feed <image>`) on one `MazeScanPath`, the outcome of each step (maze, source, maze_match, reason, differing walls) and `is_running` at the end. The clock is fixed at the local time `clock_local_time` (2026-12-04 14:05:00), so the scan ids are `scan-20261204-140500`, `-2`, `-3` in any time zone.

How it was made: a Python script (OpenCV 4.14.0 from pip, the version of `vcpkg.json`) drew the images with `vision.tests.maze_layouts` and `vision.tests.camera_frames`, wrote them with `cv2.imwrite` and read them back, ran `MazeReader(GRID, VisionVariables.load(), StubCalibrator(...))` and `MazeScanPath` (the maze files saved with `MazeGrid.save` into a temporary folder, `clock` returning `time.mktime` of the local time) on them, and wrote the results with `json.dumps(..., indent=1)`. A noisy scene was left out: its PNG is 0.7 MB. The blurred camera frames give the threshold uneven grey levels instead.

## Tolerance

None for the walls, cells, reasons, ids and outcomes. The exit centre comes from the image moments of the same pixels and must be equal to 1e-9 mm.
