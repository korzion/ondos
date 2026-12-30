# D-T1 AI in training environment

Requirement: D-R1

**Method:** 100 runs on the demo maze, fixed seeds.

**Pass if:** ≥ 95 reach the exit within 120 s.

```
python run_test.py D-T1
python run_test.py D-T1 --input <folder with your own params.json>
```

The C++ version has the same test, with the same inputs and check (`auto-controller/cpp/run_test/d_t1_d_t2.cpp`), and also reports other targets:

```
build/<preset>/auto-controller/cpp/run_test D-T1
build/<preset>/auto-controller/cpp/run_test D-T1 --input <folder with your own params.json>
```

It needs no Python, torch or PyBullet. Use a Release build: it takes about half a minute, and several minutes with the sanitizers, so `ctest` runs it only in the builds without them.

## Inputs

`params.json`

| Field | Meaning |
| --- | --- |
| `maze_file` | Maze file (`maze_file.schema.json`): a name in this folder, or a path from the repository root such as `shared/mazes/demo.json` |
| `model_version` | A model of `ai/models/`, for example `ppo-20261201-2`; `null` is the newest model |
| `first_seed` | Seed of the first run; the next runs count up by one |
| `runs` | How many runs are played |
| `min_reached_exit` | How many runs must reach the exit for the test to pass |
| `other_targets` | C++ only, may be left out: cells other than the exit (`target_cells`) that the model and the PID Controller (`pid_settings`, as in D-T2) also play as the target, `runs_per_target` runs each, from `first_seed` |

## What the test does

The test loads the saved model, plays every run in TrainEnv with `Evaluator` (the same code that evaluates the models after training) and counts the runs that reach the exit itself, from the result of each run. The time limit and `max_tilt_deg` come from `ai/config/train_env.json`; a run that does not reach the exit in time counts as the time limit (D-R2). The test needs no broker and no other module. It needs torch, stable-baselines3 and PyBullet (`ai/requirements.txt`). With the default values it takes about 35 s on a laptop.

The check shows how many runs reached the exit, their median time, the model version, the maze and the seeds that were used, so an edited `params.json` can be seen in the result.

The numbers differ a little between machines (measured in Python with the first values of `ai/config/train_env.json`: a median time of 11.00 s on two machines and 10.98 s on a third), so they need not equal the report in the model's JSON, which has the numbers of the machine that trained the model.

**C++ and Python.** The same seed gives another episode in C++, because its random numbers are not numpy's (`cpp/tests/golden/train_env/README.md`), so single runs differ and only the totals can be compared (measured with `ppo-20261201-2` and the first values of `ai/config/train_env.json`, 4 deg and 70 to 130 ms: 100 of 100 runs in both, a median time of 10.94 s in C++ and 11.00 s in Python). The C++ time also counts dropped frames, which Python does not see (1 % of the frames).

**The newest model is not the same in both.** `ppo-20261228-2` was trained in C++ and has no `.zip`, so Python does not see it and plays `ppo-20261201-2`, which was not trained for the tilt limit and the latency of the platform (`ai/README.md`, "Training in C++"). In C++ the AI plays with `RestingBallPush`, as at runtime. Measured with these values: 100 of 100 runs in both, with a median time of 16.48 s in C++ and 11.36 s in Python.

**Other targets.** The operator can select another target than the exit, so the C++ test also shows how the model plays other targets, with the PID Controller on the same runs beside it. They do not decide the test, because D-R1 is about the exit, and a cell that cannot be played in the maze is only named. A target is reached when the ball stays within `exit_radius_mm` of the centre of its cell, as for a target selected in the Control Station. The six cells of the fixture are the two corners that are neither the start nor the exit, and the four cells in the middle. Measured, runs that reach the target of 5 (`ppo-20261201-2` was trained with one exit only, `ppo-20261228-2` with every cell):

| Target (row, col) | (0, 0) | (7, 7) | (3, 3) | (3, 4) | (4, 3) | (4, 4) |
| --- | --- | --- | --- | --- | --- | --- |
| `ppo-20261228-2` | 5 | 5 | 5 | 5 | 5 | 5 |
| `ppo-20261201-2` | 5 | 4 | 0 | 0 | 5 | 0 |
| PID | 5 | 5 | 5 | 5 | 5 | 5 |

ASSUMPTION (#68): D-T1 says "fixed seeds" but not which. The seeds count up from `first_seed`. With the default values they are the seeds of the evaluation that `ai/train_models.py` saves in the JSON of the models (`ai/README.md`, "Training script"). `first_seed` is 1000, above every seed that the Python training uses, so its models did not train on these runs. The C++ training of `ppo-20261228-2` used the seeds 1 to 1200 for its demonstrations, so it has seen the platform values of these seeds, but in other mazes. With the seeds 7000 to 7099, which it did not use, the result is the same: 100 of 100 runs, a median time of 16.25 s.

### What can be edited

Every value in `params.json`, for example another `model_version` (such as the bc model), other seeds or fewer runs, or use another folder with `--input DIR`.

**To see a FAIL:** copy this folder, set `min_reached_exit` to `101`, and run with `--input <copy>`.
