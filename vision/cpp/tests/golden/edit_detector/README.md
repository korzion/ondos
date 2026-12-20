# Golden data of EditDetector

Used by `tests/edit_detector_comparison_test.cpp` (issue #305). Made once with the Python `EditDetector` (`vision/edit_detector.py`) and kept with the way it was made (PORTING.md, section 17, Cut list, item 2: a generator that only produced data once is deleted, its data stays).

## Files

The frames are the inputs: both detectors read the same PNG files (160 x 120, the rectified copy of C.5).

| Files | Made by Python with |
| --- | --- |
| `maze.png`, `maze-moved-wall.png`, `hand.png`, `hand-in-shade.png`, `ball-sized-blob.png`, `noise-0..2.png`, `maze-colour.png`, `hand-colour.png`, `blob-on-centre.png`, `wide-blob-on-centre.png`, `blob-on-exit.png`, `wall-top-1/+0/+1.png`, `dark-grey-floor.png`, `bright-marker.png` | the frame helpers of `vision/tests/test_edit_detector.py` (black floor, white walls, a grey hand or blob; plate 200 x 200 mm) |
| `maze-exit-20.json`, `maze-thick-walls.json` | `shared/interfaces/examples/maze_file.json` with the exit at (20, -20) mm, radius 20 mm; with 12 mm walls |
| `camera-still-0..3.png`, `camera-shadow-0..3.png`, `camera-hand-0..2.png`, `camera-ball-0..3.png` | `camera_frames.camera_frame(maze-1, synthetic plate, CameraPose(rotation 3°, perspective 0.0003 /mm))` with the ball, a hand shadow (× 0.6) or a hand (BGR 150, 170, 200) where the name says, `BoardCalibrator.rectify(frame, (160, 120))`; the still frames with camera noise (sigma 2) |
| `maze-1.json` | `maze_layouts.all_mazes()[0]` |
| `python_edit_detector_golden.json` | The steps and what Python gave, see below |

`python_edit_detector_golden.json` has four scenarios: the fake plate (a long run through the cases of the unit tests: start-up, hands, a moved wall, noise, hidden markers, the variables changed, the ball mask, `set_maze` with the exit and thick walls, a tilted wall top), the fake plate with a marker square, a hand before the first maze, and the camera frames of the synthetic plate with its four marker squares. Each scenario has the plate size, the marker squares, the variables at the start (the defaults of `VisionVariables`) and its steps: `update` (frame, `markers_found`, ball position), `clock` (advance the fake clock, which starts at 100 s), `set_maze`, `mark_scanned` and `variables` (a change). After each step it has the observation (`state`, `reason`, `is_rescan_due`) and, for an update that compared two frames, `areas_mm2`: the moving area and the bright blob area of that check.

How it was made: a Python script (OpenCV 4.14.0 from pip, the version of `vcpkg.json`) drew the frames, wrote them with `cv2.imwrite` and read them back, ran the steps on `vision.edit_detector.EditDetector` with `VisionVariables.load()` and a fake clock, and wrote the results with `json.dumps(..., indent=1)`. The areas are not public in Python: the script wrapped `_check_playfield` and computed them with the module's own `_motion_mask`, `_bright_blob_mask` and `_area_px`.

## Tolerance

None for the states; the areas are pixel counts times the pixel area and must be equal (1e-9 mm²). The images are the same on both sides, so OpenCV's blur, threshold and opening give the same pixels.
