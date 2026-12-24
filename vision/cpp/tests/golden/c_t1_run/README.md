# Golden data of the C-T1 comparison test

Used by `run_test/c_t1_comparison_test.cpp` (issue #303). Made once with the old Python runner on commit `571d402` and kept with the way it was made (PORTING.md, section 17, Cut list, item 2: a generator that only produced data once is deleted, its data stays). The golden data of the sheet and the simulated clips is in `../c_t1/`.

## `python_c_t1_run_golden.json`

| Field | What it holds |
| --- | --- |
| `sheet` | `vision/fixtures/C-T1/sheet.json` without its comment: the sheet of every case that has none of its own |
| `cases[].params`, `cases[].sheet` | The `params.json` and, when it differs, the `sheet.json` of the case |
| `cases[].stdout`, `cases[].exit_code` | What `python vision/run_test.py C-T1 --input <case>` printed (the input folder replaced by `<INPUT>`) and its exit code |

60 cases:

- 17 play a clip: the flat plate and a wedge about either axis, the ball put 5 mm off, other limits, a camera off the centre and with a wide lens, markers out of view, a ball that is never seen, another ball size, one frame per position, runs without a name or with a number as name, ten positions, and a broken run between two good ones. The clips are short (20 frames per second, 3 frames at each position and 1 before it) and without noise, because the C++ simulation draws other noise than numpy on purpose.
- 17 have a `params.json` that cannot be used: each field missing, or with a wrong value.
- 5 have a `sheet.json` that cannot be used.
- 7 have a run that cannot be read: both or neither of `simulation` and `clip`, a wrong simulation, a tilted first run.
- 14 have a recorded clip with placements or a clip name that cannot be used; the clip itself is never opened.

How it was made: a Python script wrote the two files of each case with `json.dumps(..., sort_keys=True)`, ran the runner from the repository root and saved the result with `json.dumps(..., indent=1, sort_keys=True)`. The runner ran with `cv2.CAP_OPENCV_MJPEG` given to `cv2.VideoWriter` and `cv2.VideoCapture`, as the C++ ClipWriter and ClipReader do: without it pip's OpenCV writes and reads the clip with FFmpeg, the frames differ a little and the errors by up to 0.05 mm.

## What is compared

Every line and the exit code. The measured rate and its position are left out (Python measured them in real time), and the errors in mm may differ by 0.025; built with gcc they are the same.

## Known differences, on purpose

- **Error texts:** a missing or broken `params.json` or `sheet.json`, a field of the wrong type in `sheet.json`, an unknown `marker_dictionary`, a position name that is not a text, a fraction for a whole-number variable, a negative seed and a clip that cannot be written fail the same check with C++'s own text. No case covers them.
- **A bad arrival time in a recorded clip** (`nan`) fails `the clip can be opened`, because the C++ ClipReader reads all times when it opens the clip. Python found it while playing (`the clip can be played`).
- **`Vision variables changed from their defaults`** lists the names in sorted order; Python keeps the order of the file.
