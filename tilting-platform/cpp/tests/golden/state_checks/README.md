# Golden data of the A-T4 checks

`python_state_checks_golden.json` holds made-up arrivals and what `check_fields`, `check_rate` and `check_gaps` of the
Python runner (`tilting-platform/run_test.py`) say about them. It is read by
`tests/comparison/state_checks_comparison_test.cpp` (issue #293).

| Part | What it holds |
| --- | --- |
| `window`, `min_rate_hz`, `max_gap_ms` | The time watched and the limits, the same for every case. |
| `not_json` | The text that stands for a payload that is not JSON. |
| `cases[].arrivals` | Per message: the time it arrived and the message. |
| `cases[].checks` | The three results: `name`, `ok` and `detail`. |

## How to write it again

After a change of the Python checks, from the repository root:

```
python tilting-platform/cpp/tests/comparison/make_state_checks_golden.py
```

The generator is deleted together with `run_test.py`.

## What is not compared

The text of the first wrong message (after `; first:`): the Python and the C++ checks of a message word it differently.
