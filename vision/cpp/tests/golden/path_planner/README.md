# Golden data of the PathPlanner comparison test

Used by `path_planner_comparison_test.cpp` (issue #303). The data was made once with the Python class and is kept here with the way it was made (PORTING.md, section 17, Cut list, item 2: a generator that only produced data once is deleted, its data stays).

## `python_path_planner_golden.json`

What the Python `PathPlanner` (`vision/path_planner.py`) answers to sequences of calls, made on commit `553e1d0`. One maze and one sequence per line.

| Field | What it holds |
| --- | --- |
| `ball_fields` | The names of the eight values of a ball, the fields of `BallState` in order |
| `mazes` | The maze files of the sequences, by `maze_id` |
| `sequences[].steps[]` | The calls of one planner, in order: `build` with `maze` (a `maze_id` of `mazes`), `route` with `ball` (the values of `ball_fields`; a measurement is `null` when the ball was not detected) and `invalidate` |
| `steps[].steps` | For a `build`, the distance map that Python returned, or `null` for a maze that is not valid |
| `steps[].route` | For a `route`, the answer: `[status, ball_cell, target_points_mm, distance_to_exit_cells]`, with `ball_cell` as `[row, col]` or `null` |
| `steps[].maze_id` | `maze_id` of the planner after the call, or `null` |

11 mazes: the example maze of `shared/interfaces/examples`, `shared/mazes/demo.json`, the five of `fixtures/C-T7`, and four that load and are not valid (an open border, neighbours that disagree about their wall, start equal to exit, an exit marker in another cell).

21 sequences with 720 calls (69 `build`, 25 of them with a maze that is not valid; 632 `route`; 19 `invalidate`):

- 19 written by hand:
  - `route` and `invalidate` before a maze is built.
  - Five whole mazes (the example, demo, and the wall-opened, closed-area and no-path mazes of C-T7): a visible ball on every cell centre and on nine special points (off centre, on the border of two cells, the origin corner, just outside and far outside the grid, on the outer +x edge, next to the exit marker), then a predicted ball, a moving ball, a ball that is not visible (with and without the predicted flag), `invalidate` and one more `route`.
  - The same maze built twice, a new maze that replaces the old one (four times in a row), and `build` again after `invalidate`.
  - Each maze that is not valid as the first maze, and as a maze that replaces a valid one and is then replaced by it.
  - A ball whose measurement is in another cell than its filtered position, or outside the grid, and the other way round: the route starts from the filtered position.
- 2 random ones (`random.Random(1)` and `random.Random(2)`, 160 calls each): 12% `build` of one of the 11 mazes, 5% `invalidate`, the rest `route` with a ball at -115 to 115 mm on each axis (inside and outside the 200 mm grids), a speed up to 300 mm/s, visible with a chance of 85% and predicted with a chance of 20%, measured up to 30 mm away from the filtered position on each axis.

The 632 routes: 312 `valid`, 75 `no_path`, 245 `invalid`; 52 with a ball that is not visible, 64 with a predicted one and 197 with a measurement that is not the filtered position.

The C++ planner must give the same distance maps, routes and `maze_id`; numbers are compared exactly.

## Not in the golden data

- A selected target cell (`build(maze, target_cell)`, PORTING.md section 8): the Python planner always plans to the exit marker. The unit tests in `path_planner_test.cpp` cover it.
- A ball position that is not a finite number: the Python planner raises in `route` (`ValueError` for NaN, `OverflowError` for infinity), the C++ planner answers `invalid`. A unit test covers it.
