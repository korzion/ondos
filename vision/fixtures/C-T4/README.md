# C-T4 Exit detection

Requirement: C-R4

**Method:** Ball moved onto the exit marker and next to it; the same with a selected target cell.

**Pass if:** true on the target, false 5 mm outside.

```
python run_test.py C-T4
python run_test.py C-T4 --input <folder with your own params.json, maze file, clips and placements files>
```

The C++ version (`vision/cpp/run_test/c_t4.cpp`) tests the Vision that the station runs. It has the same checks, with the same inputs and output, and plays the clips through the C++ VisionNode; only the camera noise of the synthetic clip comes from C++'s random numbers. It also checks a selected target (`target_cell`), which the Python Vision does not know:

```
build/<preset>/vision/cpp/run_test C-T4
build/<preset>/vision/cpp/run_test C-T4 --input <folder with your own params.json, maze file, clips and placements files>
```

Use a Release build: the clips play in real time. `ctest` runs it in the builds without sanitizers.

## Inputs

`params.json`

| Field | Meaning |
| --- | --- |
| `maze_file` | Maze file (`maze_file.schema.json`): a name in this folder, or a path from the repository root such as `shared/mazes/<maze_id>.json`. Its `exit_x_mm`, `exit_y_mm` and `exit_radius_mm` are the exit marker. |
| `distances_mm` | Distances from the marker centre where the ball is placed. The test expects `is_on_exit` true where the distance is at most `exit_radius_mm`, false farther out. |
| `outside_mm` | The ball is also placed this far outside the marker edge (`exit_radius_mm + outside_mm` from the centre); `is_on_exit` must be false there. |
| `directions` | Each distance is tried in this many directions around the marker centre, evenly spread. |
| `roll_step_mm` | The ball rolls in a straight line from `outside_mm` outside the marker edge (on the side of the maze centre) to the marker centre and back again, with a sample every `roll_step_mm`. The first and the last sample are exactly `outside_mm` outside the edge. |
| `target_cell` | Optional, C++ only: `{"row", "col"}` of a selected target, a cell of the maze other than the exit cell. The direct checks are made again around the centre of this cell (with `exit_radius_mm` of the maze, C-R4), and with this target selected the ball on the exit marker must not count as on the exit. `run_test.py` ignores the field. |
| `clips` | Optional. Camera clips, each one of:<br>• `{"clip": ..., "placements": ...}`: a clip folder recorded with `python -m vision --record` and its placements file;<br>• `{"synthetic_clip": {...}}`: a clip that the test draws itself (see below).<br>Without `clips` the test makes only the direct checks above. |
| `read_maze_after_frames` | Needed with `clips`: `read_maze` is sent to Vision before this frame, while the plate is still at the start of the clip. |
| `min_seen_fraction` | Needed with `clips`: in at least this share of the frames of a placement (from 0 to 1), Vision must measure the ball (visible, not predicted). |

Placements file (`<clip>_placements.json`): `placed_by` (who placed the ball, or how it was made), `exit_radius_mm` (half the side of the printed exit marker, measured on the plate) and `placements`, a list with, for each place where the ball rests: `name`, `distance_mm` and `direction_deg` from the marker centre (0° towards +x, 90° towards +y), and `first_frame` and `last_frame` (frame numbers in `video.avi`, counted from 0) of the frames in which the ball rests there, without the hand.

`synthetic_clip`: `still_s` (the ball still in the start cell at the start), `rest_s` (time at each placement), `seed`, `noise_sigma` (camera noise of each frame, in grey levels) and `placements` (`name`, `distance_mm`, `direction_deg`; the test finds the frames itself). The synthetic clip is drawn on, and played with, the plate of `vision/tests/synthetic_plate_config.json` (markers outside the maze, the exit in a corner cell); a recorded clip is played with the real plate of `vision/config/vision_config.json`.

`maze.json`: the plate of the direct checks and of the synthetic clip, the team's maze sheet from before the plate was printed (8 x 8 cells of 25 mm, 2 mm walls, 12.7 mm ball) with only its outer walls; the exit marker (15 mm square, so `exit_radius_mm` 7.5) is in the near right cell, an ASSUMPTION (#56). The printed plate has a 20 mm exit square (`vision/config/vision_config.json`), so `exit_radius_mm` 10, and its exit is never in a corner cell.

## What the test does

**Direct checks:** the test gives Vision's `EventDetector` ball samples at the positions above, with the default control variables of Vision, and compares `is_on_exit` with the expected value it computes itself (IF-04: the measured ball centre is within `exit_radius_mm` of the marker centre). It also checks that a predicted ball and a lost ball on the marker are not on the exit. No camera, broker or other module is needed.

