# Golden data of the maze layouts and synthetic camera frames

Used by `tests/test_frames_comparison_test.cpp` (issue #298). Made once with the old Python code and kept with the way it was made (PORTING.md, section 17, Cut list, item 2: a generator that only produced data once is deleted, its data stays).

The plate of the frames is `vision/tests/synthetic_plate_config.json` (the C tests' synthetic plate: 300 mm, four 35 mm DICT_4X4_50 markers outside the maze, 640 x 480 frames).

## Files

| File | Made by Python with |
| --- | --- |
| `scene-maze-6.png` | `maze_layouts.scene(maze-6)` |
| `scene-maze-1-parallax-ball.png` | `scene(maze-1, camera_height_mm=400, ball_mm=(12.5, 37.5))` |
| `scene-maze-3-moved-exit.png` | `scene(maze-3, exit_mm=(-62.5, 12.5), exit_side_mm=10, ball_mm=(-37.4, -61.9), ball_hsv=BALL_HSV_PAST_ZERO)` |
| `frame-maze-6.png` | `camera_frames.camera_frame(maze-6, config)` |
| `frame-maze-2-pose-light-ball.png` | `camera_frame(maze-2, config, CameraPose(12, -8, 3°, 0.0004 /mm, 1.3 px/mm), Lighting(gain 0.8, offset 10, blur 1.2 px), ball_mm=(0, 0))` |
| `frame-maze-6-relit.png` | `apply_lighting(frame-maze-6, Lighting(gain 1.3, offset -20))` |
| `mask-hand.png` | `polygon_mask(hand_polygons_mm((30, -20)), config, frame shape, the pose above)` × 255 |
| `mask-disc.png` | `polygon_mask([outline_mm((-40, 55), 7, 7)], config, frame shape)` × 255 |
| `python_frames_golden.json` | The inputs of the images above (`scenes`, `frames`, `masks`), the six mazes of `maze_from_text`, `inner_wall_segments(maze-1)`, `image_size_px()`, `to_px()` of three points, `bgr_of()` of the exit and ball colours, `board_to_pixel_matrix()` of the pose above and `hand_polygons_mm((30, -20))` |

How it was made: a Python script (OpenCV 4.14.0 from pip, the version of `vcpkg.json`) called the functions of `vision.tests.maze_layouts` and `vision.tests.camera_frames` with the inputs saved in `python_frames_golden.json`, wrote the images with `cv2.imwrite` and the numbers with `json.dumps(..., indent=1)`.

## Tolerance

The C++ images matched the Python ones pixel for pixel on Linux (gcc, OpenCV 4.14.0). The test still allows a difference of 1 level in at most 0.1 % of the values (pixels × channels), because sin and cos (hand outline) and the interpolation of `warpPerspective` may differ in the last bit between builds (MSVC, vcpkg). The masks have only 0 and 255, so a pixel at a polygon edge that flips differs by 255: for them at most 0.1 % of the pixels may differ, with no limit on the level.

## Known differences, on purpose

- **Noise** (`noise_sigma`) uses C++'s random numbers (`std::mt19937` with `std::normal_distribution`), not numpy's, so noisy images differ from Python's and between compilers. No golden image has noise; the unit tests check that the noise follows the seed and has its sigma.
- **Python's `round()`** (halves to the even neighbour) is kept with `std::nearbyint` in the default rounding mode: positions of the drawn rectangles and discs depend on it.
