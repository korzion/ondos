# Golden data of the B-T1…B-T4 analyses comparison test

Used by `bt_analyses_comparison_test.cpp` (issue #294). Generated once from the Python reference implementations (`glove-controller/tools/bt1_analysis.py` … `bt4_analysis.py` and `session_log.py`) at commit `6a42514` (the base `main` commit PR #408 was branched from); the one-off generator script is not committed (PORTING.md, section 17, Cut list, item 2).

## `python_bt_analyses_golden.json`

| Part | Cases | What it holds |
| --- | ---: | --- |
| `bt1_cases` | 3 | The committed `fixtures/B-T1/` capture (`glove.log`, `receiver.log`), a synthetic capture with 32-bit `micros()` wraparound, `txfail`, duplicates, repeated `tx`, unmatched echoes, garbled lines and `err` lines, and an empty capture. |
| `bt2_cases` | 4 | All three committed `fixtures/B-T2/` captures (`capture.log`, `other-runs/run1-capture.log`, `other-runs/run3-capture.log`) with `haptic_cases.csv`, plus a synthetic capture covering clock wraparound, wrong-pattern `haptic_rx`/`motor_on`, receiver lines, out-of-range case markers, unrun cases and errors. |
| `bt3_cases` | 3 | The committed `fixtures/B-T3/capture.log`, a synthetic capture covering the quiet window, extra patterns, rx gaps and errors, and a capture without `gameinfo off`. |
| `bt4_cases` | 3 | Both committed `fixtures/B-T4/` captures (`capture.log`, `other-runs/run1-capture.log`), plus a synthetic capture covering early/late `motor_on,4`, uncalibrated samples, garbled `rx` lines, glove `rx` lines, empty phases and errors. |

The C++ analyses must produce the exact same counts, flags, strings and floating-point numbers (`EXPECT_DOUBLE_EQ`).

## Deliberate differences from Python

- Only ASCII whitespace is stripped and split (`\r\n`, `\n`, `\r`); Python's `strip()` and `splitlines()` also handle Unicode whitespace and `\x1c`–`\x1f`.
- Underscore separators in integers (e.g. `int("1_000")`) are accepted by Python but rejected here.
- A CSV row with a missing trailing cell becomes an empty string and throws `std::invalid_argument`, whereas Python's `csv.DictReader` supplies `None` and raises `TypeError`.
- With a repeated CSV header column, C++ uses the first occurrence (`emplace`), whereas Python uses the last one.
- Python 3.12+ uses compensated summation in `sum()`; `bt4` uses plain floating-point addition (matches within `EXPECT_DOUBLE_EQ` on all captures).
