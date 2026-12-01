# D-T1 AI in training environment

Requirement: D-R1

**Method:** 100 runs on the demo maze, fixed seeds.

**Pass if:** ≥ 95 reach the exit within 120 s.

```
python run_test.py D-T1
python run_test.py D-T1 --input <folder with your own params.json>
```

## Inputs

`params.json`

| Field | Meaning |
| --- | --- |
| `maze_file` | Maze file (`maze_file.schema.json`): a name in this folder, or a path from the repository root such as `shared/mazes/demo.json` |
| `model_version` | A model of `ai/models/`, for example `ppo-20261201-2`; `null` is the newest model |
| `first_seed` | Seed of the first run; the next runs count up by one |
| `runs` | How many runs are played |
| `min_reached_exit` | How many runs must reach the exit for the test to pass |

## What the test does

The test loads the saved model, plays every run in TrainEnv with `Evaluator` (the same code that evaluates the models after training) and counts the runs that reach the exit itself, from the result of each run. The time limit and `max_tilt_deg` come from `ai/config/train_env.json`; a run that does not reach the exit in time counts as the time limit (D-R2). The test needs no broker and no other module. It needs torch, stable-baselines3 and PyBullet (`ai/requirements.txt`). With the default values it takes about 35 s on a laptop.

The check shows how many runs reached the exit, their median time, the model version, the maze and the seeds that were used, so an edited `params.json` can be seen in the result.

The numbers differ a little between machines (measured: a median time of 11.00 s on two machines and 10.98 s on a third), so they need not equal the report in the model's JSON, which has the numbers of the machine that trained the model.

ASSUMPTION (#68): D-T1 says "fixed seeds" but not which. The seeds count up from `first_seed`. With the default values they are the seeds of the evaluation that `ai/train_models.py` saves in the JSON of the models (`ai/README.md`, "Training script"). `first_seed` is 1000, above every seed that the training uses, so the models did not train on these runs.

### What can be edited

Every value in `params.json`, for example another `model_version` (such as the bc model), other seeds or fewer runs, or use another folder with `--input DIR`.

**To see a FAIL:** copy this folder, set `min_reached_exit` to `101`, and run with `--input <copy>`.
