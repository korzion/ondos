# A-T2 glove_checks golden data

Used by `glove_checks_comparison_test.cpp` (issue #293). Generated once from the Python A-T2 reference helpers in
`tilting-platform/run_test.py` at commit `24bbb49` (the `main` commit this PR branched from); the one-off generator
script is not committed (PORTING.md, section 17, Cut list, item 2).

## Contents of `python_glove_checks_golden.json`

- `expected_tilt_cases`: inputs and Python `_a_t2_expected_tilt` outputs across deadzone, gain, sign, and clamp bounds.
- `fixture_cases`: valid `fixtures/A-T2/glove_data.json` plus five invalid configs checked by `_validate_a_t2_fixture`.
- `extract_cases`: `platform/variables_spec` observations checked by `_extract_a_t2_params`.
- `scenarios`: eight simulated 3-step A-T2 runs (`compliant`, `timing_offset`, `post_settle_drift`, `imu_over_bound`,
  `e_stop_active`, `glove_disconnected`, `wrong_platform_mode`, `invalid_glove_schema`) with pass/fail and error counts
  from `_check_a_t2_safety`, `_check_a_t2_state`, and `_check_a_t2_tracking`.
