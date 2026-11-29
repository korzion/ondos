# C · Vision

Team: `@korzion/vision` · Design: *Ondos Module Design*, Part II-C

| | |
| --- | --- |
| Members | Talha, Mert, İbrahim, Yağmur |
| Runs on | Station laptop (own process) |
| Languages | Python 3.11 (OpenCV, NumPy) |
| Interfaces | Owns IF-04 and the maze file format. |

## Parts (from the design document)

- VisionNode, FrameGrabber, BoardCalibrator, BallTracker, EventDetector, MazeReader, OverlayRenderer, PathPlanner, EditDetector
- Configuration file: plate size, marker IDs/sizes/positions, camera_index

`shared/mazes/` (maze format, consistency check, distance map and route function) is owned by C.

The internal folder layout of this module is decided by the module team.

## Layout and running

`vision/` is a Python package with one class per file, named after the parts (`vision_node.py`, `frame_grabber.py`, …). Setup once from the repository root: `pip install -e ".[dev]"` and `pip install -r vision/requirements.txt`.

```
python -m vision                       # USB camera (camera_index from config/vision_config.json)
python -m vision --clip DIR            # play a recorded clip folder instead of the camera
python -m vision --record DIR          # also save every frame and its arrival time to DIR
python -m pytest vision/tests          # unit tests of Vision's own code
```

| File | What |
| --- | --- |
| `config/vision_config.json` | Plate size, ArUco markers (dictionary, size, IDs and centre positions), camera_index, resolution, fps, and `maze_grid` (the grid of every maze plate). **Starting values**, to be measured on the real plate and camera |
| `config/variables.json` | The C.7 control variables published as `vision/variables_spec`: default, range, live or not, description. Defaults are starting values, tuned in tests |

A clip folder (record mode, `--clip`) holds `video.avi` and `arrival_times.csv` (`frame_index,t_arrival_s`); playback keeps the recorded gaps between frames. Videos are not committed (`.gitignore`): share them on the team Drive.

## Maze scan

`MazeReader` reads one maze from the top-down image of `BoardCalibrator.rectify()`. `MazeScanPath` is the one scan path of `read_maze` and of the automatic rescan (section 5.5).

**The plate:** 8 × 8 cells of 25 mm, white 2 mm inner walls, a black floor and a black perimeter, and a green 15 × 15 mm exit square (`maze_grid` in `config/vision_config.json`).

**Steps of the scan path:**
1. Level check.
2. A scan on two consecutive frames.
3. The two scans must agree, else `scan_differs`.
4. Match with the maze files in `shared/mazes/`. A matched file gives the `maze_id`, `start_cell` and `source = file_checked`. An unchanged layout keeps its `maze_id`; a changed one gets a new `scan-YYYYMMDD-HHMMSS` id and `source = scan`.

**What a scan reads:**
- **Inner walls only:** the black perimeter cannot be seen and is always closed.
- **Wall pixels:** bright pixels of the floor-and-wall image. The pixels in the ball and exit colours (C.7) are left out, so **the ball must not be white, green or black**. The ball is red: a `ball_h_min` above `ball_h_max` is a hue range that wraps through 179 to 0.
- **Wall tops:** the band read around each edge is widened by the parallax of the wall tops (camera height from `calibrate_camera`).
- **Exit:** the green blob of the `exit_*` colour. It counts as hidden (`exit_hidden`) when less than 80 % of the square is seen, for example with the ball on it.
- **Start cell:** there is no start marker, so `start_cell` only comes from a matched file.

**Not done yet:** the 1° level check waits for `plate_tilt_deg` in `BoardCalibrator`; until then it is not checked (logged once). Publishing `vision/maze` and `plan/distance_map` comes with the VisionNode wiring.

The decisions the design document leaves open are marked `ASSUMPTION (#48)` in the code and listed in #48.

## Tests and Dec 4 demo

Every test has its inputs in `fixtures/<TEST-ID>/` (input files + a README saying what can be edited) and runs with

```
python run_test.py <TEST-ID>
```

which prints PASS or FAIL for every check. The test computes the expected result itself and never needs another module.

| Test | Requirement | Fixtures |
| --- | --- | --- |
| C-T1 Position accuracy | C-R1 | [fixtures/C-T1](fixtures/C-T1/) |
| C-T2 Delay | C-R2 | [fixtures/C-T2](fixtures/C-T2/) |
| C-T3 Maze scan | C-R3 | [fixtures/C-T3](fixtures/C-T3/) |
| C-T4 Exit detection | C-R4 | [fixtures/C-T4](fixtures/C-T4/) |
| C-T5 Lost ball | C-R5 | [fixtures/C-T5](fixtures/C-T5/) |
| C-T6 Wall hits | C-R6 | [fixtures/C-T6](fixtures/C-T6/) |
| C-T7 Route | C-R7 | [fixtures/C-T7](fixtures/C-T7/) |
| C-T8 Maze change | C-R8 | [fixtures/C-T8](fixtures/C-T8/) |
| C-T9 False pauses | C-R9 | [fixtures/C-T9](fixtures/C-T9/) |
