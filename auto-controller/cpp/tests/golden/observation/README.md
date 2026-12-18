# Golden data of the ObservationBuilder and action scaling comparison test

Used by `observation_comparison_test.cpp` (issue #311). The data was made once with the Python classes and is kept here with the way it was made (PORTING.md, section 17, Cut list, item 2: a generator that only produced data once is deleted, its data stays).

## `python_observation_golden.json`

Inputs and outputs of `ObservationBuilder.build()` (`auto-controller/ai/common/observation_builder.py`) and `to_target_tilt_deg()` (`ai/common/action_scaling.py`), on commit `02dd6b5`, in the `ondos-ai` environment (package versions of `auto-controller/ai/requirements.txt`). One case per line.

| Part | What it holds |
| --- | --- |
| `observation_cases` | 124 cases. The 8 situations of `ai/_golden_cases.py` with each of three scale sets: the defaults (also the scales of the two models of 1 December), the scales of `test_observation_builder.py` (100, 10, 50) and odd divisors (333.3, 7.7, 41.3). Then 100 random cases (`random.Random(311)`): values of random sign and size from 0.01 to 1000 mm or mm/s (tilts up to 20°), routes of 1, 2, 3 or 4 points (4 is cut to 3), the scale sets in turn. |
| `observation_cases[].observation` | What Python gives: each float32 value written as the exact double of that float32 |
| `action_cases` | 60 random cases: action −1.5…1.5 per axis, `max_tilt_deg` 0–15, `tilt_scale_pct` 0–150, and the target tilt in degrees |

The C++ classes must give the same numbers: the observation exactly (both divide in double and round to float32 once), the target tilt within 4 ULP (`EXPECT_DOUBLE_EQ`). Refused inputs (empty route, NaN, infinity) are not here; the unit tests check them.
