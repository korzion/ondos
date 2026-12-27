# D-T2 AI vs PID

Requirement: D-R2

**Method:** Same 20 maze/seed cases.

**Pass if:** AI success rate ≥ PID success rate and AI median time < PID median time on the same 20 cases (both reported).

```
python run_test.py D-T2
python run_test.py D-T2 --input <folder with your own params.json>
```

The C++ version has the same test, with the same inputs and checks (`auto-controller/cpp/run_test/d_t1_d_t2.cpp`):

```
build/<preset>/auto-controller/cpp/run_test D-T2
build/<preset>/auto-controller/cpp/run_test D-T2 --input <folder with your own params.json>
```

It needs no Python, torch or PyBullet. Use a Release build: it takes about 8 s, and more than a minute with the sanitizers, so `ctest` runs it only in the builds without them.

## Inputs

`params.json`

| Field | Meaning |
| --- | --- |
| `maze_file` | Maze file (`maze_file.schema.json`): a name in this folder, or a path from the repository root such as `shared/mazes/demo.json` |
| `model_version` | A model of `ai/models/`, for example `ppo-20261201-2`; `null` is the newest model |
| `first_seed` | Seed of the first case; the next cases count up by one |
| `cases` | How many cases both controllers play |
| `pid_settings` | The four gains of the PID Controller: `pid_kp_deg_per_mm`, `pid_ki_deg_per_mm_per_s`, `pid_kd_deg_per_mm_s` and `pid_integral_limit_deg` |

## What the test does

The test loads the saved model and builds the PID Controller from `pid_settings`. Both play the same cases in TrainEnv with `Evaluator` (the same code that evaluates the models after training), and the test computes their success rates and median times itself, from the result of each run, and compares them. The time limit and `max_tilt_deg` come from `ai/config/train_env.json` and are the same for both; a run that does not reach the exit in time counts as the time limit (D-R2). The test needs no broker and no other module. It needs torch, stable-baselines3 and PyBullet (`ai/requirements.txt`). With the default values it takes about 20 s on a laptop.

The output shows a report for each controller: success rate, median time, mean wall hits and mean tilt change, with the model version, the maze and the seeds that were used, so an edited `params.json` can be seen in the result.

The numbers differ a little between machines (measured in Python with the first values of `ai/config/train_env.json`, 4 deg and 70 to 130 ms: an AI median time of 11.27 s, 11.19 s and 10.40 s on three machines, with the PID at 27.87 s, 27.70 s and 27.87 s), so they need not equal the report in the model's JSON, which has the numbers of the machine that trained the model.

**C++ and Python.** The same seed gives another episode in C++, because its random numbers are not numpy's (`cpp/tests/golden/train_env/README.md`), so single cases differ and only the totals can be compared. The newest model in C++ is `ppo-20261227-2`; Python does not see it, because it has no `.zip` (`ai/README.md`, "Training in C++"). Measured in C++: `ppo-20261227-2` 20 of 20 with a median time of 15.80 s, PID 20 of 20 with 28.96 s. In C++ the time and the PID's `dt` also count dropped frames, as at runtime; Python does not see them (1 % of the frames).

**In Python this test fails with the newest Python model.** `ppo-20261201-2` was trained with 4 deg and 70 to 130 ms. With the tilt limit and the latency of the platform, now in `ai/config/train_env.json`, it reaches the exit in 19 of 20 cases and the PID in all 20. The C++ test is the one that checks the model of the game.

ASSUMPTION (#68): D-T2 says "same 20 maze/seed cases" but not which. The seeds count up from `first_seed`. With the default values they are the first 20 seeds of the evaluation that `ai/train_models.py` saves in the JSON of the models (`ai/README.md`, "Training script"). `first_seed` is 1000, above every seed that the Python training uses; the C++ training used these seeds in other mazes (`fixtures/D-T1/README.md`).

ASSUMPTION (#68): `pid_settings` are the default gains of `AutoControllerApp` at the time the models were trained. If those defaults change later, this file does not change with them.

ASSUMPTION (#68): D-T2 does not name its maze. Step 5 of the demo says "on the demo maze", and `maze_file` points to it.

### What can be edited

Every value in `params.json`, for example another `model_version` (such as the bc model), other seeds, fewer cases or other PID gains, or use another folder with `--input DIR`.

**To see a FAIL:** copy this folder, set `model_version` to `bc-20261201-1`, and run with `--input <copy>`. The bc model is slower than the PID, so the median time check fails.
