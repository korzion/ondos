# Golden data of the C-T8 comparison test

Used by `run_test/c_t5_c_t8_comparison_test.cpp` (issue #309). Made once with the Python runner and kept with the way it was made (PORTING.md, section 17, Cut list, item 2: a generator that only produced data once is deleted, its data stays).

## Files

- `cases/<case>/params.json`: the input folders, 13 cases. The maze files are those of `vision/fixtures/C-T8/`, named by their path from the repository root.
- `python_c_t8_golden.json`: for each case, what `python vision/run_test.py C-T8 --input cases/<case>` printed on stdout (the input folder replaced by `<INPUT>`) and its exit code, made on commit `127dfbf`.

The cases start from `vision/fixtures/C-T8/params.json` **without camera noise** (`noise_sigma` 0), as those of `../c_t5/`. Each case then changes one thing:

| Case | What changes | Result |
| --- | --- | --- |
| `move-and-close` | only the scenarios `move-wall` and `close-exit` | PASS, 13 of 13 checks |
| `swap-and-hand-only` | only `swap-plate` and `hand-only` | PASS, 13 of 13 checks |
| `detection-off` | only `detection-off` | PASS, 6 of 6 checks |
| `hand-within-too-short` | only `move-wall`, `hand_within_s` 0.05 | FAIL: `hand_present` too late |
| `start-never-scanned` | only `move-wall`, `edit_clear_time_s` 5 | FAIL: the clip is not usable |
| `recorded-clip-missing` | `synthetic` null, and the case folder has no clip | FAIL: no clip |
| `hand-frames-reversed`, `read-maze-during-the-hand`, `start-not-in-the-list`, `no-hand-frame`, `detection-not-a-bool`, `same-name-twice`, `no-scenarios` | an input that cannot be used | one failed inputs check |

How it was made: as `../c_t5/README.md` says, with C-T8.

## What the comparison does not compare

Python played the clips in real time, with the edit detection in its own thread. The C++ test plays them on the fakes' virtual clock with EditMonitor in the loop, because threads do not follow that clock. So the test replaces on both sides:

- the id of a new scan, which holds the local time (`scan-20261227-182039`);
- the measured delay of `hand_present` and the time without routes;
- the number of routes after the new scan.

Everything else, each PASS and FAIL included, must be the same.

## Known differences, on purpose

- **When `read_maze` is sent** (detection off): as in `../c_t4/README.md`.
- **Error texts other than InputError:** broken JSON or a file that cannot be read give C++'s text in the failed inputs check. No case covers them.
