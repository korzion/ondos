# C-T8 Maze change

Requirement: C-R8

**Method:** Hand enters, a wall is moved, the hand leaves; repeat with a swapped plate and with detection off (Pause, Read maze).

**Pass if:** hand_present, then rescanning, then a new maze_id and route; closing the exit gives no_path.

```
python run_test.py C-T8
python run_test.py C-T8 --input <folder with your own params.json, maze files and clips>
```

The C++ version (`vision/cpp/run_test/c_t8.cpp`) tests the Vision that the station runs, with the same inputs, checks and output; only the camera noise of the synthetic clips comes from C++'s random numbers:

```
build/<preset>/vision/cpp/run_test C-T8
build/<preset>/vision/cpp/run_test C-T8 --input <folder with your own params.json, maze files and clips>
```

Use a Release build: the clips play in real time. `ctest` runs it in the builds without sanitizers.

The clips play in real time: the default input takes under a minute.

## Inputs

`params.json`

| Field | Meaning |
| --- | --- |
| `hand_within_s` | C-R8: hand_present must be published this long after the first frame with the hand at most (0.5). |
| `maze_files` | The maze files Vision knows (as `shared/mazes/` in a game): a scan with one of these layouts gets that file's `maze_id`. At least one; a path from the input folder or from the repository root. |
| `start_maze_file` | The plate before the change; one of `maze_files`. |
| `variables` | Vision control variables to change from their defaults; `{}` uses `vision/config/variables.json`. A name Vision does not know, or a value it does not take as given, is a FAIL. `edit_detection_enabled` is set by each scenario. |
| `vision_config` | The Vision configuration (a name in the input folder or a path from the repository root); `null` is `vision/config/vision_config.json`, the real plate. The default is `vision/tests/synthetic_plate_config.json`, the plate the synthetic clips are drawn on (markers outside the maze, the exit in a corner cell); a clip recorded on the real plate uses `null`. |
| `synthetic` | How the clips are made (below); `null` reads recorded clips from the input folder instead. |
| `scenarios` | The maze changes, at least one, each with its own `name` (a folder name, without `/` or `\`). |

A scenario: `name`, `detection` (true: hand detection on; false: `edit_detection_enabled` off and the manual path with `read_maze`), and `after_maze_file`: the layout after the change, or `null` when nothing changes (the hand only comes and goes). The test works out from the layout what Vision must do:

- a layout that is one of `maze_files` gets that file's `maze_id` (a swapped plate);
- any other changed layout gets a new `maze_id` that is no file's (IF-04: changed walls give a new immutable maze_id);
- `null` keeps the start `maze_id` (5.5: unchanged walls keep the maze_id);
- a layout where no cell but the exit cell reaches the exit must give `no_path`; a layout where every cell reaches it must not. The test finds this with its own search, not with the planner of Vision.

`c-t8-start.json` has the walls of `shared/mazes/demo.json`. In `c-t8-moved.json` one inner wall is taken out, `c-t8-swapped.json` is another of the team's layouts, and in `c-t8-closed-exit.json` the exit cell is walled in.

`synthetic`:
- `seed`, `fps_hz`, `jitter_ms`;
- the light: `gain`, `offset`, `noise_sigma`, `blur_sigma_px`;
- `hand_bgr`, and `hand_mm`, the palm centre (the arm comes in from the right edge);
- `ball_mm`, where the ball rests;
- the timeline: the plate is still for `still_s`, the hand is there for `hand_s` (the layout changes halfway, under the hand), then the plate is still for `after_s`. `still_s` and `after_s` must be longer than `edit_clear_time_s` (1.5 s) and a scan.

With detection off, `read_maze` is sent before frame 3 (the start maze) and 10 frames after the hand (the changed maze).

### Recorded clips

With `"synthetic": null` every scenario is a folder made by `python -m vision --record <folder>` (`video.avi`, `arrival_times.csv`), and its entry also gives:
- `hand_frames`: `[first, last]`, the frames in which a hand is in the playfield (the first at least 1);
- with `"detection": false`, `read_maze_frames`: `[before, after]`, the frames before which `read_maze` is sent, one before the hand and one after it.

```
<input>/params.json
<input>/<maze files>                 the start plate, the known files and the layouts after each change
<input>/<name>/                      one clip per scenario: still plate, hand, change, hand gone, still plate
```

What to record:
- the 4 markers visible all the time, the plate level;
- the plate still for at least 2.5 s before the hand and 3 s after it;
- the ball resting in a cell.

The clips may stay on a laptop: they are videos and are not committed.

## What the test does

Every clip is played through Vision as `python -m vision --clip` does: BoardCalibrator, MazeReader, MazeScanPath (with the level check), the edit detection in its own thread (EditMonitor), and VisionNode. At start-up Vision reads the maze by itself once the plate has been still for `edit_clear_time_s`. The test keeps every `vision/edit_state`, `vision/maze`, `plan/distance_map`, `plan/route` and `vision/ball` with the laptop time it was published. No camera, broker or other module is needed.

Checks per scenario:
- **Clip usable:** before the hand, `edit_state` is `clear` with the start `maze_id`. Otherwise the clip says nothing about C-R8.
- **hand_present in time:** the first `hand_present` comes at most `hand_within_s` after the arrival of the first hand frame. With detection off: no `hand_present` at all.
- **Then rescanning, then clear:** after `hand_present` (or the second `read_maze`) there is `rescanning`, and the last `edit_state` is `clear` with the expected `maze_id`, and `no_path` exactly when the exit cannot be reached.
- **New maze:** the last `vision/maze` after the hand has the expected `maze_id` (or a new one) and the walls and exit of the layout after the change, and `plan/distance_map` has the same `maze_id`.
- **Routes stop (C.8):** no `plan/route` for a frame that arrived after `hand_present` was published, until the new `vision/maze`, except the first such frame (see the ASSUMPTIONs).
- **Only new routes:** after the new `vision/maze` every `plan/route` has its `maze_id` (old routes are never published again), at least one comes, and its status is `no_path` exactly when the exit cannot be reached.

An input the test cannot use (broken JSON, a missing field, a wrong type, an unknown Vision variable, a maze file that cannot be read, a missing clip) is one FAILed check, not a traceback.

ASSUMPTIONs (#60):

- No maze change has been recorded yet. Until then the clips are synthetic camera frames (`vision/tests/camera_frames.py`) with a hand drawn over the plate; the test knows from its own drawing in which frames the hand is there.
- "Within 0.5 s of a hand entering" is measured from the arrival of the first frame with the hand to the publish of `hand_present`.
- "Routes stop until a new scan is valid" comes from the C.8 error table. Only the routes of frames that arrived after `hand_present` was published count, and the first of them may still carry the old route: the edit state is decided in its own thread and reaches the frame loop with its next round, which may already be waiting for that frame (one frame period, about 33 ms; the same one-frame tolerance as C-T5, #151).
- The manual path is run without Pause: Vision takes `read_maze` without a game state (`command_rules.py`); the game state is GameManager's job (E).
- What to expect from a maze in which only some cells reach the exit depends on where the ball is; the test does not say then whether `no_path` must come.

**Known FAIL until #223 is merged (#221):** without it VisionNode keeps publishing the routes of the old maze while `hand_present` is on, so the "routes stop (C.8)" check FAILs on every scenario with detection on. With #223 the test PASSes.

### What can be edited

- `params.json`: another `hand_within_s`, other Vision variables, other scenarios (another layout after the change, detection on or off), another place for the hand or the ball, a noisier light, longer or shorter still times, another `seed`.
- The maze files: move walls, close or open the exit; the synthetic clips and the expected result follow them.

## Broken version (end of the demo)

- In `params.json` set `"hand_within_s": 0.05`: Vision needs about 0.2 s to be sure of a hand, so the "hand_present in time" checks FAIL.
- Or set `"variables": {"edit_clear_time_s": 5.0}`: the plate is never still long enough for the start scan in the 2.5 s before the hand, so the clips are not usable and the test FAILs.
