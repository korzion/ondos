# D-T7 Signs

Requirement: D-R7

**Method:** Positive target tilt on each axis in TrainEnv.

**Pass if:** Ball moves towards the positive axis.

```
python run_test.py D-T7
python run_test.py D-T7 --input <folder with your own params.json and maze file>
```

The C++ version has the same test, with the same inputs and checks (`auto-controller/cpp/run_test/d_t7.cpp`):

```
build/<preset>/auto-controller/cpp/run_test D-T7
build/<preset>/auto-controller/cpp/run_test D-T7 --input <folder with your own params.json and maze file>
```

It needs no Python or PyBullet.

## Inputs

`params.json`

| Field | Meaning |
| --- | --- |
| `maze_file` | Maze file (`maze_file.schema.json`): a name in this folder, or a path from the repository root such as `shared/mazes/<maze_id>.json` |
| `tilt_deg` | Positive target tilt given on one axis at a time (deg); must be within `max_tilt_deg` of `ai/config/train_env.json` |
| `duration_s` | How long the tilt is held |
| `min_move_mm` | Smallest movement towards the positive axis that counts as moving |
| `seed` | Seed of `TrainEnv.reset`, so a run can be repeated |
| `randomize` | `false`: nominal physics; `true`: randomised physics of IF-08 (friction, latency, noise, tilt offset ...) |

`maze.json`: a 5 x 5 room with only its outer walls, cells of 25 mm, 2 mm walls and a 14 mm ball as in the demo maze. The ball starts in the middle cell.

ASSUMPTION: the design document does not name the maze of D-T7. The test only checks the signs, so a room without inner walls is used: walls next to the start cell could stop the ball and make the test fail for a reason that is not a sign. `shared/mazes/` has no maze files yet; when it has, `maze_file` can point to one, as long as the ball can move at least `min_move_mm` towards +x and +y from its start cell.

## What the test does

For each axis (x, then y) the test resets TrainEnv with the maze and `seed`, holds `+tilt_deg` on that axis and 0 on the other for `duration_s`, and compares the ball position of the observation before and after (D4: a positive `tilt_x` moves the ball to +x, a positive `tilt_y` to +y). The test needs no broker and no other module.

ASSUMPTION: the design document says only "ball moves towards the positive axis". An axis passes when the ball moved at least `min_move_mm` towards the positive axis and less sideways (on the other axis) than that, so swapped x and y axes fail as well.

The first line of the output also shows the maze, `seed` and `randomize` that were used, so an edited `params.json` can be seen in the result.

**C++ and Python.** The same seed gives other noise in C++, because its random numbers are not numpy's (`cpp/tests/golden/train_env/README.md`), so the movements differ a little; the checks are the same.

### What can be edited

Every value in `params.json` and in `maze.json`, or use another folder with `--input DIR`.
