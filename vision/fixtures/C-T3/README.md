# C-T3 Maze scan

Requirement: C-R3

**Method:** 10 scans per test maze under lab light, plus one scan with the ball on the exit marker.

**Pass if:** ≥ 8 of 10 fully correct; invalid or unstable scans not published; ball on the exit: exit_hidden, nothing published.

```
python run_test.py C-T3
python run_test.py C-T3 --input <folder with your own params.json, maze files and clips>
```

The C++ version has the same test, with the same inputs, checks and output (`vision/cpp/run_test/c_t3.cpp`). It plays every clip through the C++ VisionNode and takes the reason of a scan that ends without a maze from the `read_maze` reply (`sys/reply/vision`). Its synthetic clips use Python's random numbers for the light and the plate pose, so they are the same clips, but the camera noise of a frame comes from C++'s random numbers:

```
build/<preset>/vision/cpp/run_test C-T3
build/<preset>/vision/cpp/run_test C-T3 --input <folder with your own params.json, maze files and clips>
```

## Inputs

`params.json`

| Field | Meaning |
| --- | --- |
| `maze_files` | The test mazes (at least one): the known walls, start and exit of each plate. A path from the input folder (`mazes/c-t3-demo.json` for a file in `<input>/mazes/`), or from the repository root such as `shared/mazes/demo.json`. Each needs its own `maze_id`. |
| `scans_per_maze` | Scans of each test maze (C-T3: 10; at least 1). |
| `min_correct_scans` | Scans of each maze that must be fully correct (C-T3: 8; from 1 to `scans_per_maze`). |
| `read_maze_after_frames` | `read_maze` is sent after this many frames of a clip, so the camera has seen the markers first. |
| `vision_config` | The Vision configuration the clips were recorded with (a name in the input folder or a path from the repository root); `null` is `vision/config/vision_config.json`, the real plate. The default is `vision/tests/synthetic_plate_config.json`, the plate the synthetic clips are drawn on (markers outside the maze, the exit in a corner cell); a clip recorded on the real plate uses `null`. |
| `variables` | Vision control variables to change from their defaults, for example `{"exit_s_min": 80}`; `{}` uses the defaults of `vision/config/variables.json`. A name Vision does not know, or a value it does not take as given (out of range), is a FAIL. |
| `synthetic` | How the clips are made from the maze files (below); `null` reads recorded clips from the input folder instead. |

`synthetic`: `frames_per_clip` (at least `read_maze_after_frames` + 2, the two frames of a scan), `fps_hz`, `seed`, and the ranges a clip's light and plate pose are drawn from: `gain` and `offset` (brightness), `noise_sigma` (camera noise), `blur_sigma_px` (focus), `shift_px`, `rotation_deg` and `perspective_per_mm` (the plate a little off the frame centre, turned, and seen a little from the side).

`c-t3-demo.json`, `c-t3-maze-1.json`, `c-t3-maze-3.json`: the walls of `shared/mazes/demo.json` and of two of the team's layouts, with their own `maze_id`, so no game maze is edited for a test. The plate grid is the demo plate: 8 x 8 cells of 25 mm, 2 mm white walls on a black floor, a green 15 mm exit square.

### Recorded clips

With `"synthetic": null` the clips are read from the input folder. Each clip is a folder made by `python -m vision --record <folder>` (`video.avi`, `arrival_times.csv`):

```
<input>/params.json
<input>/mazes/<maze_id>.json            the maze files; maze_files lists them as "mazes/<maze_id>.json"
<input>/<maze_id>/scan-01 … scan-10/    one clip per scan, about 2 s, the plate level and still;
                                        the plate is lifted and put back between two scans
<input>/exit-hidden/                    the ball on the exit marker, about 2 s (required)
<input>/unstable/                       optional: a wall moved by hand during the clip
<input>/differs/                        optional: one maze with one wall moved, a layout that is in no maze file
```

A missing `<maze_id>/` folder, a maze with another number of scans than `scans_per_maze`, or a missing `exit-hidden/` is a FAIL; a missing `unstable/` or `differs/` is only noted.

The clips may stay on a laptop: they are videos and are not committed.

## What the test does

Every clip is played through Vision as `python -m vision --clip` does: BoardCalibrator, MazeReader, MazeScanPath and VisionNode, with the maze files of `maze_files` as the files a scan is matched with. After `read_maze_after_frames` frames the test sends `read_maze` and keeps what Vision publishes on `vision/maze`, and the reason of a scan that ends without a maze (IF-04 sends it in `vision/edit_state`). No camera, broker or other module is needed.

The test computes the expected result itself, from the maze files:

- **Fully correct scan:** exactly one `vision/maze`, with the walls, the exit cell and the start cell of its maze file.
- **Invalid or unstable scans not published:** every published maze has closed outer borders and every inner wall on both of its cells (checked by the test's own rule), and it is published under the `maze_id` of a maze file (source `file_checked`) only when it equals that file; a scan that differs is published with an id of its own (source `scan`, C-R3).
- **Unstable scan:** in the `unstable` clip a wall moves in every second frame, so the two scans of `read_maze` differ: nothing is published, reason `scan_differs`.
- **Ball on the exit:** nothing is published, reason `exit_hidden`.
- **A scan that differs from every maze file** (`differs`, the first maze with the wall of the `unstable` clip moved in every frame): published once, marked as a scan (source `scan`) with an id that is no maze file's.
- **Inputs:** an input the test cannot use (broken JSON, a missing field, a value of the wrong type or below its lower limit, an unknown Vision variable, an invalid maze file) is one FAILed check, not a traceback.

The output lists every scan that was not fully correct, with what Vision did (published under another id, or not published and why).

ASSUMPTIONs (#55):

- No plate has been recorded under lab light yet. Until then the clips are made from the maze files (`vision/tests/camera_frames.py`): a camera frame of 640 x 480 with the 4 ArUco markers, every clip with its own light and plate pose drawn from the ranges of `synthetic`, every frame with its own camera noise. Recorded clips replace them with `"synthetic": null`.
- The plate has no start marker (IF-04), so the start is correct when it is the start cell of the maze file the scan was matched with.
- One scan is one clip, and `read_maze` comes after the first frames of it, as an operator presses Read maze while the plate is still.
- A scan only starts on a level plate (below 2.5° from the markers, `BoardCalibrator.is_plate_level`), as in `__main__.py`; the start-up calibration runs on the first frame of each clip. The synthetic plate is level; recorded clips must show a level plate, or every scan ends with `plate_not_level`.

`vision/tests/camera_frames.py` can also make frames for other tests: `camera_frame(maze, config, pose, lighting, ball_mm)`.

### What can be edited

- `params.json`: other maze files, a lower or higher `min_correct_scans`, other Vision variables, a darker or noisier light, a larger plate pose, another `seed`.
- A maze file: move, add or remove walls, or move the exit; the synthetic clips and the expected result follow it.

## Broken version (end of the demo)

- In `vision/maze_scan_path.py` set `SCANS_TO_AGREE = 1`, as if one scan were enough: the scan of the `unstable` clip is published and its check FAILs.
- Or in `vision/maze_reader.py` set `MIN_WALL_GREY_LEVEL = 230`, as if the walls were read for a much brighter light: walls are missed, every maze gets fewer than 8 of 10 correct scans and those checks FAIL. The wrong scans are still published as scans of their own, not as the maze file, so the check of the published mazes stays PASS.
