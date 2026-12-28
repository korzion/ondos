# C-T9 False pauses

Requirement: C-R9

**Method:** 5 minutes of recorded play with tilting and shadows, no hands.

**Pass if:** No hand_present.

```
python run_test.py C-T9
python run_test.py C-T9 --input <folder with your own params.json and recorded clips>
```

The C++ version has the same test, with the same inputs and checks (`vision/cpp/run_test/c_t9.cpp`): the clip plays through the C++ VisionNode, the edit detection in its own thread.

```
build/<preset>/vision/cpp/run_test C-T9
build/<preset>/vision/cpp/run_test C-T9 --input <folder with your own params.json and recorded clips>
```

Use a Release build: the clip plays in real time. `ctest` runs it in the builds without sanitizers. The synthetic frames are Python's, except the camera noise (C++'s random numbers, `vision/cpp/tests/camera_frames.cpp`); the arrival times are Python's.

## What the test does

It plays each clip through Vision as `python -m vision --clip` does: BoardCalibrator, MazeReader and MazeScanPath, the edit detection in its own thread (EditMonitor) and VisionNode, in real time. Vision reads the maze by itself once the plate is still. The test keeps every `vision/edit_state` with its publish time and checks:

- **clip usable:** Vision read the maze (an `edit_state` `clear`); the play is counted from there;
- **length** (recorded clips): at least `min_duration_s` of play;
- **edit_state the whole time:** no gap above `max_edit_state_gap_s` from the first `clear` to the end of the clip (IF-04 repeats `vision/edit_state` every second, so a longer gap means the edit detection stopped);
- **no hand_present** at any time of the clip (also before the maze was read).

It prints how many `edit_state` lines had each state and reason, for example `occluded` / `markers_hidden` when a shadow hid a marker. No camera, broker or other module is needed. The synthetic clip takes about a minute.

## Inputs

`params.json`

| Field | Meaning |
| --- | --- |
| `vision_config` | The Vision configuration file; `null`: `vision/config/vision_config.json`, the real plate. The default is `vision/tests/synthetic_plate_config.json`, the plate the synthetic clips are drawn on (markers outside the maze, the exit in a corner cell); a clip recorded on the real plate uses `null`. |
| `variables` | Changes to the Vision control variables (C.7), for example `{"edit_min_area_mm2": 2000}`; `{}`: the defaults. |
| `maze_file` | The maze on the plate: a name in this folder or a path from the repository root (here the start maze of C-T8). |
| `synthetic` | The synthetic clip (below); `null`: the recorded clips of `clips`. |
| `clips` | With `synthetic` `null`: the names of the clip folders in the input folder (`python -m vision --record <folder>`). |
| `min_duration_s` | Play a recorded clip must have after the maze was read (C-R9: 5 min = 300 s). |
| `max_edit_state_gap_s` | The longest time without `vision/edit_state`. |

`synthetic`: `seed`, `fps_hz`, `jitter_ms` (frame arrival times), `noise_sigma` and `blur_sigma_px` (camera); `still_s` (the plate is still, Vision reads the maze), `play_s` (the play); `tilt_period_s`, `max_perspective_per_mm` and `max_rotation_deg` (the plate tilts: a perspective and a turn that swing); `ball_radius_mm` and `ball_period_s` (the ball rolls round a circle); `shadow_gain`, `shadow_y_mm`, `shadow_reach_mm` and `shadow_period_s` (the shadow of a hand above the plate, the hand outline darker by `shadow_gain`, crosses the plate and comes back).

An input that cannot be used (broken JSON, a missing field, a wrong value, a missing maze file) gives one failed check.

## Recording real play

1. Start Vision with the camera and record what it sees: `python -m vision --record vision/fixtures/C-T9/play` (with the broker and `npm run station` in `control-station/` to play a game).
2. Calibrate and let Vision read the maze, then play for at least 5 min: tilt the plate a lot (the platform, with the glove or the auto controller), move shadows over it (a hand high above the plate, a moving lamp), but never put a hand on or over the playfield.
3. Set `"synthetic": null` and `"clips": ["play"]` in `params.json`, and `maze_file` to the maze on the plate.

ASSUMPTIONs (#61):

- Until play is recorded with the camera, the clip is synthetic (above). Its play is 30 s, not 5 min, so that the test runs in about a minute; the 5 min (`min_duration_s`) are checked on a recorded clip. Set `"play_s": 300` to play the synthetic clip for the full length.
- The tilt of the plate is drawn as a swinging perspective and turn of the plate in the frame; the shadow is the hand outline darkened by `shadow_gain`.
- `max_edit_state_gap_s` = 2 s (two repeats of IF-04) is a starting value.

### What can be edited

- `params.json`: other clips, another maze, other shadows or tilt, Vision variables.
- A darker shadow (`"shadow_gain": 0.2`) or a smaller `edit_min_area_mm2` shows how close the detector is to a false pause.

## Broken version (end of the demo)

In `vision/edit_detector.py` set `FLOOR_MAX_LEVEL = 20`, as if the detector took anything brighter than black for a hand: the floor itself is then a hand, Vision sees hand_present from the start and never reads the maze, and "clip usable" and "no hand_present" FAIL (the second prints the times). A smaller `edit_min_area_mm2` no longer gives a false pause on this clip: the floor and the shadow stay far below the hand level, and the marker squares are ignored.
