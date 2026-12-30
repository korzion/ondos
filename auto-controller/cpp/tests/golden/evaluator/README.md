# Golden data of the Evaluator comparison test

Used by `evaluator_comparison_test.cpp` (issue #320). The data was made once with the Python classes in `auto-controller/ai/` (PyBullet 3.2.7, PyTorch) and is kept here with the way it was made (PORTING.md, section 17, Cut list, item 2: a generator that only produced data once is deleted, its data stays).

## `python_evaluator_golden.json`

`pid_settings` are the gains of `fixtures/D-T2/params.json`. Random inputs come from Python's `random.Random(320)`.

| Part | What it holds |
| --- | --- |
| `scripted` | 9 episodes of `Evaluator.run` on a scripted TrainEnv: the PID Controller, `bc-20261201-1` and `ppo-20261201-2`, each with an episode of 40 steps that ends on the exit, one of 40 steps that ends at the time limit while the ball is hidden, and one of a single step. `state` is `[x_mm, y_mm, vx_mm_s, vy_mm_s, tilt_x_deg, tilt_y_deg]`; states, routes of 1 to 3 points and wall hits are random, and now and then some steps in a row have no route. `actions_deg` are the actions the Python Evaluator gave, one per step, with the level plate in the steps without a route. Every step lasts `step_dt_s`. |
| `runs` | 8 runs of the PID Controller in the real TrainEnv with seed 1: `CORRIDOR` (1 × 4) and `ROOM` (3 × 3) of `ai/tests/test_train_env.py` until the exit, and the 6 files of `shared/mazes/` for 2 s. The config is `ai/config/train_env.json` with every random range set to its nominal value, no noise, no occlusions and no frame drops, so Python and C++ draw nothing that differs. `max_tilt_deg` was 4 and `latency_ms` 100 (70 to 130) then; the test uses these values, also for `scripted`, because the file was changed later (#442). |
| `reports` | 3 times `Evaluator.report`, for 1, 4 and 7 random runs. |

## Tolerance

Commands and the tilt change of the PID: 1e-12 deg; of the AI: 1e-5 deg, because PyTorch computes the network in float32 and the C++ AIController in double. Runs and reports: 1e-9. Flags and wall hits must be equal.

**Why the runs are short.** The two sides are bit-identical until the last bits of the filtered velocity differ (about 1e-14 mm/s, the shared BallFilter). The PID passes this on to the plate, and at the next wall contact Bullet's solver, which stops at a residual threshold, makes about 1e-4 mm of it. On the demo maze the two paths are more than 1 mm apart after 6 s, so whole runs cannot be compared one by one. For the same reason the Python observation was kept in double for `runs` (it is rounded to float32 for Gymnasium; the C++ TrainEnv gives doubles), and the AI is compared on the scripted episodes only.

**Not compared one by one:** runs with random values (numpy's generator cannot be repeated in C++, see `../train_env/README.md`). D-T1 and D-T2 play them. Dropped frames are left out on purpose: the Python Evaluator does not see them, the C++ one counts them in `time_s` and in the PID's `dt`.

**MSVC:** `runs` is skipped there, as the ball path of TrainEnv (`../train_env/README.md`, Tolerance).
