# Golden data of Vision's command rules

Used by `tests/command_rules_comparison_test.cpp` (issue #300). Made once with the Python `vision/command_rules.py` and kept with the way it was made (PORTING.md, section 17, Cut list, item 2).

`python_command_rules_golden.json` has:

- `is_vision_command`: the answer of `is_vision_command` for each of the 16 commands of IF-07;
- `cases`: 110 answers of `is_command_allowed(cmd, game_state, now_s)`. They cover `read_maze` and `calibrate_camera`, each without a game/state and with a game/state of every state at the ages 0, 0.05, 0.2999, 0.3, 0.3000001, 0.301, 1, 60 and -0.5 s (a timestamp in the future) before `now_s` = 1 000 000 s.

Each case keeps the envelope `timestamp_s` and `now_s` that Python used, so C++ computes the same age, bit for bit, also at the limit of `GAME_STATE_MAX_AGE_MS` (300 ms).

Known difference: the Python Vision does not know `set_target` and answers `false`; the C++ Vision acts on it (#308), so the test leaves that command out. `command_rules_test.cpp` covers it.

How it was made: a Python script (Python 3.11, from the repository root) built each game/state with `vision/tests/message_helpers.with_envelope` and wrote the answers with `json.dumps(..., indent=1)`.
