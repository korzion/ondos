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

On Windows PyPI has no wheel for this `pybullet` version (the physics of TrainEnv), so `pip` builds it from source. Install the Microsoft C++ Build Tools with the workload "Desktop development with C++" before the `pip install` above; WSL works without them.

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
- **AI settings (#68):** the AI plays with the default runtime settings (full tilt scale, no smoothing). With them OutputShaper does not change the command, so it is not called. The C++ Evaluator also plays the AI with `RestingBallPush`, which is on at runtime.

## Training script (`train_models.py`)

Run in `auto-controller/`:

```
python -m ai.train_models                           # train bc and ppo, evaluate both, save the results in ai/models/
python -m ai.train_models --curve [MODEL_VERSION]   # print the learning curve of a saved ppo model (without MODEL_VERSION the newest model); no training
```

The script only calls the parts above, in order, so everyone on the team trains the models with the same procedure in one command. The models themselves need not be bit-identical on every machine (PPO runs in parallel processes); the tests use the saved models.
1. The mazes are all the files of `shared/mazes/`; every episode is played with one of them.
2. The PID Controller plays demonstrations in TrainEnv (`_pid_demonstrations.py`).
3. `BCTrainer` trains the bc model on them.
4. `PPOTrainer` trains the ppo model from the bc model.
5. `Evaluator` plays the D-R1 runs with each model, and the D-R2 cases with each model and with the PID Controller.

The defaults are 300 demonstration episodes, 3 000 000 PPO steps, 100 evaluation runs (D-R1) and 20 comparison cases (D-R2). A full run takes about half an hour on a laptop. Progress is logged (level INFO).

**Saved in the JSON of the models:**
- bc model, `training.source`: `kind`, `episodes`, `kept_episodes`, `seed`, `mazes`, `pid_settings` and `train_env` (the configuration of the demonstrations).
- both models, `evaluation`: `train_env`, `pid_settings`, `d_r1` and `d_r2`.
  - `d_r1`: `scenarios` and `ai`, the report of the model's own runs (D-R1).
  - `d_r2`: `scenarios`, `ai` and `pid`, the reports of the model and of the PID Controller on the same cases (D-R2). They are the first cases of `d_r1`, so with the defaults they are the cases of D-T2.
  - `scenarios` is `{"mazes", "first_seed", "runs"}`; the reports come from `Evaluator.report`.

`--curve` prints the learning curve of a ppo model as a text table: `steps`, `mean_reward`, `mean_episode_steps` and `exit_rate`, at most 20 rows. A longer curve is shown with equally spaced points, the first and the last included. A bc model has no curve; asking for one is an error.

- **Script (#68):** D.5 has no training script among its parts. This file only calls BCTrainer, PPOTrainer and Evaluator in order, so that every member of the team trains the models with the same procedure.
- **One maze (#202):** D.5 trains on "random mazes". `shared/mazes/` has only the demo maze until the other layouts are decided, so for now the models are trained on one maze.
- **Demonstrations without frame drops (#67, #68):** the PID demonstrations are played without frame drops, so that the PID's `dt` is right in every row (IF-08 describes the environment with occasional frame drops). PPO training and the evaluation keep them on.
- **Evaluation results (#68):** D.5 says "evaluation results" for the model's JSON but not their form. Saved are TrainEnv's configuration, the PID settings, the runs of the AI for D-R1, and the AI and the PID on the same cases for D-R2.
- **Evaluation scenarios (#68):** the mazes in turn, and the seeds count up from 1000 (D.5 says "fixed maze/seed pairs" but not which). These seeds are not used in training: the demonstrations seed their environment once with 0, PPO seeds its environments with 0, 1, ... (one per environment), and later episodes go on from those random generators.

## Training in C++ (`cpp/train_models.cpp`)

The same two steps in C++, with the C++ TrainEnv: no Python, PyTorch or Stable-Baselines3. It runs offline, never during a game. Build it with the Release preset; a Debug build with the sanitizers is far too slow for a whole training.

```
cmake --preset linux-gcc-release
cmake --build --preset linux-gcc-release --target train_models
build/linux-gcc-release/auto-controller/cpp/train_models    # trains and evaluates bc and ppo, saves them in ai/models/
```

`--models-dir DIR` saves the models somewhere else, `--training FILE` and `--train-env FILE` use other settings than `config/training.json` and `config/train_env.json`.

| Part | What it does |
| --- | --- |
| `BCTrainer`, `collect_pid_demonstrations` | Step 1: the PID Controller plays, the network learns its commands |
| `PPOTrainer` | Step 2: `PpoPlayer` plays episodes with the network, `PpoUpdater` improves the network with them |
| `Mlp`, `Adam` | The network with its gradient, and the optimizer; written by hand, as the network of the AIController |
| `evaluate_model` | Runs to the exit (D-R1), the comparison with the PID (D-R2) and runs to every possible target |

**Every cell is a target.** The operator can select the target (set_target, IF-07), so the model is trained on every cell but the start cell: PPO draws a random target for each episode, the demonstrations take the targets in turn, one for each episode. `extra_targets` in `config/training.json` makes a target come up more often. With fewer demonstrations than targets only the first ones of the list are used: the 1200 demonstrations of the committed settings are all in the first 20 random mazes, and PPO plays all the mazes.

**Random mazes.** `config/training_mazes/` has 100 mazes with random walls, start and exit cells and the grid of the demo maze (8 x 8 cells of 25 mm). Each was made as a maze without loops, and then every inner wall was taken away with the same chance, which was between 0 and 30 % for each maze. They are not in `shared/mazes/`, because the Python training plays every maze of that folder.

**The committed model.** `ppo-20261228-2` was trained for the platform: 6 deg, 100 to 230 ms and 0.1 to 1.0 mm of noise, as in `config/train_env.json`, with the committed `config/training.json` (30 000 000 PPO steps).

**It cannot be made again with the files of this repository yet.** It was trained in a copy of TrainEnv with three effects that were measured in 54 recorded games of 25 and 27 December and that TrainEnv does not have:

| Effect | Measured on the platform | In the training, drawn for each episode |
| --- | --- | --- |
| Play: a part of the command that does not reach the plate | 1.5 to 2 deg in total | 0 to 2.5 deg |
| The plate leans to one side at the command 0 | up to about 1 deg on each axis | -1.3 to 1.3 deg |
| The tilt that starts a resting ball | mostly 2 to 3 deg, at some places 4 deg | 0.5 to 2.8 deg, in a quarter of the cells up to 1.7 deg more |

**The model needs `RestingBallPush`** (`cpp/src/resting_ball_push.cpp`, on in AI mode). It sees one ball sample at a time, so it cannot know how long the ball has rested, and it does not make a command larger that is too small. The noise of the actions hides this in the training: it starts the ball by chance. The Evaluator plays the AI with the push, as at runtime.

**The `evaluation` in the JSON of this model is older than the push.** It was measured in the copy with the three effects and without the push: 5669 of 6363 runs reached their target. The `train_env` fields of that file do not list the three effects.

Measured in the C++ TrainEnv with the committed `config/train_env.json`, runs that reach the target within 120 s:

| | `ppo-20261228-2` with the push | PID |
| --- | --- | --- |
| Every target of the demo maze, 10 runs each | 629 of 630 | 630 of 630 |
| Exit, 100 runs (D-R1): reached, median time | 100, 16.5 s | 100, 29.1 s |
| `maze-1` to `maze-5`, which no model was trained on: every target, 5 runs each | 1573 of 1575 | 1575 of 1575 |
| 60 other random mazes, which no model was trained on: every target, 2 runs each | 7524 of 7560 | 7560 of 7560 |
| The same runs: within 30 s, median time | 7498, 4.5 s | 7550, 7.4 s |

35 of the 36 runs that end without the target have the same maze and seed: there the model rolls to and fro between two cells.

Measured in the copy with the three effects, runs that end within 30 s. `ppo-20261223-4` plays with its own limit of 4 deg:

| | `ppo-20261228-2` with the push, 6 deg | `ppo-20261223-4`, 4 deg |
| --- | --- | --- |
| Good plate: demo maze and `maze-1` to `maze-5`, every target, 3 runs each | 1134 of 1134 | 968 of 1134 |
| Plate as on the evening of 27 December, the same runs | 1048 of 1134 | 918 of 1134 |

**Set `max_tilt_deg` to 6 on the platform.** The model gives its command as a share of the `max_tilt_deg` of `platform/variables_spec`, and the platform starts with 12. The model has not been tested on the platform yet.

**Watch the first 2 000 000 steps of a training.** The share of episodes that reach the target must stay near 100 %. In two trainings with 6 deg, a `tilt_change_penalty_per_deg2` of 0.001 and a `start_log_std` of -1 it was 50 to 65 % there and almost 0 later: the noise of the actions cost more than an episode in which the plate stays level (#442).

**The formulas are those of Stable-Baselines3.** `cpp/tests/golden/training/` compares the network, the advantages, the PPO updates and behaviour cloning with it. A whole training cannot be compared number by number, because the random numbers differ.

**The same seed gives the same model** with the same build, on any number of threads: every environment has its own random numbers, and the gradients are added in a fixed order. Another compiler rounds differently and gives another model.

Differences from the Python training:
- **A first frame without a route:** with bad luck the noise puts the ball of the first frame outside the grid. The Python training then stops with an error (`_model_env.py`); here another episode is started.
- **Frame drops in the demonstrations:** they stay on, because the C++ TrainEnv reports how long a step lasted, so the PID's `dt` is right.
- **Files:** only `<model_version>.weights.json` and `<model_version>.json` are written, no `.zip`. The C++ AI Controller needs no more; the Python AI Controller cannot load such a model.
- **PPO starts from a saved model** as in Python, but the value network is new: only the policy is in the model file, and behaviour cloning does not train the value network. The action noise starts at 0.12 of the action range, in Python at 0.37.
- **JSON of the models:** `training.source` holds `config/training.json` instead of a list of mazes. `evaluation` is `{"train_env", "first_seed", "mazes"}`; each maze has `d_r1` and `d_r2` as in Python, and `targets` with the runs and the median time for every target.
- **Learning curve:** there is no `--curve`; the curve is printed during the training and saved in the model's JSON. `exit_rate` counts the episodes that ended on the target; Python counts those whose last frame was on it.

## Model files (`models/`)

| File | Content |
| --- | --- |
| `<model_version>.zip` | Only for models trained in Python: Stable-Baselines3 PPO file (`MultiInputPolicy`, the spaces above). A BC model is saved the same way, since PPO starts from its weights (D.5) |
| `<model_version>.json` | `{"model_version", "policy", "observation_scales", "training", "evaluation"}` (`ModelMetadata.to_dict()`); the first three are required |
| `<model_version>.weights.json` | The policy network as JSON, for the C++ AI Controller (no PyTorch at runtime); see below |

`model_version` is `<method>-<YYYYMMDD>-<n>` with method `ppo` (policy `rl`) or `bc` (policy `imitation`). `n` counts the models of one day across both methods (`bc-20261201-1`, then `ppo-20261201-2`). Without a set model_version the newest model (latest date, then highest n) is loaded.

A model that cannot be used is refused with `ModelLoadError`, and the AI Controller keeps the model it had. That covers a missing file, a broken file, a wrong JSON, and another observation or action space.

### Weight file (`weight_export.py`)

```
python -m ai.weight_export [MODEL_VERSION ...]   # in auto-controller/; without a name: the newest model
```

It writes `models/<model_version>.weights.json` and the golden vectors `cpp/tests/golden/mlp/<model_version>_golden.json` (the README there describes the cases). Run it for every new model trained in Python; a test compares the committed files with what the exporter writes. `train_models` of the C++ training writes the weight file itself.

| Field | Content |
| --- | --- |
| `input_keys` | The observation keys in the order the network reads them. It is alphabetical, because Stable-Baselines3 joins a dict observation that way; it is not the order of the observation table above. `target_points_mm` gives 6 numbers, point by point: x, y, x, y, x, y |
| `layers[]` | From the observation to the action. A layer computes `weights · input + biases`, then its `activation` (`tanh` or `none`); `weights` has one row per output of the layer |
| `output_min`, `output_max` | The output of the last layer is limited to this range, and that is the action; the model limits it the same way |

The numbers are float32, written with the fewest digits that read back as the same float32. Only the policy side is exported; the value network and the optimizer state are used in training only. The observation scales are not in the weight file: they stay in `<model_version>.json`, and ObservationBuilder divides by them before the network is asked.

Nothing is written unless the exported network gives the action of `AIController.act()` for every golden case (within 1e-5). A model with another kind of network is refused with `WeightExportError`.

- **Weight file (#312):** D.5 says the weights are exported to JSON for the runtime, but not the file name or its fields. They are the ones above.

The AI tests are not run by CI (`shared-checks.yml` only covers `shared/`); run them locally.
