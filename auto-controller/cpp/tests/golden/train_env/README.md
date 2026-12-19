# Golden data of the TrainEnv comparison test

Used by `train_env_comparison_test.cpp` (issue #317). The data was made once with the Python classes in `auto-controller/ai/` (PyBullet 3.2.7, numpy) and is kept here with the way it was made (PORTING.md, section 17, Cut list, item 2: a generator that only produced data once is deleted, its data stays).

## `python_train_env_golden.json`

Inputs and outputs of the Python classes, on the commit this file was added in. Mazes are named by their file in `shared/mazes/` (`{"file": ...}`) or written out (`{"json": ...}`); the written-out ones are `ROOM` (3 × 3) and `CORRIDOR` (1 × 4) of `ai/tests/test_train_env.py`. The config is `ai/config/train_env.json`. Random inputs come from `numpy.random.default_rng(317)`.

| Part | What it holds |
| --- | --- |
| `config` | `load_train_env_config().to_dict()`, the values saved with a model. |
| `gravity` | 20 rows `[tilt_x_deg, tilt_y_deg, gx, gy, gz]` of `gravity_in_plate_frame_m_s2`: 9 chosen tilts (level, ±4 deg on each axis, mixed signs, beyond the limit) and 11 random ones in ±4.5 deg. |
| `walls` | `_wall_segments` of the 6 maze files and of `ROOM` and `CORRIDOR` (8 mazes), `[is_along_x, centre_x_mm, centre_y_mm]` in the Python order. |
| `tilt_actuator` | 2 `TiltActuator` cases (60 deg/s with 100 ms, 25 deg/s with 130 ms), 200 physics steps of 1/240 s each. A command `["command", t_s, x_deg, y_deg]` comes every 8th step and at random (5 %) with a target in ±6 deg; every step is `["advance", t_s, dt_s, tilt_x_deg, tilt_y_deg]` with the tilt after it. |
| `plate_world` | 3 `PlateWorld` runs, one row per physics step: `[tilt_x_deg, tilt_y_deg, x_mm, y_mm, vx_mm_s, vy_mm_s, new_contacts]`, where `new_contacts` is the sorted list `[is_along_x, centre_x_mm, centre_y_mm, vx_before, vy_before]` of the walls the ball started to touch. 1: `maze-1` with the nominal values from its start cell, tilt `(3 sin(1.3 t), 2.5 cos(0.7 t))`, 480 steps. 2: `ROOM` with friction 0.005 and restitution 0.36 from (3, −2) mm, tilt x ±4 deg every half second and y 1.5 deg, 480 steps (bounces). 3: `CORRIDOR` with friction 0.002 and restitution 0 from (−37.5, 1) mm, tilt (4, −0.5) then (4, 0.5) deg, 360 steps. |
| `episodes` | 4 `TrainEnv` episodes on the deterministic path: `reset(seed=1, options={"maze": ..., "randomize": False})` with `noise_std_mm` nominal 0, `occlusion_rate_per_s` 0 and `frame_drop_chance` 0 (`config_changes`). 1: `maze-1`, 120 random actions in ±5 deg (beyond `max_tilt_deg`, so the limit is used). 2: `CORRIDOR`, action (4, 0) until it ends on the exit. 3: `ROOM`, a P controller towards the first route point until it ends on the exit. 4: `ROOM` with `time_limit_s` 2, actions ±3 deg in x every 10 steps and −2 deg in y, until the time limit. |

Each episode has the reset (`ball`, `tilt_deg`, `env_params`, `target_points_mm`) and one entry per step: the action, `ball` = `[x_mm, y_mm, vx_mm_s, vy_mm_s, is_visible, is_predicted]` of the filtered estimate and `tilt_deg` as doubles (the Python observation gives them as float32), `reward`, `terminated`, `truncated` and the step info. `wall_hits` are `[row, col, wall_side, impact_speed_mm_s]`, sorted by side and speed, because Python lists the walls of one physics step in set order.

## Tolerance

On Linux with gcc, Bullet 3.25 in double precision gives exactly the ball path of PyBullet 3.2.7 (Bullet 3.26; the two differ only in code for bodies with links, which TrainEnv does not use). The filtered velocities differ by a few units in the last place (the shared BallFilter) and the reward by about 1e-17. The test allows 1e-6 mm, mm/s and deg for the ball and 1e-8 for the reward. Config values, gravity, walls and the actuator are compared with `EXPECT_DOUBLE_EQ` (4 ULP); flags, cells, route distances and the number of wall hits must be equal.

**MSVC:** vcpkg builds Bullet on Windows with `/fp:fast` (Bullet's own default, `USE_MSVC_FAST_FLOATINGPOINT`), so the compiler may reorder its arithmetic. The constraint solver stops at a residual threshold and the ball bounces off walls, so these small differences grow: in the first CI run on Windows the PlateWorld path was 0.0002 mm off after 38 physics steps, and in the episodes with many wall hits the ball ended up to 3 mm and 8 mm/s away from PyBullet's, once in the next cell. So on MSVC the two tests that compare the ball path (`PlateWorldComparison.SameBallPathAndWallContactsAsPyBullet`, `TrainEnvComparison.SameEpisodesAsPythonOnTheDeterministicPath`) are skipped with this reason; the Linux job runs them. Every other comparison and every unit test runs on Windows too. Training runs on Linux (PORTING.md, section 7); a model trained on Windows would see slightly different ball paths for the same seed.

## Not compared

Paths that draw random numbers (randomised parameters, noise, occlusions, frame drops, a random maze file or start cell): numpy's generator cannot be repeated in C++, so the C++ TrainEnv uses its own (`TrainRandom`), and the unit tests in `train_env_test.cpp` check these paths by their effect, as the Python tests do.
