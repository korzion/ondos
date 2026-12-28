# Golden data of the C-T5 comparison test

Used by `run_test/c_t5_c_t8_comparison_test.cpp` (issue #309). Made once with the Python runner and kept with the way it was made (PORTING.md, section 17, Cut list, item 2: a generator that only produced data once is deleted, its data stays).

## Files

- `cases/<case>/params.json`: the input folders, 15 cases.
- `python_c_t5_golden.json`: for each case, what `python vision/run_test.py C-T5 --input cases/<case>` printed on stdout (the input folder replaced by `<INPUT>`) and its exit code, made on commit `127dfbf`.

The cases start from `vision/fixtures/C-T5/params.json` **without camera noise** (`noise_sigma` 0): C++ draws the noise with its own random numbers (`tests/camera_frames.h`), so only frames without noise are the same on both sides. The frame times come from Python's random numbers on both sides (`tests/python_random.h`). Each case then changes one thing:

| Case | What changes | Result |
| --- | --- | --- |
| `fixture-without-noise` | nothing: the four clips | PASS, 18 of 18 checks |
| `lost-too-late` | only `long-cover`, `lost_timeout_ms` 300 | FAIL: lost after 300 ms |
| `back-within-no-frame` | only `long-cover`, `back_within_frames` 0 | FAIL: not back in time |
| `short-cover-only` | only `short-cover` | FAIL: the loss is not checked by any clip |
| `cover-close-to-the-timeout` | only `short-cover`, covered for 6 frames | FAIL, with the line that the cover is too close to the timeout |
| `ball-out-of-the-picture` | only `long-cover`, the ball outside the frame | FAIL: the hand never hides the ball |
| `recorded-clip-missing` | `synthetic` null, and the case folder has no clip | FAIL: no clip |
| `hidden-frames-reversed`, `hand-not-gone`, `same-name-twice`, `name-with-a-path`, `hand-colour-too-bright`, `no-synthetic-field`, `unknown-variable`, `no-clips` | an input that cannot be used | one failed inputs check |

How it was made: a Python script wrote each `params.json` with `json.dumps(..., indent=1)`, ran `python vision/run_test.py C-T5 --input <case>` from the repository root with `subprocess.run`, and wrote stdout and the exit code with `json.dumps(..., indent=1, ensure_ascii=False)`.

## Known differences, on purpose

- **Maze scan:** Python plays the clips with a Vision that has no maze scan; the C++ VisionNode always has one, so it may scan the plate by itself while a clip plays. C-T5 reads only `vision/ball`.
- **Error texts other than InputError:** broken JSON or a file that cannot be read give C++'s text in the failed inputs check. No case covers them.
