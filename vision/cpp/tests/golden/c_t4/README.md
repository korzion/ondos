# Golden data of the C-T4 comparison test

Used by `run_test/c_t4_c_t6_comparison_test.cpp` (issue #304). Made once with the Python runner and kept with the way it was made (PORTING.md, section 17, Cut list, item 2: a generator that only produced data once is deleted, its data stays).

## Files

- `cases/<case>/params.json` (and `maze.json` where the case has its own copy): the input folders, 12 cases.
- `python_c_t4_golden.json`: for each case, what `python vision/run_test.py C-T4 --input cases/<case>` printed on stdout (the input folder replaced by `<INPUT>`) and its exit code, made on commit `cfd56d1`; the two cases with a synthetic clip on commit `127dfbf` (#309).

The cases start from `vision/fixtures/C-T4/params.json` without its `clips` and change one thing each:

| Case | What changes |
| --- | --- |
| `fixture` | nothing: distances 0, 3.5 and 7 mm, 5 mm outside, 8 directions, roll steps of 1 mm |
| `maze-from-repository` | `shared/mazes/maze-3.json`, named by its path from the repository root; 12 directions, roll steps of 0.3 mm |
| `on-the-edge` | distances 7.4, 7.5 (the radius) and 7.6 mm, 0.1 mm outside, 16 directions, roll steps of 0.7 mm: at the radius one direction rounds to outside (FAIL, 15 of 16), so the C++ distances must be the same to the last bit |
| `example-maze` | the example maze of `shared/interfaces/examples`, no distances, 12 mm outside, 5 directions, roll steps of 2.5 mm |
| `missing-maze-file` | no `maze_file`: one failed inputs check |
| `clips-not-a-list`, `clip-of-no-kind`, `synthetic-clip-without-placements`, `clip-folder-missing`, `seen-share-above-one` | a broken `clips` entry: the direct checks pass, then one failed inputs check, before any clip would be played |
| `synthetic-clip` | the `clips` of the fixture, **without camera noise** (`noise_sigma` 0): C++ draws the noise with its own random numbers, so only frames without noise are the same on both sides |
| `clip-without-read-maze` | the same clip with `read_maze_after_frames` 100000, after its end: Vision publishes no maze (FAIL) |

How it was made: a Python script wrote each `params.json` with `json.dumps(..., indent=1)`, ran `python vision/run_test.py C-T4 --input <case>` from the repository root with `subprocess.run`, and wrote stdout and the exit code with `json.dumps(..., indent=1, ensure_ascii=False)`.

## Known differences, on purpose

- **When `read_maze` is sent:** Python sends it before it reads frame `read_maze_after_frames`; C++ sends it once Vision has had that many frames, and counts 0 as 1, because the C++ Vision refuses `read_maze` before its first frame (`no_frame`, IF-07).
- **Selected target:** `target_cell` in `params.json` gives the direct checks of a selected target in C++; Python ignores it. No case has it; `CT4SelectedTarget` runs the fixture, which does.
- **New guard:** the C++ runner checks `distances_mm`, `outside_mm`, `directions` and `roll_step_mm` and reports a wrong one as a failed inputs check; Python stops with a traceback. No case covers them.
- **Error texts of a maze file that cannot be read:** C++ gives the MazeGrid text (Python: `ValueError: …`, `FileNotFoundError: …`). A missing `maze_file` gives the same text in both.
