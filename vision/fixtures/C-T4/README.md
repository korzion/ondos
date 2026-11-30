# C-T4 Exit detection

Requirement: C-R4

**Method:** Ball moved onto the marker and next to it.

**Pass if:** true on the marker, false 5 mm outside.

```
python run_test.py C-T4
python run_test.py C-T4 --input <folder with your own params.json and maze file>
```

## Inputs

`params.json`

| Field | Meaning |
| --- | --- |
| `maze_file` | Maze file (`maze_file.schema.json`): a name in this folder, or a path from the repository root such as `shared/mazes/<maze_id>.json`. Its `exit_x_mm`, `exit_y_mm` and `exit_radius_mm` are the exit marker. |
| `distances_mm` | Distances from the marker centre where the ball is placed. The test expects `is_on_exit` true where the distance is at most `exit_radius_mm`, false farther out. |
| `outside_mm` | The ball is also placed this far outside the marker edge (`exit_radius_mm + outside_mm` from the centre); `is_on_exit` must be false there. |
| `directions` | Each distance is tried in this many directions around the marker centre, evenly spread. |
| `roll_step_mm` | The ball rolls in a straight line from `outside_mm` outside the marker edge (on the side of the maze centre) to the marker centre and back again, with a sample every `roll_step_mm`. The first and the last sample are exactly `outside_mm` outside the edge. |

`maze.json`: the maze plate of the demo (8 x 8 cells of 25 mm, 2 mm walls, 12.7 mm ball) with only its outer walls; the exit marker (15 mm square, so `exit_radius_mm` 7.5) is in the near right cell. The marker size is not in the design document yet: 15 mm is an ASSUMPTION (#56) for the test plate.

## What the test does

The test gives Vision's `EventDetector` ball samples at the positions above, with the default control variables of Vision, and compares `is_on_exit` with the expected value it computes itself (IF-04: the measured ball centre is within `exit_radius_mm` of the marker centre). It also checks that a predicted ball and a lost ball on the marker are not on the exit. No camera, broker or other module is needed.

ASSUMPTIONs (#56): the design document does not name the maze of C-T4 or say how the ball is moved. The test places the ball samples directly, as BallTracker would give them, so the result depends only on the exit decision, not on the camera. Inner walls do not matter for the exit, so the plate has none; `shared/mazes/` has no maze files yet, and when it has, `maze_file` can point to one.

### What can be edited

- `params.json`: other distances, a larger `outside_mm`, more directions or a finer `roll_step_mm`.
- `maze.json` (or another maze file): another exit position or marker size; the expected values follow it.

## Broken version (end of the demo)

In `vision/event_detector.py`, let `_is_on_exit` accept a marker 6 mm larger (`distance_mm <= maze.exit_radius_mm + 6.0`) and run the test again: the checks 5 mm outside the marker and the rolling ball FAIL.
