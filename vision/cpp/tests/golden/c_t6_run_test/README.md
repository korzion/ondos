# Golden data of the C-T6 comparison test (run_test)

Used by `run_test/c_t4_c_t6_comparison_test.cpp` (issue #304); `../c_t6/` holds the data of the C-T6 game simulation (#307). Made once with the Python runner and kept with the way it was made (PORTING.md, section 17, Cut list, item 2: a generator that only produced data once is deleted, its data stays).

## Files

- `cases/<case>/params.json` (and `hits.json` where the case has its own hits file): the input folders, 12 cases. The recording is `vision/fixtures/C-T6/simulated_game.jsonl`, named by its path from the repository root, so it is not copied.
- `python_c_t6_golden.json`: for each case, what `python vision/run_test.py C-T6 --input cases/<case>` printed on stdout (the input folder replaced by `<INPUT>`) and its exit code, made on commit `cfd56d1`.

The cases start from `vision/fixtures/C-T6/params.json` with only its recorded game (the C++ runner does not play clips yet, see below) and change one thing each:

| Case | What changes |
| --- | --- |
| `fixture` | nothing: the simulated game and its hits file |
| `two-games` | the same game twice |
| `variables-changed` | `wall_hit_margin_mm` 1 and `wall_hit_min_speed_mm_s` 60: hits are missed (FAIL) |
| `labels-with-mistakes` | a hits file where every fourth hit is 0.4 s late, every seventh has another wall side and one hit is added: missed and false hits (FAIL) |
| `narrow-window` | `match_window_s` 0.02 and no false hit allowed (FAIL) |
| `no-labelled-by` | a hits file without `labelled_by` (`?` is printed) |
| `no-games`, `unknown-variable`, `variable-limited`, `bad-wall-side`, `game-of-two-kinds` | an input that cannot be used: one failed inputs check |
| `one-bad-variable-of-two` | a good and a bad change of the variables: the failed inputs check names the bad one |

How it was made: a Python script wrote each `params.json` and hits file with `json.dumps(..., indent=1)`, ran `python vision/run_test.py C-T6 --input <case>` from the repository root with `subprocess.run`, and wrote stdout and the exit code with `json.dumps(..., indent=1, ensure_ascii=False)`. The objects of `variables-changed` and `game-of-two-kinds` are written with their keys in sorted order, because the C++ runner prints an object with sorted keys (`python_repr`).

## Known differences, on purpose

- **Clips:** a `clip` or `synthetic_clip` game is read and its fields are checked, but only the Python runner plays it through Vision; the C++ runner prints `<game>: not played here yet; …` and leaves it out of the two checks until Vision runs as C++ (#309). It does not check the frames of a clip folder either.
- **Objects in the output:** `Vision variables changed from their defaults` and the inputs errors print JSON objects with sorted keys (Python keeps the order of the file).
- **New guard:** a recording that cannot be played (a line without `msg`, a `vision/maze` that is not a valid maze) is one failed check `<game>: can be played` in C++; Python stops with a traceback. No case covers it.
- **Error texts other than InputError:** broken JSON or a file that cannot be read give C++'s text in the failed inputs check.
