# C · Vision

Team: `@korzion/vision` · Design: *Ondos Module Design*, Part II-C

| | |
| --- | --- |
| Members | Talha, Mert, İbrahim, Yağmur |
| Runs on | Station laptop (own process) |
| Languages | C++17 (OpenCV): the Vision the station runs. The Python 3.11 version stays until the C++ one has run on the platform (#309) |
| Interfaces | Owns IF-04 and the maze file format. |

## Port to C++

- The C++ Vision is in `vision/cpp/`; MazeGrid, BFS and route and BallFilter are in `shared/cpp/`. The [launcher](../shared/cpp/launcher/README.md) starts it (`cpp` mode in `station.json`).
- The Python Vision is still here: set `vision` to `python` in the launcher configuration to go back to it. It is deleted after the C++ Vision has run on the platform (#309).
- Only in the Python version so far: `--show`, `--side-by-side`, `--save-view` and `tools/video_to_clip.py` (#306).
- Plan, owners and status: row C in [PORTING.md, section 13](../docs/porting/PORTING.md#13-modules).
- C-T1 … C-T9 exist in both languages with the same inputs (`run_test.py` tests the Python Vision, the C++ `run_test` the C++ one).
- What the module keeps, ports or deletes is listed in its first port issue.

### Build and run the C++ Vision

From the repository root, with `VCPKG_ROOT` set to your vcpkg folder. On Linux first install the system packages listed in [control-station/README.md](../control-station/README.md#build-and-test-the-c-part).

```
# Windows (MSVC 2022)
cmake --preset windows-msvc
cmake --build --preset windows-release

# Linux (gcc)
cmake --preset linux-gcc-release
cmake --build --preset linux-gcc-release
```

The launcher starts Vision with the rest of the station and gives it `camera_index` of `station.json`. To start it alone, with a broker running:

```
build/windows-msvc/bin/Release/vision.exe                # USB camera (camera_index from config/vision_config.json)
build/windows-msvc/bin/Release/vision.exe --camera N     # USB camera N instead, for this run
build/windows-msvc/bin/Release/vision.exe --clip DIR     # play a recorded clip folder instead of the camera
build/windows-msvc/bin/Release/vision.exe --record DIR   # also save every frame and its arrival time to DIR
```

On Linux: `build/linux-gcc-release/bin/Release/vision`. `--help` lists every option.

- **Control variables:** the C++ Vision ignores a retained `cs/variables/vision`. With `--variables-file FILE` it loads its values from the file at start and saves them after every change; without it, it starts with the defaults and saves nothing. The launcher passes `vision/cpp/config/vision_variables.json`; delete that file to go back to the defaults.
- **Lost camera:** when no frame comes for 1 s, Vision looks for the camera again: first its last index, then 0 to 3 in turn. It uses a camera only once that camera shows all 4 markers of the plate, so the laptop's webcam may be opened for a few seconds, but its picture is never used. If the plate is away or a marker is covered, Vision goes on searching. At start only `camera_index` (or `--camera`) is tried, and hidden markers alone never start a search.
- **Picture:** the overlay is on `vision/image`, shown by the Control Station.

## Parts (from the design document)

- VisionNode, FrameGrabber, BoardCalibrator, BallTracker, EventDetector, MazeReader, OverlayRenderer, PathPlanner, EditDetector
- Configuration file: plate size, marker IDs/sizes/positions, camera_index (set at start, not a control variable: a different camera means restarting Vision)

`shared/mazes/` (maze format, consistency check, distance map and route function) is owned by C.

The internal folder layout of this module is decided by the module team.

## Layout and running the Python version

`vision/` is also a Python package with one class per file, named after the parts (`vision_node.py`, `frame_grabber.py`, …). Setup once from the repository root: `pip install -e ".[dev]"` and `pip install -r vision/requirements.txt`.

```
python -m vision                       # USB camera (camera_index from config/vision_config.json)
python -m vision --camera N            # USB camera N instead, for this run
python -m vision --clip DIR            # play a recorded clip folder instead of the camera
python -m vision --record DIR          # also save every frame and its arrival time to DIR
python -m vision --show                # also show the overlay of vision/image in a local window
python -m vision --side-by-side        # also show the camera frame next to its overlay, for every frame
python -m vision --save-view FILE      # write that side-by-side view to a video file (.mp4)
python -m pytest vision/tests          # unit tests of Vision's own code
```

| File | What |
| --- | --- |
| `config/vision_config.json` | Plate size, ArUco markers (dictionary, size, IDs and centre positions), camera_index, resolution, fps, and `maze_grid` (the grid of every maze plate). **Starting values**, to be measured on the real plate and camera |
| `config/variables.json` | The C.7 control variables published as `vision/variables_spec`: default, range, live or not, description. Defaults are starting values, tuned in tests |

A clip folder (record mode, `--clip`) holds `video.avi` and `arrival_times.csv` (`frame_index,t_arrival_s`); playback keeps the recorded gaps between frames. Videos are not committed (`.gitignore`): share them on the team Drive.

## The demo with a recorded clip

The backup of the Dec 4 demo (C.9, step 5): Vision plays a recorded clip of the real plate instead of the camera. The picture is a recording; everything Vision does with it (calibration, maze scan, ball, route, wall hits, overlay) happens while the clip plays. From the repository root, each in its own terminal:

```
mosquitto -c shared/bus/mosquitto.conf
python control-station/tools/bus_narrator.py                    # optional: one line per command and state change
python -m vision.tools.demo_commands --read-maze-after 10       # waits for Vision, then sends the commands
python -m vision --clip DIR --side-by-side                      # the clip on the left, Vision's overlay on the right
```

- `vision/tools/demo_commands.py` waits until Vision is online and then plays three fixture files with `shared.tools.replay`: `fixtures/real-plate/variables.jsonl` after 1 s, `fixtures/demo/calibrate_camera.jsonl` after 3 s and `fixtures/demo/read_maze.jsonl` after `--read-maze-after` seconds. The walls, the distance map and the route appear in the overlay only after that `read_maze`; before it the overlay shows the markers and the ball. To show the commands one by one, leave the tool out and send the three files by hand ("Running on the printed plate").
- `--read-maze-after` must fall on a moment of the clip with the plate still and level and the ball off the exit marker. In the clip of Dec 3 that is from 7 s to 20 s.
- `--side-by-side` draws every frame (30 per second for a 30 fps clip), in a window that can be resized; `--show` and `vision/image` stay at `image_rate_hz`. `--save-view FILE.mp4` writes the same view to a file, with or without the window; the file plays at `camera_fps_hz` of the configuration, so a clip recorded at another rate plays faster or slower in it. The left half is labelled `camera` or `recorded clip`.
- A clip is a folder recorded with `python -m vision --record DIR`. A video of a camera application is turned into one with `python -m vision.tools.video_to_clip VIDEO DIR`; the frames keep their size and the clip plays at the speed of the video. Record at 1920 × 1080 (see "Open for the team" below).

Tried with the clip of Dec 3 (1106 frames, converted from an .mp4): the commands arrived by themselves, the maze was published at 10 s, and the clip with the side-by-side view written to a file played in 37.2 s for 36.9 s of video. Not tried: the window of `--side-by-side` (that run had no display).

## Running on the printed plate

`config/vision_config.json` is the printed plate. `fixtures/real-plate/variables.jsonl` still switches edit detection off for the clip demo, as the Control Station would (`cs/variables/vision`):

```
python -m vision --show                                                            # camera; --clip DIR for a recorded clip
python -m shared.tools.replay fixture vision/fixtures/real-plate/variables.jsonl   # once Vision runs
python -m shared.tools.replay fixture vision/fixtures/demo/read_maze.jsonl         # plate still and level, ball off the exit marker
```

- `exit_s_min` is 30 by default now: the exit marker is a pale green with a saturation of 37-54; with the old 80 every scan ended with `exit_hidden`.
- `edit_detection_enabled = false`: kept for the clip demo. With the floor level at 130 and the marker squares ignored, the detector is `clear` during play on the recording below once `read_maze` has read the first maze; before that first maze the walls are not masked and it reports `hand_present`. INT-03 runs with edit detection on (`edit_detection_enabled = true` from the Control Station), with `read_maze` first.
- `cs/variables/vision` is retained: the broker keeps the value for every Python Vision that starts later, until the broker is restarted. The C++ Vision takes it only while it runs.
- BallTracker takes only blobs on the plate (`plate_width_mm` × `plate_height_mm`). Before that the ball was measured outside the playing area in 55 of 1106 samples of the recording below, where the red e-stop button is in the frame next to the plate.

Measured on a recording of Dec 3 (1920 × 1080 at 30 fps, 37 s; not in the repository), played with the three commands above, `read_maze` sent while the plate was still: reprojection error 1.1 mm; one maze published (`source = scan`, no maze file of this layout); the ball visible in 1071 of 1106 samples; `plan/route` valid for 689; 12 wall hits; `is_on_exit` true for 138 samples once the ball was rolled onto the exit marker. The clip played in real time (37.2 s). With the old `exit_s_min` of 80 the same clip gives `exit_hidden` and no maze.

Open for the team:

- Resolution. At 1920 × 1080 a marker is about 67 px wide and all 4 markers are found in 88 % of the frames; the last homography bridges the gaps. On a recording at 1280 × 720 (about 42 px) they are found in 0.3 % of the frames and Vision never calibrates. `frame_width_px` × `frame_height_px` in `config/vision_config.json` is 640 × 480; it was not tried with the camera.
- `marker_size_mm`. On the recording the reprojection error is smallest with 16.5 mm (0.6 mm), against 1.2 mm with the 18 mm of the configuration: the black square may be smaller than measured with the ruler.

## Maze scan

`MazeReader` reads one maze from the top-down image of `BoardCalibrator.rectify()`. `MazeScanPath` is the one scan path of `read_maze` and of the automatic rescan (section 5.5).

**The plate:** 208 × 208 mm, 8 × 8 cells of 25 mm, white 2 mm inner walls on a black floor, and a green 20 × 20 mm exit square (`maze_grid` in `config/vision_config.json`). The 4 markers (18 mm, top towards +y) sit in the walled-off corner cells, so start and exit are never in a corner. The synthetic test clips use an older layout, `tests/synthetic_plate_config.json` (markers outside the maze, the exit in a corner).

**Steps of the scan path:**
1. Level check.
2. A scan on two consecutive frames.
3. The two scans must agree, else `scan_differs`.
4. Match with the maze files in `shared/mazes/`. A matched file gives the `maze_id`, `start_cell` and `source = file_checked`. An unchanged layout keeps its `maze_id`; a changed one gets a new `scan-YYYYMMDD-HHMMSS` id and `source = scan`.

**What a scan reads:**
- **Inner walls only:** the black perimeter cannot be seen and is always closed.
- **Wall pixels:** bright pixels of the floor-and-wall image. The pixels in the ball and exit colours (C.7) are left out, so **the ball must not be white, green or black**. The ball is red: a `ball_h_min` above `ball_h_max` is a hue range that wraps through 179 to 0 (`hsv_range.py`).
- **Wall tops:** the band read around each edge is widened by the parallax of the wall tops (camera height from `calibrate_camera`).
- **Exit:** the green blob of the `exit_*` colour. It counts as hidden (`exit_hidden`) when less than 80 % of the square is seen, for example with the ball on it.
- **Start cell:** there is no start marker, so `start_cell` only comes from a matched file.

**In VisionNode:**
- `read_maze` starts the scan path. It runs on the next frames, right after the calibration.
- **Start-up calibration:** on the first frame with all 4 markers VisionNode runs `calibrate()` once by itself (IF-04); a failed try is repeated at least 1 s later. It assumes **a flat plate**: since #177 it also sets the flat reference of `plate_tilt_deg`, so a tilted plate at start-up shifts every later level check. The camera is chosen at start (`camera_index` or `--camera`), so a camera change restarts Vision and runs this calibration again.
- **Valid scan:** VisionNode publishes `vision/maze` and `plan/distance_map` (both retained, with the same `maze_id`). PathPlanner and BallTracker then use the new maze and its `ball_diameter_mm`.
- **Failed scan:** nothing is published and no route is given until the next valid scan.
- `vision/status.maze_match` is the `maze_id` of the matched file, else `none`.
- A scan that matches no file is compared with the nearest file (same grid and exit cell, at most `MAX_MARKED_DIFFERENCES` differing walls); the differing walls are drawn in red on `vision/image`.
- The automatic rescan and `vision/edit_state` (#50) use the same two methods: `_start_maze_scan()` and `_feed_maze_scan(frame)`, which returns the `ScanOutcome`.

**Level check:** a scan is refused with `plate_not_level` while `plate_tilt_deg` is above 2.5° or unknown (before the calibration; the start-up calibration runs on the first frame with all 4 markers). **Not done yet:** only `shared/mazes/demo.json` exists, so a scan of another layout is published with `source = scan`.

The decisions the design document leaves open are marked `ASSUMPTION (#48)` in the code and listed in #48.

## Ball and route

VisionNode publishes `vision/ball` for every frame once the 4 markers have been seen, and a `plan/route` for each of these messages while PathPlanner has a valid maze. The maze comes from a valid `read_maze` scan; before it no route is published.

- The ball colour thresholds (`ball_h_min` ... `ball_v_max`) start with the range of the red ball; tune them on the real camera. A `ball_h_min` above `ball_h_max` is a hue range that wraps through 179 to 0, as red does (`hsv_range.py`, used by BallTracker and MazeReader).
- A blob is the ball when its diameter is within 50 % of `ball_diameter_mm`; of several such blobs the one nearest to the ball size is taken. A new `ball_diameter_mm` applies from the next valid `read_maze` (C.7).
- The parallax is corrected after `calibrate_camera` has run, because it measures the camera height. The camera is taken to be above the board centre.
- The filter (`is_visible`, `is_predicted`, the speed) is `shared/ball_filter/`; its README has the rules.
- `is_on_exit` comes from EventDetector (see below).
- When the camera is lost (no frame for 1 s), `vision/ball` is published 30 times per second, with `is_visible = false`, the last known position and `frame_age_ms` 0. In the 1 s before that nothing is published.

Where the design document leaves a detail open, the starting decision is marked `ASSUMPTION` in the code and written in #47.

## Exit and wall hits

EventDetector looks at every ball sample once a valid maze exists; without one, `is_on_exit` is false and no event is published.

- `is_on_exit` is true while the measured (unfiltered) ball centre is inside the exit marker of the maze, and false while the ball is predicted or not visible.
- A wall hit is published on `vision/event` (`kind = wall_hit`, the cell, the measured position, `wall_side` and `impact_speed_mm_s`): the measured centre comes within ball radius + `wall_hit_margin_mm` of a wall face (or, for a ball that bounced between two frames, would touch it had it kept its last step), after a speed towards that wall of at least `wall_hit_min_speed_mm_s`, and then that speed drops to half or less. The filtered speed lags, so the contact lasts up to two frames out of reach, unless the ball moves away from the wall. One event per contact; a ball rolling along a wall is no hit.
- Both variables are live.

The decisions the design document leaves open are marked `ASSUMPTION (#51)` in the code and listed in #51.

## Overlay and vision/image

OverlayRenderer draws on a 640 px wide copy of the camera frame and VisionNode publishes it as raw JPEG on `vision/image` at `image_rate_hz` (live; 0 = off), after `vision/ball` and `plan/route` of the same frame. Board positions go through the inverse of the marker homography (`BoardCalibrator.to_image_px`), so a wrong calibration shows as lines next to the real walls.

- **Markers:** their outlines, green with all 4 found and red otherwise; the count and `reprojection_error_mm`. Without the markers only the frame and "markers not seen" are shown.
- **Maze:** walls, exit (filled while `is_on_exit`), start cell when known, the distance to the exit in each cell (`-` = unreachable), the differing walls after a scan in red.
- **Ball:** a circle of the ball size at the filtered position (yellow seen, orange predicted, grey lost), a cross at the measured centre, the route through `target_points_mm`.
- **Wall hits:** the hit wall is drawn in orange for 0.5 s.
- **Failed scan:** "scan failed: <reason>" until the next valid scan.

`--show` shows the same image in a local window (the Dec 4 demo runs without the Control Station). The decisions the design document leaves open are marked `ASSUMPTION (#52)` in the code and listed in #52.

## Tests and Dec 4 demo

Every test has its inputs in `fixtures/<TEST-ID>/` (input files + a README saying what can be edited) and runs with

```
python run_test.py <TEST-ID>
```

which prints PASS or FAIL for every check. This tests the Python Vision; the same tests of the C++ Vision are in the C++ `run_test` (use a Release build, most of them play clips in real time):

```
build/<preset>/vision/cpp/run_test <TEST-ID>
ctest --preset windows-release -R vision_run_test   # C-T1 ... C-T9 with their default inputs
```

The test computes the expected result itself and never needs another module.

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

In the demo no Control Station runs: `calibrate_camera` and `read_maze` are sent with `python -m shared.tools.replay fixture vision/fixtures/demo/<command>.jsonl` (see [fixtures/demo](fixtures/demo/)).