**Clips:** each clip is played through the whole Vision program, as `python -m vision --clip` does: Vision calibrates by itself at start-up, the test sends `read_maze` before frame `read_maze_after_frames`, and then every frame goes through BallTracker and EventDetector. For every placement the test reads `is_on_exit` of `vision/ball` in its frames and compares it with the expected value: the distance from the marker centre at most `exit_radius_mm`, taken from the test's own input (`maze_file` for the synthetic clip, the placements file for a recorded clip), never from the maze Vision publishes, which is part of what is tested. Vision must publish a maze, otherwise the clip cannot be checked. The scan is matched with the maze files of `shared/mazes/`, as in a game; the test plate is not one of them, so Vision publishes it as a scan and its exit radius comes from the scan. There are two checks per clip: the placements on the marker (true) and those outside it (false). A placement is right when Vision measures the ball in at least `min_seen_fraction` of its frames and `is_on_exit` is right in every frame where it is measured.

ASSUMPTIONs (#56): the design document does not name the maze of C-T4 or say how the ball is moved. The direct checks place the ball samples directly, as BallTracker would give them, so their result depends only on the exit decision, not on the camera. Inner walls do not matter for the exit, so the plate has none.

ASSUMPTIONs (#244):

- A clip comes with its placements, as the runs of C-T1 do: frame ranges in which the ball rests at a known place. The expected value comes from the distance, so nobody has to judge "on the marker" from the video.
- A clip has no commands in it. As in C-T3 and C-T6, the test sends `read_maze` after the first frames, so a recorded clip must start with the plate still and level for about 1 s, with the ball away from the exit marker.
- The 7 mm placement is only in the direct checks: it is 0.5 mm from the marker edge, inside the 3 mm that C-R1 allows for the measured position. A clip uses the marker centre, 3.5 mm from it, and 5 mm outside the marker.
- 5 mm outside the marker the ball centre is `exit_radius_mm` + 5 mm from the marker centre: 12.5 mm on the plate of `maze.json`, on the edge of the exit cell, and 15 mm on the printed plate, 2.5 mm past the edge of the exit cell. So the ball can only lie there where the exit cell has no wall on that side. The exit cell of `maze.json` is a corner with only outer walls, so the synthetic clip uses 90°, 135° and 180°; on the printed plate, use the sides of the exit cell without a wall. The direct checks still try all 8 directions.
- Until the clip is recorded with the camera, the synthetic clip is the plate of `maze.json` with its markers and camera noise: the ball is still in the start cell for `still_s`, then moves to each placement and rests there for `rest_s`. No hand places it. The ball is drawn where the camera sees it (its centre is half a diameter above the plate). The clip is written to a temporary folder at each run; it is not in the repository.

### A recorded clip

1. Print a small template around the exit marker with the placements drawn: the centre, 3.5 mm from it, and 5 mm outside the marker on each side of the exit cell that has no wall. On the printed plate (20 mm exit square) that is 15 mm from the centre. Measure the printed exit marker and write half its side as `exit_radius_mm` in the placements file (10 on the printed plate).
2. Record with the camera, from the repository root: `python -m vision --record <folder>`. Start with the plate still and level for about 1 s and the ball away from the exit, then put the ball on each placement and leave it there for 1-2 s with the hand out of the picture.
3. `video.avi` is not committed (`.gitignore`): share the clip folder on the team Drive, and copy it into this folder (or your `--input` folder) to run the test.
4. Watch `video.avi` frame by frame and write the placements file with the first and last frame of each rest.
5. Add `{"clip": "<folder>", "placements": "<folder>_placements.json"}` to `clips`.

### What can be edited

- `params.json`: other distances, a larger `outside_mm`, more directions or a finer `roll_step_mm`; other clips, other placements, another seed or rest time of the synthetic clip.
- `maze.json` (or another maze file): another exit position or marker size; the expected values follow it.

## Broken version (end of the demo)

In `is_on_exit` of `vision/cpp/src/event_detector.cpp`, accept a target 6 mm larger (`distance_mm <= maze.exit_radius_mm() + 6.0`), build `vision_run_test` and run the C++ test again: the checks 5 mm outside the marker and the selected target, both rolling balls and the synthetic clip's placements outside the marker FAIL (13 of 18 pass). The same change in `vision/event_detector.py` makes `run_test.py` FAIL (7 of 10 pass).
