# Golden data of the B run_test comparison test

Used by `run_test/b_tests_comparison_test.cpp` (issue #295). Made once with the Python runner and kept with the way it
was made (PORTING.md, section 17, Cut list, item 2: a generator that only produced data once is deleted, its data
stays).

## File

`python_run_test_golden.json`: for each case, the test, the inputs (`spec`), what
`python glove-controller/run_test.py <TEST-ID> --input <folder>` printed on stdout (the input folder replaced by
`<INPUT>`) and its exit code. Made with Python 3.13 on commit a7dd579.

## The cases (66)

- **The committed captures:** `fixtures/B-T1` … `B-T4` as they are, and the other runs of B-T2 (run 1 and 3) and B-T4
  (run 1), each copied as `capture.log` next to the `.csv` of its fixture folder.
- **The run_test cases of the Python unit tests,** with the arguments of their helpers: `make_logs`
  (`test_bt1_analysis.py`), `b_t2_directory` and `disconnect_log` (`test_bt2_bt3.py`) and `good_capture`
  (`test_bt4.py`). `run_test/b_test_scenarios.cpp` makes the same files from `spec`; `input_fnv1a64` has the FNV-1a
  hash of each file the Python helper wrote, and the test checks that the C++ files have the same bytes.
- **Six more:** a capture of exactly 58 s and one 20 ms shorter (B-T1), the same error line twice (each error is
  listed once, sorted), a B-T3 capture without `gameinfo off`, a B-T2 cases file with `x` as `pattern_id` (the text of
  Python's `int()` in the FAIL line) and a NaN sample in `hold_a` (B-T4: Python's `float()` reads `nan`, the mean is
  NaN and the held check fails).
- Two cases without an input file: the FAIL line names the missing file.

How it was made: a Python script imported the helpers from the test files, wrote each case's files into a temporary
folder (`format_entry` and `\n` line ends, as the tests write them), ran `python glove-controller/run_test.py
<TEST-ID> --input <folder>` with `subprocess.run`, and wrote stdout and the exit code with
`json.dumps(..., indent=1, ensure_ascii=False)`.

## Known differences, on purpose

- **The bytes of the logs are kept.** Python reads them as UTF-8 with `errors="replace"`: a byte that is not UTF-8 in an
  error line is printed as `�` by Python and as the byte by C++. No case covers it.
- **Only ASCII spaces and line ends** (`\n`, `\r`, `\r\n`) separate lines and fields, as in the analyses of #294:
  Python's `splitlines()` and `strip()` also take Unicode spaces and `\v`, `\f`, `\x1c`–`\x1e`, `\x85`.
- **A time with `_`** (`1_0.5`) is read by Python's `float()`, not by C++: the line is skipped.
