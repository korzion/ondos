# Golden data of OverlayRenderer

Used by `tests/overlay_renderer_comparison_test.cpp` (issue #306). Made once with the Python `OverlayRenderer` (`vision/overlay_renderer.py`), and kept with the way it was made (PORTING.md, section 17, Cut list, item 2: a generator that only produced data once is deleted, its data stays).

## Files

`python_overlay_renderer_golden.json` has the camera pose of every frame (`pose`) and the inputs of the 7 cases (`cases`). `<case>.png` is the image Python's `draw()` gave for it, before the JPEG encoding.

| Case | What it shows |
| --- | --- |
| `maze-route-and-distances` | maze-1 with its start cell, the ball seen and measured, its route, the distance map; `calibrate()` ran, so the error on the image is not 0 |
| `on-exit-hits-and-differing-walls` | maze-2, the ball predicted on the exit (filled), three wall hits, two differing walls |
| `failed-scan-without-a-maze` | no maze, "scan failed: exit_hidden", the ball lost: its route is given but not drawn |
| `one-marker-hidden` | maze-3; marker 2 is covered in the second frame, so the last homography is kept and the markers are red |
| `markers-never-seen` | a grey frame: only the note |
| `large-frame` | maze-4 in a frame of 1920 x 1440, scaled down to 640 x 480 |
| `grey-frame` | maze-5 in a frame with one channel |

The camera frames are not stored. Both sides draw them with `camera_frames.camera_frame(maze, synthetic plate, pose)`, without noise; `frame`, `frame_scale` and `covered_centre_px` say what is changed on them.

How it was made: a Python script (OpenCV 4.14.0 from pip, the version of `vcpkg.json`) gave each frame to a `BoardCalibrator` of the synthetic plate, called `show_wall_hits` and then `draw` of an `OverlayRenderer` with the default variables and a fixed clock, and wrote the image with `cv2.imwrite`. The distance map and the route of `maze-route-and-distances` are those of Python's `PathPlanner`.

The pose was chosen among 400 random ones: every drawn point is at least 0.0027 px away from the middle between two pixels. The homographies of both sides differ by about 3e-5 px, so no point is rounded to another pixel.

## Tolerance

One grey level per channel, for the rounding of the resize. No pixel may differ by more.
