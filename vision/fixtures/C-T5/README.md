# C-T5 Lost ball

Requirement: C-R5

**Method:** Ball covered by hand.

**Pass if:** is_visible = false within 200 ms; back within 3 frames.

```
python run_test.py C-T5
python run_test.py C-T5 --input <folder with your own params.json and clips>
```

The C++ version (`vision/cpp/run_test/c_t5.cpp`) tests the Vision that the station runs, with the same inputs, checks and output; only the camera noise of the synthetic clips comes from C++'s random numbers:

```
build/<preset>/vision/cpp/run_test C-T5
build/<preset>/vision/cpp/run_test C-T5 --input <folder with your own params.json and clips>
```

Use a Release build: the clips play in real time. `ctest` runs it in the builds without sanitizers.

## Inputs

`params.json`

| Field | Meaning |
| --- | --- |
| `lost_within_ms` | C-R5: the ball must be reported lost (`is_visible = false`) this long after its last detection (200). |
| `back_within_frames` | C-R5: tracking must be back within this many frames after the hand is gone (3). |
| `variables` | Vision control variables to change from their defaults, for example `{"lost_timeout_ms": 150}`; `{}` uses the defaults of `vision/config/variables.json` (`lost_timeout_ms` 200). A name Vision does not know, or a value it does not take as given (out of range), is a FAIL. |
| `vision_config` | The Vision configuration the clips were recorded with (a name in the input folder or a path from the repository root); `null` is `vision/config/vision_config.json`. |
| `maze_file` | The plate the synthetic clips show (only the picture under the ball). |
| `synthetic` | How the clips are made (below); `null` reads recorded clips from the input folder instead. |
| `clips` | The clips, at least one, each with its own `name` (below). |

`synthetic`: `seed`, `jitter_ms` (each frame arrives up to this much earlier or later than planned), the light (`gain`, `offset`, `noise_sigma`, `blur_sigma_px`) and `hand_bgr` (the skin colour of the hand).

A synthetic clip: `name`, `fps_hz`, `frames`, `ball_mm` (start) and `ball_speed_mm_s`, and the hand: it comes in at `cover_from_frame` (at least 1, so the ball is seen first), slides over the ball in `slide_frames` frames, stays `cover_frames` frames (at least 1) and slides out the same way; it must be gone before the last frame.

| Clip | What it shows |
| --- | --- |
| `long-cover` | 30 fps, the ball still, covered 1 s: lost, then back |
| `short-cover` | 30 fps, covered 100 ms, shorter than `lost_timeout_ms`: never lost, the gap is bridged |
| `moving-cover` | 30 fps, the ball rolling at 80 mm/s, the hand sliding in and out over 2 frames, so it first covers only part of the ball |
| `cover-60fps` | 60 fps, covered 0.5 s: the tolerance of one frame period follows the frame rate |

### Recorded clips

With `"synthetic": null` every clip is a folder made by `python -m vision --record <folder>` (`video.avi`, `arrival_times.csv`), and its entry in `clips` gives `name` and `hidden_frames`: `[first, last]`, the frames in which the hand hides any part of the ball (noted by the person who recorded it, frame numbers from 0, the first at least 1). The last frame must be exact: "back" counts from the frame after it, so a value given too late would hide a slow return.

```
<input>/params.json
<input>/<name>/           e.g. long-cover/, short-cover/
```

What to record: the 4 markers visible all the time, the ball seen for at least 1 s before the hand and after it; one cover longer than 0.5 s and one shorter than 0.1 s. The clips may stay on a laptop: they are videos and are not committed.

## What the test does

Every clip is played through Vision as `python -m vision --clip` does (BoardCalibrator, BallTracker and VisionNode) and the test keeps the `vision/ball` messages, one per frame. The frame times are the clip's own `arrival_times.csv`. No camera, broker or other module is needed. The test computes the expected result itself, from the frame times and the frames it knows the hand covers:

- **Clip usable:** one `vision/ball` per frame, and the ball detected in every frame before the hand. Otherwise the clip says nothing about C-R5.
- **Not lost too early:** while the last detection is younger than `lost_timeout_ms`, the ball is visible, and `is_predicted` when it is not detected (C.8).
- **Lost in time** (a cover longer than `lost_within_ms` and one frame): the first `is_visible = false` comes at most `lost_within_ms` plus one frame period after the last detection, and stays false until the ball is detected again.
- **Short cover** (shorter than `lost_timeout_ms`): `is_visible` never becomes false.
- **The loss is checked at all:** at least one usable clip must reach the "lost in time" check; a clip list with only short covers (or covers too close to the timeout) is a FAIL, as a missing `exit-hidden/` is in C-T3.
- **Inputs:** an input the test cannot use (broken JSON, a missing field, a value of the wrong type or below its lower limit, an unknown Vision variable) is one FAILed check, not a traceback. A recorded clip that is missing from the input folder, or a synthetic clip in which the hand never hides the ball, is a FAIL. A clip `name` is a folder name, without `/` or `\`.
- **Back:** within `back_within_frames` frames after the first frame without the hand, the ball is detected again (visible, not predicted, with a measurement), and stays visible to the end of the clip.

The output gives the frame numbers and the times, e.g. "last detection frame 14, lost in frame 20: +200.6 ms (limit 233.7 ms)".

ASSUMPTIONs (#57):

- A frame only comes every frame period, and the ball filter (`shared/ball_filter`) reports the loss in the first frame at or after `lost_timeout_ms`. So the loss may come up to one frame period after the limit; the period is the gap of that frame in `arrival_times.csv` (agreed in #151).
- Until the ball is recorded under a hand, the clips are synthetic camera frames (`vision/tests/camera_frames.py`) with a hand drawn over the ball; the test knows from its own drawing in which frames the hand hides the ball.
- "Back" counts from the first frame in which no part of the ball is hidden.

### What can be edited

- `params.json`: other limits, another `lost_timeout_ms` in `variables`, other clips (longer or shorter covers, another frame rate, a faster ball, a slower hand), a noisier light, another `seed`.

## Broken version (end of the demo)

- In `params.json` set `"variables": {"lost_timeout_ms": 300}`, as if Vision waited too long: the ball is lost about 300 ms after its last detection and the "lost in time" checks FAIL.
- Or set `"back_within_frames": 0`: no frame is allowed for the ball to come back, so the "back" checks FAIL.
