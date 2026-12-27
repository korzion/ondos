# Golden data of the A-T3 checks

`python_target_checks_golden.json` holds made-up platform states and what `check_applied` and `check_rejected` of the
Python runner (`tilting-platform/run_test.py`) say about them. It is read by
`tests/comparison/target_checks_comparison_test.cpp` (issue #293).

| Part | What it holds |
| --- | --- |
| `max_tilt_deg`, `tolerance_deg` | The limits, the same for every case. |
| `cases[].topic`, `target` | The target that was sent. |
| `cases[].states` | The platform states during the stream: source, applied tilt x, applied tilt y. |
| `cases[].applied`, `rejected` | The result of each check: `name`, `ok` and `detail`. |

## How to write it again

After a change of the Python checks, from the repository root:

```
python tilting-platform/cpp/tests/comparison/make_target_checks_golden.py
```

The generator is deleted together with `run_test.py`.
