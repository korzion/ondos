# Golden data of BallTracker

Used by `tests/ball_tracker_comparison_test.cpp` (issue #303). Made once with the Python `BallTracker` (`vision/ball_tracker.py`) on commit `aa704b9` and kept with the way it was made (PORTING.md, section 17, Cut list, item 2: a generator that only produced data once is deleted, its data stays).

## Files

The 35 frames are the inputs: both trackers read the same PNG files.

| File | Made by Python with |
| --- | --- |
| `markers.png` | `scene(config)` of `vision/tests/test_ball_tracker.py`: the 4 markers of `vision/config/vision_config.json` on grey, seen from straight above at 1.4 px/mm, no ball |
| `ball-centre.png`, `ball-50-m30.png`, `ball-m83-61.5.png` | the same with an orange disc (HSV 15, 200, 150) of 12.7 mm at (0, 0), (50, -30) and (-83, 61.5) mm |
| `colour-*.png` | the disc at (0, 0) in six colours, each outside the orange thresholds in one channel only (`OTHER_COLOURS_HSV` of the Python test) |
| `size-4.png`, `size-8.png`, `size-16.png`, `size-20.png` | an orange disc of that diameter at (30, 30) |
| `two-blobs-ball-near.png`, `two-blobs-ball-far.png` | a 12.7 mm disc and a 16 mm disc at (20, -40) and (20, 40), and the other way round |
| `outside-right.png`, `outside-left.png`, `outside-far.png`, `outside-near.png` | the 12.7 mm disc at (190, 0), (-190, 0), (0, 160) and (0, -160): past the edge of the 208 mm plate |
| `edge.png` | the disc 1 mm from the +x edge of the plate |
| `ball-beside-outside-blob.png` | a 16 mm disc at (20, 40) and a 12.7 mm disc at (190, 0) |
| `single-pixel.png` | `ball-centre.png` with one more orange pixel at row 100, column 320 |
| `red-176.png`, `red-3.png` | a red disc (hue 176 and hue 3; S 200, V 150) at (30, -20) |
| `big-ball.png` | an orange disc of 38.1 mm at (0, 0) |
| `roll-0.png` … `roll-2.png` | `rolling_ball(config)`: the disc 3 mm further along +x in each frame, ending at (-24, 20) |
| `roll-back-0.png`, `roll-back-1.png` | the disc at (-15, 20) and (-12, 20) |
| `jump.png` | the disc at (5, 0) |
| `parallax.png` | the disc where a camera above the board centre sees a ball that lies at (90, -90): further out by `camera_height_mm / (camera_height_mm - 12.7 / 2)`, with the height that `calibrate(markers.png)` gives. The disc covers a part of marker 1 |
| `camera-0.png` | `camera_frames.camera_frame(maze-1, synthetic plate, ball_mm=(30, -20))`: the maze plate of `vision/tests/synthetic_plate_config.json` with a light red ball of 14 mm |
| `camera-1.png` | the same with `CameraPose(14, -9, 4°, 0.0004 /mm)`, `Lighting(gain 0.9, offset 5, blur 0.8 px)` and the ball at (33, -20) |
| `python_ball_tracker_golden.json` | The scenarios and what Python gave, see below |

`python_ball_tracker_golden.json`:

| Field | What it holds |
| --- | --- |
| `plates` | The plate and marker fields of the calibrator, by name: `real` (`vision/config/vision_config.json`), `wide` (the same with a plate of 400 x 300 mm), `long` (300 x 340 mm) and `synthetic` (`vision/tests/synthetic_plate_config.json`), as they were when the data was made |
| `scenarios[].variables` | Applied to the variables before the tracker is made. Variables that are not named keep their defaults; the nine variables BallTracker reads had the same defaults in `vision/config/variables.json` and `shared/interfaces/variables.json` |
| `scenarios[].steps[]` | In order: `apply` (`values` to the variables), `set_ball_diameter_mm`, `calibrate` (the calibrator, on `frame`) and `update` |
| An `update` step | `calibrator.update(frame)`, then `tracker.update(frame, t_s)`; with `"calibrator_update": false` the calibrator does not see the frame. `t_s` starts at 10 s and grows by 1/30 s per frame of the scenario. `state` is the `BallState` that Python returned; a measurement is `null` when the ball was not detected |

15 scenarios with 92 frames (57 with a measurement, 27 predicted, 8 with a ball that is not visible):

- `what is the ball`: 23 frames one after another with the orange thresholds: the positions, no ball, the other colours, the sizes, two blobs, blobs outside the plate, the plate edge, the single pixel.
- `a wider plate`, `a longer plate`: the frames with a disc outside the 208 mm plate, with a plate on which one of the two positions is inside.
- `default thresholds, red ball`: no variable changed; the two red discs, then the orange one.
- `thresholds change while running`: green hue thresholds, then the orange ones, then `ball_s_min` above the ball's saturation.
- `ball diameter`: `ball_diameter_mm` changed to 38.1 (nothing changes), then `set_ball_diameter_mm(38.1)`; `ball diameter at the start`: the variable is 38.1 before the tracker is made.
- `markers not seen yet`: the first frame goes to the tracker only.
- `rolling, hidden, lost, back`: 3 frames with the rolling ball, 6 without it, 2 with it again; `longer lost timeout`: the same with `lost_timeout_ms` 400.
- `jump with filter_noise 0.1`, `1`, `10`: 5 frames with the ball at rest, then 2 frames with the ball 5 mm further.
- `parallax`: the first frame has no measurement, because the disc covers a marker and the calibrator has no mapping yet; after `calibrate` the mapping of the frame before is kept and the position is corrected; then another ball position, and the same after `set_ball_diameter_mm(16)`.
- `camera frames of the maze plate`: three frames of the synthetic plate with the default thresholds.

How it was made: a Python script (OpenCV 4.14.0 from pip, the version of `vcpkg.json`) drew the frames with the functions above, wrote them with `cv2.imwrite`, ran the steps on `vision.ball_tracker.BallTracker` with `vision.board_calibrator.BoardCalibrator` and `VisionVariables.load()`, and wrote the results with `json.dumps(..., indent=1)`.

## Tolerance

Both sides find the same blob in every frame. The pixel -> board mapping differs in the last bits between builds (see `../board_calibrator/README.md`), so the positions differ by up to about 1e-5 mm and the speeds by up to about 2e-4 mm/s. The test allows 1e-3 mm and 0.03 mm/s (the same position difference over one frame at 30 frames per second).
