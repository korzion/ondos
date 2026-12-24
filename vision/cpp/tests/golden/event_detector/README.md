# Golden data of the EventDetector comparison test

Used by `event_detector_comparison_test.cpp` (issue #304). The data was made once with the Python class and is kept here with the way it was made (PORTING.md, section 17, Cut list, item 2: a generator that only produced data once is deleted, its data stays).

## `python_event_detector_golden.json`

What the Python `EventDetector` (`vision/event_detector.py`) answers to ball samples, made on commit `cfd56d1`. One maze and one sequence per line.

| Field | What it holds |
| --- | --- |
| `ball_fields` | The names of the eight values of a ball, the fields of `BallState` in order |
| `mazes` | The maze files of the sequences, by name |
| `sequences[].name` | What the sequence is |
| `sequences[].variables` | Vision variables changed from their defaults at the start (`wall_hit_margin_mm`, `wall_hit_min_speed_mm_s`) |
| `sequences[].steps[]` | One detector's samples, in order. A sample has `maze` (a name of `mazes`) and `ball` (the values of `ball_fields`; a measurement is `null` when the ball was not detected), and the answer: `is_on_exit` and `wall_hits`, the `vision/event` fields of each hit. A step with `variables` changes them between two samples (they are live, C.7). |

8 mazes: the example maze of `shared/interfaces/examples`, `shared/mazes/demo.json`, `maze-1` to `maze-5`, and the open demo plate of the Python test (`open-room`, 8 x 8 cells with outer walls only).

31 sequences with 4167 samples: 192 with `is_on_exit` true, 254 wall hits on all four sides, 237 samples without a measurement (predicted or lost).

- 15 written by hand, on the example maze: the samples of the unit tests in `vision/tests/test_event_detector.py` (a hit on each side, two contacts, the speed before the reach, rolling along a wall, a slow ball, no wall, the next cell along a wall, a drop after leaving the reach, a bounce between two frames), the exit marker from 16 directions at 0 to 2 times its radius (with a predicted, a lost and an unmeasured ball, and a measurement that differs from the filtered position), and a sequence where the minimum speed and then the margin change between samples.
- 16 rolling balls (seeds 0 to 15): a ball starts at a random cell centre with a random direction and a speed of 50 to 500 mm/s, rolls with a little friction, bounces off the walls of its cell with 0 to 70 % of its speed, and is pushed again when it nearly stops. It is measured at 30 frames per second with 0.5 mm noise and 6 % missed detections and filtered with the Python `BallFilter`, as VisionNode does it, for 6 s. Every third sequence changes the maze after 6 s (a new maze starts without contacts). The variables are 1, 2 or 3 mm for the margin and 20, 30 or 60 mm/s for the minimum speed. The ball values are rounded to 1e-6 before they go to the detector, so the file stays small.

How it was made: a Python script, run from the repository root, built the samples with the classes above, gave them to `EventDetector` and wrote each sequence with `json.dumps`.

The C++ detector must give the same `is_on_exit` and the same wall hits (`message_fields` of each `vision/event`); numbers are compared exactly.

## Not in the golden data

- A maze object that is new but has the same contents: the Python detector starts again, the C++ detector keeps its contacts (ASSUMPTION in `event_detector.h`). A unit test covers it.
- `kind` and `wall_side` values outside IF-04: the C++ types (`msg::EventKind`, `msg::WallSide`) cannot hold them, so the Python test `test_the_event_values_are_the_interface_values` is not ported.
