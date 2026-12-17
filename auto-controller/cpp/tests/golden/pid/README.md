# Golden data of the PID and OutputShaper comparison test

Used by `pid_comparison_test.cpp` (issue #310). The data was made once with the Python classes and is kept here with the way it was made (PORTING.md, section 17, Cut list, item 2: a generator that only produced data once is deleted, its data stays).

## `python_pid_golden.json`

Inputs and the outputs of `PIDController` (`auto-controller/pid_controller.py`) and `OutputShaper` (`auto-controller/output_shaper.py`), on the commit this file was added in. One step and one output per line.

| Part | What it holds |
| --- | --- |
| `pid_sequences` | The six D-T5 sequences of `fixtures/D-T5/sequences.json`, with `dt_s` already computed from `timestamp_s` as AutoControllerApp does (`null` for the first sample and the first after a reset). Then three random sequences (seed 310, 120 steps each) with saturation, `dt_s` that is missing, negative or longer than `CONTROLLER_INPUT_MAX_AGE_MS`, resets, live gain changes (`{"gains": ...}`) and `max_tilt_deg` changes. |
| `shaper_cases` | Two random sequences (80 steps each) of actions with `max_tilt_deg` from 0 to 8, `action_smoothing_pct` from −20 to 120 or left out, and resets. |

`outputs[i]` is `[target_tilt_x_deg, target_tilt_y_deg]` for step `i`, or `null` for a step that only resets or changes the controller.

The C++ classes must give the same numbers (`EXPECT_DOUBLE_EQ`, 4 ULP). Refused inputs (NaN, infinity, negative `max_tilt_deg`) are not here; the unit tests check them.
