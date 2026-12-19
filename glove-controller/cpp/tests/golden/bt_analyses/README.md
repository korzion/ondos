# Golden data of the B-T1…B-T4 analyses comparison test

Used by `bt_analyses_comparison_test.cpp` (issue #294). Generated once from the Python reference implementations (`glove-controller/tools/bt1_analysis.py` … `bt4_analysis.py` and `session_log.py`) on the commit this file was added in; the one-off generator script is not committed (PORTING.md, section 17, Cut list, item 2).

## `python_bt_analyses_golden.json`

| Part | Cases | What it holds |
| --- | ---: | --- |
| `bt1_cases` | 3 | The committed `fixtures/B-T1/` capture (`glove.log`, `receiver.log`), a synthetic capture with 32-bit `micros()` wraparound, `txfail`, duplicates, repeated `tx`, unmatched echoes, garbled lines and `err` lines, and an empty capture. |
| `bt2_cases` | 4 | All three committed `fixtures/B-T2/` captures (`capture.log`, `other-runs/run1-capture.log`, `other-runs/run3-capture.log`) with `haptic_cases.csv`, plus a synthetic capture covering clock wraparound, wrong-pattern `haptic_rx`/`motor_on`, receiver lines, out-of-range case markers, unrun cases and errors. |
| `bt3_cases` | 3 | The committed `fixtures/B-T3/capture.log`, a synthetic capture covering the quiet window, extra patterns, rx gaps and errors, and a capture without `gameinfo off`. |
| `bt4_cases` | 3 | Both committed `fixtures/B-T4/` captures (`capture.log`, `other-runs/run1-capture.log`), plus a synthetic capture covering early/late `motor_on,4`, uncalibrated samples, garbled `rx` lines, glove `rx` lines, empty phases and errors. |

The C++ analyses must produce the exact same counts, flags, strings and floating-point numbers (`EXPECT_DOUBLE_EQ`).
