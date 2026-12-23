# Golden data of the training comparison test

Used by `training_comparison_test.cpp`. The data was made once with Stable-Baselines3 2.9.2, PyTorch 2.15.0 (CPU) and the Python classes `BCTrainer` and `PPOTrainer` in `auto-controller/ai/`, and is kept here with the way it was made (PORTING.md, section 17, Cut list, item 2: a generator that only produced data once is deleted, its data stays).

## `python_training_golden.json`

The networks are small (hidden layers of 8 and 6), and every update uses all rows as one batch, so the order of the rows does not matter. Random inputs come from numpy's `default_rng` with the seeds 1 (`forward`), 3 (`advantages`), 4 (`behaviour_cloning`), 24 and 12 (`ppo_updates`). `weights` has one row per output, as in the weight files of `ai/models/`.

| Part | What it holds |
| --- | --- |
| `input_keys` | The order of the observation values in the network input |
| `forward` | 6 observations and actions: the mean action, the value and the logarithm of the probability of the action |
| `advantages` | `RolloutBuffer.compute_returns_and_advantage` for 2 environments of 12 steps; one has an episode end in the middle, the other one in the middle and one at the last step |
| `ppo_updates` | `PPO.train()` on 24 rows, twice with only the value network and then 3 times with everything, as the warm-up of `PPOTrainer` does it. In `small gradients` the gradient stays below `max_grad_norm`; in `limits reached` it is shortened, and many actions are outside the clip range. After each stage: the parameters, and the gradient of the last update as Adam got it |
| `behaviour_cloning` | `BCTrainer.fit` on 20 rows for 5 epochs: the parameters after it and the loss on the 2 rows that were kept out |

The gradients are compared as well as the parameters, because Adam divides by the size of the gradient: a wrong factor in a loss would hardly be seen in the parameters.

## Tolerance

| Compared | Tolerance | For comparison |
| --- | --- | --- |
| Parameters after PPO | 1e-6 | one update changes a parameter by up to 1e-4 |
| Parameters after BC | 1e-5 | one update changes a parameter by up to 1e-3 |
| Gradients | 1e-6 | their length is limited to 0.5 |
| Everything else | 1e-5 | the values are around 1 |

Both sides calculate in float32 but add the numbers in another order, so the last digits differ.

**Not compared:** a whole training. numpy, PyTorch and C++ draw other random numbers from the same seed, so the models differ; they are compared by how well they play (`evaluation` in the model's JSON).
