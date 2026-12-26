# Golden data of the C-T9 tests

Used by `run_test/c_t9_test.cpp` (issue #305). Made once with the Python runner on commit `29748bc` with Python 3.13 and OpenCV 4.14.0, and kept with the way it was made (PORTING.md, section 17, Cut list, item 2: a generator that only produced data once is deleted, its data stays).

## `python_c_t9_golden.json`

| Field | What it holds |
| --- | --- |
| `frames` | Six frames of the synthetic clip of `vision/fixtures/C-T9/params.json`, made by `_c_t9_synthetic_frame` of `vision/run_test.py` with `noise_sigma` 0, at 0.5 s and 3 s (the plate still) and 4.1, 5.7, 8.25 and 16.9 s (tilted, with the ball and the shadow); the PNGs are in `frames/` |
| `arrival_times_s` | The 990 arrival times of that clip (`jittered_arrival_times_s` with `random.Random(61)`) |
| `cases[].params` | The `params.json` of a case |
| `cases[].stdout`, `cases[].exit_code` | What `python vision/run_test.py C-T9 --input <case>` printed (the input folder replaced by `<INPUT>`) and its exit code |
| `cases[].whole_output` | true: every line is compared; false: a played clip (below) |

11 cases:

- 2 play a short synthetic clip (3 s still, 5 s of play at 15 frames per second): one passes, one fails `vision/edit_state published the whole time` with `max_edit_state_gap_s` 0.5.
- 8 have a `params.json` that cannot be used: a negative seed, a tilt period of 0, a shadow gain above 1, no `fps_hz`, no clips, a clip name with a path, a `vision_config` that is not a name, an unknown variable.
- 1 names a recorded clip that is not there.

How it was made: a Python script imported `vision/run_test.py`, wrote the frames with `cv2.imwrite` and the arrival times as they came, wrote each case's `params.json` into a temporary folder, ran the runner from the repository root with `subprocess.run` and saved the result with `json.dumps(..., indent=1, ensure_ascii=False)`.

## What is compared

- **Frames:** the C++ frame of the same time and index, without noise: at most 1 level apart in at most 0.1 % of the values, the tolerance of the frames of #298.
- **Arrival times:** the same numbers.
- **An input that cannot be used:** every line and the exit code.
- **A played clip:** the header, every PASS / FAIL line without its detail, the result and the exit code. Python played the clip in real time and the C++ test plays it on the virtual clock of the fakes, with EditMonitor in the loop (threads do not follow that clock), so the times in the details and the counts of `edit_state` are not compared.

## Known differences, on purpose

- **The camera noise** of the synthetic frames is C++'s (`camera_frames.cpp`), not numpy's, so a C++ clip is not Python's clip pixel for pixel.
- **Error texts:** a `maze_file` that is not a text, or that cannot be loaded, and a broken `params.json` fail the same check with C++'s own text. No case covers them.
- **`seed`** is read as a whole number of at least 0 and given to PythonRandom as 0 … 2^32 − 1; Python took any size.
