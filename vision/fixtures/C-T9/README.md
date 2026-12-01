# C-T9 False pauses

Requirement: C-R9

**Method:** 5 minutes of recorded play with tilting and shadows, no hands.

**Pass if:** No hand_present.

```
python run_test.py C-T9
python run_test.py C-T9 --input <folder with your own params.json and recording>
```

## Inputs

`params.json`

| Field | Meaning |
| --- | --- |
| `recording` | An IF-09 recording (`.jsonl`) of a game played with the camera and no hand on the plate: a name in this folder, or a path from the repository root such as `shared/samples/<game_id>.jsonl`. |
| `min_duration_s` | The recording must cover at least this long (C-R9: 5 min = 300 s). |
| `max_edit_state_gap_s` | The longest time without a `vision/edit_state` line; Vision repeats it every second (IF-04), so a longer gap means the edit detection was not running. |

`recording.jsonl`, `make_example.py`: the example used until a real game is recorded (see below).

## What the test does

It reads the `vision/edit_state` lines of the recording and checks:

- the recording covers at least `min_duration_s` (first to last line, by the Recorder's `t_recv_s`);
- Vision published `vision/edit_state` the whole time (no gap above `max_edit_state_gap_s`, the start and the end of the recording included);
- no line has the state `hand_present`.

It prints how many lines had each state and reason (for example `occluded` / `markers_hidden` when a shadow hid a marker). No camera, broker or other module is needed.

## Recording a real game

1. Start the broker, `npm run station` in `control-station/` (GameManager and Recorder) and Vision with the camera: `python -m vision`.
2. Calibrate, read the maze and play for at least 5 min: tilt the plate a lot, move shadows over it (a hand above the plate, a moving lamp), but never put a hand on the plate.
3. The Recorder writes `control-station/recordings/<game_id>.jsonl`. Copy it here as `recording.jsonl`, or keep only the lines this test needs:

```
grep -E '"type": ?"header"|"topic": ?"vision/edit_state"' control-station/recordings/<game_id>.jsonl > vision/fixtures/C-T9/recording.jsonl
```

ASSUMPTIONs (#61):

- No game has been recorded with the camera yet. Until then the fixture is 5 min of `vision/edit_state`, always `clear`, made by `make_example.py` (`python vision/fixtures/C-T9/make_example.py` from the repository root writes it again).
- "No hand_present" is read from what Vision published during the game (`vision/edit_state`), not by running the detector again on a video: the test then needs only the recording, and it checks the whole chain (detector, edit state flow, publishing).
- `max_edit_state_gap_s` = 2 s (two repeats of IF-04) is a starting value.

### What can be edited

- `params.json`: another recording, another length or gap.
- `recording.jsonl`: change a `state` to `hand_present` (and `reason` to `hand`), or delete a few seconds of lines: FAIL.

## Broken version (end of the demo)

Change one line of `recording.jsonl` to `"state": "hand_present", "reason": "hand"`, as if a shadow had been taken for a hand: "no hand_present" FAILs and prints the time of the line.
