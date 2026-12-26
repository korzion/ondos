# Golden data of the C-T3 comparison test

Used by `run_test/c_t3_comparison_test.cpp` (issue #302). Made once with the Python runner and kept with the way it was made (PORTING.md, section 17, Cut list, item 2: a generator that only produced data once is deleted, its data stays).

## Files

- `cases/<case>/params.json`: the input folders, 7 cases.
- `python_c_t3_golden.json`: for each case, what `python vision/run_test.py C-T3 --input cases/<case>` printed on stdout (the input folder replaced by `<INPUT>`) and its exit code, made on commit `29748bc`.

The cases start from `vision/fixtures/C-T3/params.json`, with three changes:
- its maze files named by their path from the repository root;
- 2 scans per maze, both of which must be correct;
- 6 frames per clip, seed 302, and **no camera noise** (`noise_sigma` [0, 0]).

C++ draws the noise with its own random numbers (`tests/camera_frames.h`), so only frames without noise are the same on both sides. Gain, offset, blur and the plate pose are drawn with Python's random numbers on both sides (`tests/python_random.h`). Each case then changes one thing:

| Case | What changes | Result |
| --- | --- | --- |
| `synthetic-without-noise` | nothing | PASS, 8 of 8 checks |
| `exit-colour-never-seen` | `variables`: `exit_s_min` 255, so no pixel of the green exit marker counts as exit colour | FAIL: every scan `exit_hidden` |
| `recorded-clips-missing` | `synthetic` null, and the case folder has no clips | FAIL: 0 of 0 scans, no `exit-hidden/`; `unstable/` and `differs/` only noted |
| `min-above-scans` | `min_correct_scans` 3 | one failed inputs check |
| `frames-too-few` | `frames_per_clip` 4, fewer than `read_maze_after_frames` + 2 | one failed inputs check |
| `same-maze-id` | the first maze file twice | one failed inputs check |
| `vision-config-not-a-name` | `vision_config` 5 | one failed inputs check |

How it was made: a Python script wrote each `params.json` with `json.dumps(..., indent=1)`, ran `python vision/run_test.py C-T3 --input <case>` from the repository root with `subprocess.run`, and wrote stdout and the exit code with `json.dumps(..., indent=1, ensure_ascii=False)`.

## What the comparison does not compare

- **Scan ids:** the `differs` clip is published with a scan id holding the local time of the scan (`scan-20261226-133415`), which differs from run to run. The test replaces `scan-<date>-<time>` with `scan-<TIME>` on both sides.
- **Where the reason comes from:** Python wraps MazeScanPath to keep the reason of a scan that publishes nothing. C++ reads it from the `read_maze` reply on `sys/reply/vision` (IF-07). Both print the same reason.
- **Clip timing:** C++ plays the clips on the fakes' virtual clock and sends `read_maze` halfway between frame `read_maze_after_frames` − 1 and the next frame. Python sends it before it reads that frame. Either way Vision has had exactly `read_maze_after_frames` frames.
