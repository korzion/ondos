# Golden data of the C-T2 comparison test

Used by `run_test/c_t2_comparison_test.cpp` (issue #301). Made once with the old Python runner and kept with the way it was made (PORTING.md, section 17, Cut list, item 2: a generator that only produced data once is deleted, its data stays).

## Files

- `cases/<case>/params.json` (and `game.jsonl` for the cases with a recording): the input folders, 20 cases.
- `python_c_t2_golden.json`: for each case, what `python vision/run_test.py C-T2 --input cases/<case>` printed on stdout (the input folder replaced by `<INPUT>`) and its exit code.

The cases start from `vision/fixtures/C-T2/params.json` and change one thing each:

| Case | What changes |
| --- | --- |
| `fixture` | nothing (the synthetic recording: seed 54, 60 s at 30 per s, 12–30 ms) |
| `synthetic-too-old`, `broken-limit` | ages up to 45 ms; the limit 25 ms (the broken version of the fixture README): FAIL |
| `synthetic-short`, `synthetic-one-line`, `synthetic-largest-seed` | another seed, length and rate; 0 s (one line, no rate printed); the seed 2147483647 at 29.97 per s |
| `recording`, `recording-too-old` | a recording with a header, blank lines, another topic and five `vision/ball` lines (one 0 ms, integer ages); the limit equal to one age |
| `recording-replayed`, `recording-without-balls` | one line written by `replay`; no `vision/ball` line |
| `both-null`, `missing-min-duration`, `missing-synthetic`, `missing-seed` | an input that cannot be used: one failed inputs check |
| `negative-seed`, `fraction-seed`, `slow-camera`, `range-of-one`, `limit-as-text`, `negative-duration` | a field with a wrong value |

How it was made: a Python script wrote each `params.json` (and recording) with `json.dumps(..., indent=1)`, ran `python vision/run_test.py C-T2 --input <case>` from the repository root with `subprocess.run`, and wrote stdout and the exit code with `json.dumps(..., indent=1, ensure_ascii=False)`.

## Known differences, on purpose

- **Error texts other than a missing field and InputError:** broken JSON, a recording that cannot be read and a recording line without `msg`, `writer` or `frame_age_ms` give C++'s text in the failed inputs check (Python: `JSONDecodeError: …`, `FileNotFoundError: …`, or a traceback for the missing fields). No case covers them.
- **The synthetic recording** is checked against the `vision/ball` schema with the generated message checks, not jsonschema: a range of ages that the schema refuses gives `InputError: the synthetic vision/ball message is not valid: …` instead of `ValidationError: …`.
