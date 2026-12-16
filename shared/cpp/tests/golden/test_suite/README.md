# Golden data of the TestSuite comparison test

Used by `tests/testing/test_suite_comparison_test.cpp` (issue #259). The data was made once with the old Python runner and is kept here with the way it was made (PORTING.md, section 12: a generator that only produced data once is deleted, its data stays).

## `python_runner_golden.json`

What `shared/testing/runner.py` printed, on the commit this file was added in, for eight small tests (`X-T1` … `X-T8`) run in 15 ways.

| Part | What it holds |
| --- | --- |
| `scenarios` | One run of `TestSuite.main(argv)` each: `argv`, what the operator typed (`stdin`), everything printed on stdout, the exit code, and whether anything went to stderr. The repository path of this folder is replaced by `<GOLDEN>`. |
| `loads` | What `TestContext.load_json`, `load_jsonl` and `load_csv` returned for the files in `module/fixtures/X-T7/`. |

The tests and the 15 runs are written out again in C++ in the comparison test, so the test shows what each scenario does. They cover: all checks pass, one check fails, no checks, not implemented, a missing input file, a checklist answered `y`, ` N `, ` Y` and `yes`, the three input readers, `--input` with another folder, an unknown test id, `--list`, no test id, `--list` with a test id, and three usage errors (`--port abc`, an unknown option, two test ids).

How it was made: a Python script defined the same eight tests with `shared.testing.TestSuite` on `module/run_test.py`, called `suite.main(argv)` for each scenario with stdout, stderr and stdin redirected, caught `SystemExit` for the exit code, and wrote the results with `json.dumps(..., indent=1, ensure_ascii=False)`.

## Input files

- `module/fixtures/X-T7/data.json`, `lines.jsonl`, `table.csv`: inputs of `X-T7`. `lines.jsonl` has blank lines and a CRLF line end; `table.csv` has CRLF line ends, a quoted comma, a doubled quote, a line break inside quotes, an empty line, a short row, an empty field and text after a closing quote.
- `other-inputs/data.json`: the folder given with `--input` to `X-T8`.

## Known differences, on purpose

- **Usage errors:** the exit code (2) and that the text goes to stderr are compared, not the wording: it is argparse's in Python.
- **A short CSV row:** Python's `csv.DictReader` gives `None` for the missing field; a C++ row holds an empty text. The comparison test reads `None` as an empty text. A row longer than the header is an error in C++ (Python puts the extra fields under the key `None`).
- **An error inside a test** (an exception other than a missing input file): Python prints a traceback; C++ prints one `FAIL` line with the error and `<TEST-ID>: FAIL`, exit code 1.
- **New in C++:** `needs_hardware(reason)` prints `  SKIP  needs hardware: <reason>` and `<TEST-ID>: NEEDS HARDWARE`, exit code 3 (PORTING.md section 11). A test id added twice throws `std::invalid_argument`; Python kept the last one.
- **Checklist without an operator** (stdin closed): Python stops with `EOFError`; C++ counts the item as not confirmed (FAIL).
