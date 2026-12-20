# Golden data of VisionVariables

Used by `tests/vision_variables_comparison_test.cpp` (issue #300). Made once with the Python `VisionVariables` (`vision/vision_variables.py`, the definitions of `vision/config/variables.json`) and kept with the way it was made (PORTING.md, section 17, Cut list, item 2).

`python_variables_golden.json` has:

- `first_spec`: the payload of `vision/variables_spec` of a new `VisionVariables.load()`;
- `steps`: 21 calls of `apply(changes)` on that one object, in order. Each step has the `changes`, the names `apply` returned as changed (sorted) and every value after the step;
- `last_spec`: the spec after the last step.

The steps cover:

- values in range, above the maximum and below the minimum;
- a whole-number variable given 3.4, 3.6 and -0.7, and a float variable given a whole number;
- switches;
- the same value again (not changed);
- several values at once;
- names that are not Vision variables (`camera_index`, `request_id`, `no_such_variable`);
- an empty change;
- very small and very large numbers.

How it was made: a Python script (Python 3.11, from the repository root) ran the steps and wrote the result with `json.dumps(..., indent=1)`.

## What is compared

- **Values:** exactly, and a whole number must stay a whole number (`3` is not `3.0`).
- **Spec fields:** every field of every spec entry. The C++ spec leaves out a field without a value (`min`, `max` and `step` of a switch, `choices`), where Python writes `null`; the test reads a missing field as `null`.

## Inputs left out on purpose

On these inputs the C++ version differs by design. `tests/vision_variables_test.cpp` covers them:

- **A value of the wrong type** (`"300"`, `true` for a number, `1` for a switch, NaN): Python ignored only that value and applied the others. The shared Checks rule (`ondos::check_variable_changes`) rejects the whole message, so the reply can say what was wrong (bus fix 2).
- **A whole-number variable given x.5:** Python's `round` rounds half to even (2.5 → 2). The shared rules use `llround`, which rounds half away from zero (2.5 → 3).
