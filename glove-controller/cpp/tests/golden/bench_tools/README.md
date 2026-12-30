# B bench tools golden data

Used by `bench_tools_comparison_test.cpp` (issue #296). Generated once from the Python reference tools
(`glove-controller/tools/line_joiner.py`, `bench_session.py`, and `capture_serial.py`) at commit `24bbb49`
(the `main` commit this PR branched from); the one-off generator script is not committed (PORTING.md, section 17,
Cut list, item 2).

## Contents of `python_bench_tools_golden.json`

- `line_joiner_cases`: single-line, empty, split CRLF, multi-step, and unfinished-piece inputs with `LineJoiner.add`
  outputs.
- `utf8_cases`: raw byte arrays (ASCII, valid UTF-8, invalid single byte, truncated multi-byte, overlong, surrogate)
  decoded with Python's `decode("utf-8", errors="replace")`.
- `drivers`: exact `ask`/`note`/`send`/`wait` call sequences emitted by `run_b_t1`, `run_b_t2` (on the B-T2 fixture
  CSV and on custom long-duration cases), `run_b_t3`, and `run_b_t4`.
- `b_t1_split`: `capture.log` input and resulting `glove.log` / `receiver.log` from `write_b_t1_logs`.
- `capture_serial`: raw serial byte chunks and the exact output file content and line count produced by
  `capture_serial.py`.
