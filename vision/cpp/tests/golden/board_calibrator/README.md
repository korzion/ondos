# Golden data of BoardCalibrator

Used by `tests/board_calibrator_comparison_test.cpp` (issue #301). Made once with the Python `BoardCalibrator` (`vision/board_calibrator.py`) and kept with the way it was made (PORTING.md, section 17, Cut list, item 2: a generator that only produced data once is deleted, its data stays).

## Files

The frames are the inputs: both calibrators read the same PNG files.

| File | Made by Python with |
| --- | --- |
| `flat.png` | `draw_frame(real plate, tilted_board_to_pixel())` of `vision/tests/test_board_calibrator.py`: the 4 markers of `vision/config/vision_config.json` on grey, camera 400 mm above the plate, focal length 560 px |
| `flat-turned.png` | the same, the plate turned by 25° and moved by (12, -8) mm |
| `tilt-2-0.png` | tilted 2° around x |
| `tilt-0.5-0.5.png` | tilted 0.5° around x and 0.5° around y |
| `tilt-3-m2-turned.png` | tilted 3° around x and -2° around y, turned by 15°, moved by (20, 10) mm |
| `one-hidden.png` | tilted 1.5° around x, marker 2 not drawn |
| `all-hidden.png` | no marker drawn |
| `narrow-lens.png`, `narrow-lens-tilt-2.png` | flat, and tilted 2° around y, with a focal length of 1.3 × 560 px (a lens narrower than the nominal 60°) |
| `camera-default.png` | `camera_frames.camera_frame(maze-1, synthetic plate)` (colour, `vision/tests/synthetic_plate_config.json`) |
| `camera-posed.png` | `camera_frame(maze-1, synthetic plate, CameraPose(14, -9, 4°, 0.0004 /mm), Lighting(gain 0.8, offset 10, blur 0.8 px), ball_mm=(30, -20))` |
| `rectified-*.png` | `rectify(frame, (208, 156))` after the step that names it |
| `real_plate_config.json`, `synthetic_plate_config.json` | Frozen copies of `vision/config/vision_config.json` and `vision/tests/synthetic_plate_config.json` as they were when the data was made. The real plate is still being tuned (`vision/README.md`, "Open for the team"); the comparison test reads these copies, so a change of the live files does not break it. The unit tests read the live file. |
| `python_calibrator_golden.json` | The steps and what Python gave, see below |

`python_calibrator_golden.json` has three scenarios, each a new calibrator with the configuration it names (one of the two copies above), then steps: `update` or `calibrate` on a frame. For each step it has what the call returned (`returned`, or the text of the `NotCalibratedError` in `error`) and the state after it: `is_calibrated`, `markers_found`, `reprojection_error_mm`, `camera_height_mm`, `plate_tilt_deg`, `is_plate_level` and, while calibrated, `to_board_mm` of `pixels` and `to_image_px` of `board_mm`. The steps cover a failed calibration, the tilt after calibrate, 31 frames without markers (the hold of 30 frames runs out), calibrating again on a tilted plate, and a lens narrower than the nominal field of view. When the level limit went from 1° to 2.5°, `is_plate_level` was set again from `plate_tilt_deg` in the four steps between the two limits; no other value changed.

How it was made: a Python script (OpenCV 4.14.0 from pip, the version of `vcpkg.json`) drew the frames with the functions above, wrote them with `cv2.imwrite`, ran the steps on `vision.board_calibrator.BoardCalibrator` and wrote the results with `json.dumps(..., indent=1)`.

## Tolerance

The marker corners that OpenCV finds differ in the last bits between builds (about 2e-5 px between pip's opencv-python and OpenCV built from source), so the numbers differ by up to about 3e-5. The test allows 1e-3 (mm, px, degrees), far below the 3 mm of C-R1. `rectify` samples in 1/32 pixel steps, so the slightly different homography moves a few samples at sharp edges to the next step: at most 0.1 % of the values of a rectified image may differ.
