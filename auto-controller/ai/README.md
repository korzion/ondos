# auto-controller/ai

Everything in module D that is only about the AI (D.5):

- `common/` – ObservationBuilder and the action scaling: one implementation used in training and in the AI Controller
- `models/` – model files named by model_version `<method>-<YYYYMMDD>-<n>` (e.g. ppo-20261201-2), each with a small JSON beside it
- `requirements.txt` – pinned package versions for Learning and the AI Controller
- AIController, TrainEnv (IF-08), RecordingReader, BCTrainer, PPOTrainer, Evaluator

The runtime parts shared by AI and PID (AutoControllerApp, PIDController, OutputShaper) live outside this folder.

## Setup and tests

`auto-controller/` is on `sys.path` (it holds `run_test.py`), so this folder is imported as the package `ai` (`from ai.ai_controller import AIController`).

```
pip install -e ".[dev]"                                                       # repository root: shared library
pip install torch==2.15.0 --index-url https://download.pytorch.org/whl/cpu    # CPU build is enough (Linux default wheel has CUDA)
pip install -r auto-controller/ai/requirements.txt
python -m pytest auto-controller/ai/tests                                     # unit tests of the AI part
```

On Windows `pip` builds `pybullet` (the physics of TrainEnv) from source, which needs the C++ build tools; WSL works without them.

## Observation (`common/`, used in training and at runtime)

`ObservationBuilder(scales).build(ball, tilt, previous_action, targets)` returns a dict of float32 arrays. The inputs may be plain Python or NumPy numbers and arrays. The keys are the bus field names (IF-08) and every value is divided by its scale:

| Key | Shape | From | Divided by |
| --- | --- | --- | --- |
| `vx_mm_s`, `vy_mm_s` | (1,) | vision/ball | `velocity_mm_s` |
| `tilt_x_deg`, `tilt_y_deg` | (1,) | platform/state (measured tilt) | `tilt_deg` |
| `target_tilt_x_deg`, `target_tilt_y_deg` | (1,) | the previous command, in degrees (0, 0 after a reset) | `tilt_deg` |
| `target_points_mm` | (3, 2) | plan/route points **minus the ball position**; a shorter route repeats its last point | `target_offset_mm` |

