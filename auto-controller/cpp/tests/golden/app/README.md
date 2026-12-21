# Golden vectors of AutoControllerApp

Comparison trace generated from `auto-controller/auto_controller_app.py` (and `auto-controller/ai/common/observation_builder.py`) on commit `dc3108a` for model `ppo-20261201-2` (issue #314). It was recorded via a one-off Python driver that stubs `shared.bus` and `gymnasium.spaces` and evaluates the exported `.weights.json` layers directly; the driver script is not kept in the repository (`docs/porting/PORTING.md`, cut list item 2).

## `auto_controller_app_golden.json`

| Field | What it holds |
| --- | --- |
| `model_version` | Loaded AI model version (`ppo-20261201-2`) |
| `initial_emitted` | Initial `ai/variables_spec` and `pid/variables_spec` messages emitted by `start()` |
| `steps[].name` | Step description |
| `steps[].kind` | Either `"msg"` (bus input delivery) or `"tick"` (status evaluation) |
| `steps[].at_s` | Synthetic clock timestamp in seconds |
| `steps[].topic` | Input topic when `kind == "msg"` |
| `steps[].msg` | Full IF-03/04/05/06/07 input JSON payload when `kind == "msg"` |
| `steps[].emitted` | Ordered list of `{topic, fields}` messages published by Python `AutoControllerApp` |

The trace covers PID control (`simple` mode, ball-first and route-first pairs, live `cs/variables/pid` updates), mode switching to AI (`ai` mode with `ppo-20261201-2`), transit grace during `tick()` while `plan/route` is in flight, live `cs/variables/ai` updates (`action_smoothing_pct` and `tilt_scale_pct`), `e_stop` gating, and `ball_lost` after staleness.

Comparison tolerances:
- `control/target_tilt` within `1e-9` deg
- `ai/target_tilt` within `1e-5` deg (float32 network evaluation vs float64 C++ matrix multiply)
- Exact match on `ai/status`, `ball_seq`, `maze_id`, `model_version`, and `variables_spec` variable values.
