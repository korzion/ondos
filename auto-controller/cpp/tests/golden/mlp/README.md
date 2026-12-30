# Golden vectors of the AI Controller's network

For the C++ network that reads `auto-controller/ai/models/<model_version>.weights.json` (issue #313): the same observations go to the Python AI Controller and to the C++ network, and the actions must match. Made by the exporter of issue #312, in `auto-controller/`:

```
python -m ai.weight_export [MODEL_VERSION ...]
```

The weight file is described in `auto-controller/ai/README.md` (Model files).

## `<model_version>_golden.json`

One file per model, one case per line.

| Field | What it holds |
| --- | --- |
| `cases[].name` | What the case is |
| `cases[].observation` | The observation as ObservationBuilder gives it, by key: already divided by the scales of the model, which are in `<model_version>.json` (`observation_scales`) and not in the weight file. A single value is a number; `target_points_mm` is three `[x, y]` pairs |
| `cases[].network_input` | The same 12 numbers in the order the network reads them: the `input_keys` of the weight file, `target_points_mm` point by point |
| `cases[].action` | What `AIController.act(observation)` answers: the normalized action `[x, y]`, each in −1…1 |

109 cases per model (`auto-controller/ai/_golden_cases.py`):

- 1 observation of zeros.
- 8 situations of a game, built with `ObservationBuilder.build()`: at rest at the start, rolling along the route, rolling away from it, a fast ball, tilt and previous command at 4 degrees, one route point left (the observation repeats it), at rest on the target, route points far from the ball.
- 100 random observations: `numpy.random.default_rng(0)`, standard normal values times 0.3, 1, 3 and 10 in turn. In a game the values are near ±1; the larger ones drive the output of the last layer past ±1, so the files also hold clipped actions.

The files of the two models of 1 December were made on commit `af36e76` with the package versions of `auto-controller/ai/requirements.txt`:

| Model | Cases with a clipped action | Values at −1 | Values at +1 |
| --- | ---: | ---: | ---: |
| `bc-20261201-1` | 29 | 18 | 13 |
| `ppo-20261201-2` | 43 | 26 | 23 |

`ppo-20261223-4` and `ppo-20261228-2` were trained in C++ and have no `.zip`, so the exporter cannot read them. Their files were made from the weight files: the weights were loaded into a PyTorch network (float32), which gave the actions for the same 109 observations:

| Model | Cases with a clipped action | Values at −1 | Values at +1 |
| --- | ---: | ---: | ---: |
| `ppo-20261223-4` | 69 | 35 | 49 |
| `ppo-20261228-2` | 24 | 13 | 11 |

The C++ network must give the same action within 1e-5. Stable-Baselines3 computes in float32, and another order of the sums or another `tanh` changes the last digits: a plain double-precision reader of the weight files differs by at most 5.1e-7 on these cases. A wrong weight, input order or activation, or a missing limit, differs by far more.

Not in the golden data: non-finite observation values. ObservationBuilder refuses them before the network is asked.
