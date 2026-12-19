# Golden data of the C-T6 simulation

Used by `tests/c_t6_simulation_comparison_test.cpp` (issue #307). Made once with `vision/fixtures/C-T6/simulate_game.py` and kept with the way it was made (PORTING.md, section 17, Cut list, item 2: a generator that only produced data once is deleted, its data stays).

## Files

- `python_c_t6_golden.json`:
  - `games`: `_game_frames(random.Random(seed), maze.json, min_hit_speed_mm_s, duration_s)` for seed 243 / 20 s / 30 mm/s (every frame), seed 58 / 60 s / 30 mm/s (every 30th frame) and seed 7 / 5 s / 100 mm/s (every frame). Each saved frame is `[index, t_s, x_mm, y_mm, vx_mm_s, vy_mm_s]`; `hits` are all the hits of the game (`t_s` rounded to 1 ms, `wall_side`), `frame_count` the number of frames.
  - `clips`: `write_synthetic_clip` on the synthetic plate (`vision/tests/synthetic_plate_config.json`) for the synthetic clip of the fixture (`game_s` 20, `still_s` 0.7, seed 243) and a short one (`game_s` 2, `still_s` 0.1, seed 9), both with `noise_sigma` 0: the hits, the number of frames, the frame rate and which frames are saved.
- `fixture-frame-*.png`, `short-frame-*.png`: the first, middle and last frame of each clip.

How it was made: a Python script (OpenCV 4.14.0 from pip, the version of `vcpkg.json`) loaded `simulate_game.py` by its path as `run_test.py` does, called `_game_frames` directly and `write_synthetic_clip` with `vision.tests.clip_helpers.write_clip` replaced by a function that keeps the frames, wrote the frames with `cv2.imwrite` and the numbers with `json.dumps(..., separators=(",", ":"))`. The clips have no noise: the camera noise of the C++ clips comes from C++'s random numbers and differs on purpose.

## Tolerance

The game uses Python's random numbers on both sides (`PythonRandom` in C++), and the physics runs the same double operations in the same order: the hits must be equal, the positions and speeds equal to 1e-6 (`sin` of the C library may differ in the last bit). The frames: 1 level in at most 0.1 % of the values; locally they were the same pixel for pixel.
