# C-T2 Delay

Requirement: C-R2

**Method:** Log frame_age_ms.

**Pass if:** frame_age_ms < 40 ms.

```
python run_test.py C-T2
python run_test.py C-T2 --input <folder with your own params.json and recording>
```

## Inputs

`params.json`

| Field | Meaning |
| --- | --- |
| `recording` | An IF-09 recording (`.jsonl`) of a game played with the camera: a name in this folder, or a path from the repository root such as `shared/samples/<game_id>.jsonl`. |
| `max_frame_age_ms` | Every `frame_age_ms` of `vision/ball` must be below this (C-R2: 40). |
| `min_duration_s` | The `vision/ball` lines must cover at least this long. |

`recording.jsonl`, `make_example.py`: the example used until a real game is recorded (see below).

## What the test does

It reads the `vision/ball` lines of the recording (the other lines are not needed) and checks:

- they were written by Vision itself (`writer` is `vision`): a replayed game (`writer` `replay`) does not measure the delay;
- they cover at least `min_duration_s`;
- every `frame_age_ms` is below `max_frame_age_ms`.

It prints the count, the rate, the mean, the 95th percentile and the largest `frame_age_ms`. No camera, broker or other module is needed.

`frame_age_ms` is the time from the arrival of the frame at the laptop to the publishing of `vision/ball` (IF-04). While the camera is lost, Vision sends 0 (ASSUMPTION #47); those samples pass.

## Recording a real game

1. Start the broker, `npm run station` in `control-station/` (GameManager and Recorder) and Vision with the camera: `python -m vision`.
2. Calibrate, read the maze and play a game of at least 1 min (the C-T9 recording of 5 min can be used for both tests).
3. The Recorder writes `control-station/recordings/<game_id>.jsonl`. Copy it here as `recording.jsonl`, or keep only the lines this test needs:

```
grep -E '"type": ?"header"|"topic": ?"vision/ball"' control-station/recordings/<game_id>.jsonl > vision/fixtures/C-T2/recording.jsonl
```

ASSUMPTIONs (#54):

- No game has been recorded with the camera yet. Until then the fixture is 60 s of `vision/ball` at 30 per second with `frame_age_ms` between 12 and 30 ms, made by `make_example.py` (`python vision/fixtures/C-T2/make_example.py` from the repository root writes it again; the same seed gives the same file).
- C-R2 does not give the length of the log; 60 s is a starting value (`min_duration_s`).

### What can be edited

- `params.json`: another recording, another limit or length.
- `recording.jsonl`: change a `frame_age_ms` to 40 or more, or a `writer` to `replay`: FAIL.

## Broken version (end of the demo)

Set `"max_frame_age_ms": 25` in `params.json`, as if the laptop were slower than allowed: "every frame_age_ms below 25 ms" FAILs.
