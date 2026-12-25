# Golden data of VisionNode

Used by `tests/vision_node_comparison_test.cpp` (issue #300). Made once with the Python `VisionNode` (`vision/vision_node.py`), and kept with the way it was made (PORTING.md, section 17, Cut list, item 2: a generator that only produced data once is deleted, its data stays).

## The file

`python_vision_node_golden.json` has:

- `start_s`: the clock at the start, 1797256800 (`fakes::kStartTimeS` of shared/cpp), and `arrival_delay_ms` (20): each frame arrives this long before Vision gets it.
- `mazes`: `maze-1` of `maze_layouts.all_mazes()` and `moved`, maze-1 with the E wall of cell (3, 3) switched.
- `steps` (63): 60 frames, one every 33 ms (`t_ms`, the maze, the ball centre in mm or null, and two checksums of the frame), and three `read_maze` commands half a frame before the next frame:
  1. maze-1, with the ball rolling slowly in cell (3, 3); the first read_maze gives `maze-1` (`file_checked`);
  2. 9 frames without the ball (predicted, then not visible), then the ball back in cell (3, 2);
  3. the `moved` maze and the second read_maze: a scan id (`scan`);
  4. the ball onto the exit marker (`is_on_exit`, two wall hits from the jump);
  5. the third read_maze with the ball on the exit: `exit_hidden`, so the routes stop and the ball is no longer on the exit.
- `published`: what Python published on `vision/ball` (60), `plan/route` (51), `vision/maze` (2), `plan/distance_map` (2) and `vision/event` (2), with their envelopes.

The frames are not stored: both sides draw them with `camera_frames.camera_frame(maze, synthetic plate, default pose and light, ball)`. The test first checks that its frame has the checksums of the Python one: the sum of all bytes, and the sum of each byte times its index modulo 1009.

How it was made: a Python script (OpenCV 4.14.0 from pip, the version of `vcpkg.json`) built `VisionNode(VisionVariables.load(), grabber=None, FakeBus of vision/tests/test_vision_node.py, BoardCalibrator(synthetic plate), MazeScanPath(MazeReader(...), is_plate_level, the six team mazes saved in a temporary folder, the virtual clock))`, with `edit_detection_enabled` set to false and `vision.vision_node.now_s` replaced by the virtual clock. It did not call `run()`. Instead it gave each frame to `_process_frame(frame, t - 20 ms)` at its time. A read_maze went to `on_command` and was carried out by `_run_pending_commands()` before the next frame, as the frame loop does. The edit monitor thread was not started, so there is no automatic rescan; the C++ test turns edit detection off for the same reason.

## What is compared

Every field of each message, in order per topic, except the envelope fields `timestamp_s`, `version` and `writer`. Python's `FakeBus` stamps `timestamp_s` with the real clock.
- **Scan ids:** they hold the local time of the clock, so they depend on the time zone. They are compared by their order of appearance only (the first scan id on each side, then the second).
- **Tolerances:** 1e-3 mm for the fields in mm, as the BallTracker comparison; 0.03 mm/s for the fields in mm/s; 1e-6 for the rest. The message counts must be equal.

vision/status and vision/edit_state are not compared: their times come from the C++ timers (1 Hz, the EditMonitor wake-ups), which the Python frame loop does not have.