**`previous_action`:** the previous command in degrees.
- At runtime it is the last **published** target tilt (after `to_target_tilt_deg` and OutputShaper).
- In training it is the action the environment received.
- After a reset it is (0, 0); when to reset is decided by AutoControllerApp (#62).

`ObservationBuilder.observation_space()` is the matching `gymnasium.spaces.Dict`. The trainers use it, so a model fits the AI Controller.

## Action (`common/action_scaling.py`)

The network outputs a normalized action in `ACTION_SPACE = Box(-1, 1, (2,), float32)`; every model is trained with this space. `to_target_tilt_deg(action, max_tilt_deg, tilt_scale_pct)` turns it into `target_tilt_x_deg`, `target_tilt_y_deg`. Training and runtime use this same function:

| Where | Steps |
| --- | --- |
| Runtime | `AIController.act()` → `to_target_tilt_deg(action, max_tilt_deg, tilt_scale_pct)` → `OutputShaper.shape()` (final bounds, smoothing) |
| Training | the model's action → `to_target_tilt_deg(action, max_tilt_deg, FULL_TILT_SCALE_PCT)` → `TrainEnv.step()` |

`TrainEnv.step()` takes the action in **degrees**, ±max_tilt_deg, as IF-08 defines it. The trainers build the observation and scale the action in one internal helper (`_model_env.py`), with the two functions above.

## Learning (`bc_trainer.py`, `ppo_trainer.py`)

| Step (D.5) | Class | Use |
| --- | --- | --- |
| 1 Imitation | `BCTrainer(observation_scales, seed, epochs, batch_size, learning_rate)` | `fit(observations, actions, source)`, then `save(models_dir)` gives `bc-<YYYYMMDD>-<n>` |
| 2 PPO | `PPOTrainer(mazes, start_model_version, models_dir, env_count, seed, warmup_steps, config)` | `train(total_steps)`, then `save()` gives `ppo-<YYYYMMDD>-<n>` |

Only the first argument of `BCTrainer` and the first two of `PPOTrainer` are needed; the others have starting values in the code.

**Rows of `fit`:** an observation as ObservationBuilder builds it, and the command given in that situation as a normalized action (-1...1).
- PID demonstrations: the PID Controller plays episodes in TrainEnv and each of its samples is one row; the label is the PID command (`_pid_demonstrations.py`). The rows are used directly, they are not written to a recording file first. Only episodes that reach the exit are kept.
- Recorded glove games (after integration) come from RecordingReader; the label is the applied tilt.
- `source` says where the rows come from; it is saved in the model's JSON (`training.source`).
- The PID's `dt` in the demonstrations is the frame period of the episode (`step_dt_s`); TrainEnv does not report the time of each frame.
- The last tenth of the rows is not trained on; the loss on it (mean squared error of the action) is saved as `training.validation_loss`.

**`train`:** copies of TrainEnv run in parallel processes; every episode has one of `mazes` and random physics.
- The model starts with the weights and the observation scales of `start_model_version` (a step 1 model).
- A step 1 model has no trained value network, so during the first `warmup_steps` only the value network learns. It has no trained action noise either; the noise starts at 0.37 of the action range.
- `config` is TrainEnv's configuration (`config/train_env.json` when it is not given).
- The processes start with "spawn" (the only way on Windows), so a script that calls `train` needs `if __name__ == "__main__":`. One line is logged per rollout (`logging`, level INFO).
- After every rollout one point of the learning curve is kept (mean reward, mean episode length, share of episodes that reached the exit); the curve, the settings and TrainEnv's configuration are saved in the model's JSON (`training`).

**Without a route** (ball not visible) the model is not asked: the plate is levelled until the route is back, and the previous command starts from (0, 0) again, as in AutoControllerApp. An episode that ends without a route gives the last observation again.

`save` writes the two files of the next section and returns the model_version; the number `n` is the next one of the day. `PPOTrainer.save()` without a folder writes beside the start model.

## Evaluation (`evaluator.py`)

`Evaluator(config)` compares the AI Controller and the PID Controller on fixed scenarios in TrainEnv. `config` is TrainEnv's configuration (`config/train_env.json` when it is not given). A scenario is a `(maze, seed)` pair.

| Method | Returns |
| --- | --- |
| `run(controller, scenarios)` | one dict per scenario: `maze_id`, `seed`, `reached_exit`, `time_s`, `wall_hits` (the number of all the wall hits of the run), `tilt_change_deg`; `TypeError` for a controller that is not an `AIController` or a `PIDController` |
| `report(runs)` | `{"runs", "reached_exit", "success_rate" (a ratio, 0...1), "median_time_s", "mean_wall_hits", "mean_tilt_change_deg"}`; `ValueError` for no runs |

`controller` is an `AIController` with a loaded model or a `PIDController`. Both play the same scenarios with the same TrainEnv configuration and the same time limit, so their reports can be compared. The PID Controller must be built with the `max_tilt_deg` of that configuration; another value is refused with a `ValueError`.

- **Time (#68):** TrainEnv does not report the time, so `time_s` is the number of frames times `step_dt_s`; a dropped frame is not seen, for both controllers. A run that does not reach the exit counts as `time_limit_s` (D-R2).
- **Tilt smoothness (#68):** D.5 does not define it. `tilt_change_deg` is the mean absolute change between successive commands; lower is smoother. The first command, and the first one after frames without a route, is compared with the level plate, as in AutoControllerApp.
- **PID `dt` (#68):** the frame period of the episode (`step_dt_s`), as in the PID demonstrations; frame drops stay on, so both controllers play under the same conditions.
- **AI settings (#68):** the AI plays with the default runtime settings (full tilt scale, no smoothing). With them OutputShaper does not change the command, so it is not called.

## Model files (`models/`)

| File | Content |
| --- | --- |
| `<model_version>.zip` | Stable-Baselines3 PPO file (`MultiInputPolicy`, the spaces above). A BC model is saved the same way, since PPO starts from its weights (D.5) |
| `<model_version>.json` | `{"model_version", "policy", "observation_scales", "training", "evaluation"}` (`ModelMetadata.to_dict()`); the first three are required |

`model_version` is `<method>-<YYYYMMDD>-<n>` with method `ppo` (policy `rl`) or `bc` (policy `imitation`). `n` counts the models of one day across both methods (`bc-20261201-1`, then `ppo-20261201-2`). Without a set model_version the newest model (latest date, then highest n) is loaded.

A model that cannot be used is refused with `ModelLoadError`, and the AI Controller keeps the model it had. That covers a missing file, a broken file, a wrong JSON, and another observation or action space.

The AI tests are not run by CI (`shared-checks.yml` only covers `shared/`); run them locally.
