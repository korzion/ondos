# C-T7 Route

Requirement: C-R7

**Method:** Five maze files in fixtures/ with expected distance maps and routes.

**Pass if:** All match; the maze without a path gives no_path.

```
python run_test.py C-T7
python run_test.py C-T7 --input <folder with your own params.json, maze files and expected files>
```

The C++ PathPlanner has the same test, with the same inputs and checks (`vision/cpp/run_test/c_t7.cpp`):

```
build/<preset>/vision/cpp/run_test C-T7
```

## Inputs

`params.json`

| Field | Meaning |
| --- | --- |
| `mazes` | The mazes to check: each has a `maze_file` (maze file, `maze_file.schema.json`) and an `expected_file`, both names in this folder. |

The maze files (8 x 8 cells of 25 mm; cells are (row, col) and row 0 is on the -y edge). `c-t7-demo.json` has the walls of `shared/mazes/demo.json`; the others differ from it as follows.

| Maze file | Change from `c-t7-demo` | What it shows |
| --- | --- | --- |
| `c-t7-demo.json` | none | The reference maze: the start cell (7, 0) is 52 steps from the exit (0, 7). |
| `c-t7-one-route.json` | The passages (1, 6)-(2, 6) and (6, 1)-(5, 1) are closed. | Both loops of the demo maze are opened, so there is one route: cell (2, 6) is 9 steps instead of 7, and cell (6, 1) turns west. |
| `c-t7-wall-opened.json` | The wall between (4, 3) and (4, 4) is open. The exit marker is at (90, -90) mm, 2.5 mm from the centre of the exit cell on each axis. | A shortcut: the start cell is 34 steps from the exit instead of 52. In the exit cell the route's point is the exit marker, not the cell centre; in the other files the two are the same point. |
| `c-t7-closed-area.json` | The passage (3, 7)-(4, 7) is closed. | Cells (4, 7) and (5, 7) have no path to the exit (-1); the start cell still has one. |
| `c-t7-no-path.json` | The only opening of the exit cell, (0, 6)-(0, 7), is closed. | No cell except the exit cell has a path: the start cell gives `no_path`. |

The demo maze (`x` start, `E` exit, far row on top):

```
#################
#x..............#
###############.#
#.....#.....#...#
#...#.#.###.#.###
#...#.#.#.#.#.#.#
#.###.#.#.#.#.#.#
#...#...#.#...#.#
###.#####.#####.#
#...#.....#.....#
#.#####.#.#.###.#
#.#.....#...#...#
#.#.#########...#
#.#.#...#.......#
#.#.#.###.#######
#...#..........E#
#################
```

The other four files have these walls with the changes of the table.

Expected file (`<maze_id>.expected.json`):

| Field | Meaning |
| --- | --- |
| `maze_id` | The `maze_id` of the maze file it belongs to. |
| `steps` | `steps[row][col]`: steps from the cell to the exit, as in `plan/distance_map`; -1 = no path. |
| `routes` | The routes the planner must give for a ball at rest at the listed positions (70 per maze). |

Each route in `routes`:

| Field | Meaning |
| --- | --- |
| `x_mm`, `y_mm` | Where the ball is. |
| `status` | `valid`, `no_path` or `invalid` (a position outside the grid), as in `plan/route`. |
| `ball_cell` | `{"row", "col"}` of the cell with the ball, or `null` outside the grid. |
| `target_points_mm` | Up to 3 points `[x, y]`: the next cell centres towards the exit, in order. Empty unless `status` is `valid`. |
| `distance_to_exit_cells` | Steps from the ball cell to the exit, as in `steps`; `null` unless `status` is `valid`. |

The positions are the 64 cell centres and six special points: off the centre of a cell, on the border of two cells (once in +x, once in +y), outside the grid, on the outer +x edge, and next to the exit marker in the exit cell.

## What the test does

For each maze in `params.json` the test makes up to four checks (the fourth only when the maze has no path from its start cell). After all mazes it makes one more check on the list (check 5).

1. **The expected file fits the maze file.** The test checks the expected file itself, with rules that do not use the planner. For the distance map: the `maze_id` is the same; `steps` is a rows x cols grid of whole numbers; the exit cell is 0 and no other cell is; every cell with n > 0 has an open neighbour with n - 1 and none smaller (among the cells with a path); a cell with -1 has no open neighbour with a path; nothing is below -1. For every route, against `steps`: `ball_cell` is `null` (then `invalid`, no points, no distance) or a cell of the grid; on a cell with -1 the status is `no_path`, with no points and no distance; on a cell with n >= 0 the status is `valid`, `distance_to_exit_cells` is n, and the first target point is the exit marker (n = 0) or the centre of an open neighbour with n - 1. Which of two equally near neighbours comes first is not checked here; that is the rule of the planner and the "routes" check has it. If a rule is broken, the first broken one is shown and the other checks of this maze are not made. This is because the expected result is made by the test and not by the module: when a wall is changed and the expected file is not, or a route is edited by hand, the error is written against the file, not against the planner. These rules do not use the planning code of `shared/mazes`: the four directions, the value -1 and the status names are written in the test.
2. **Distance map.** `PathPlanner.build` gives the same map as `steps`.
3. **Routes.** For every route of the expected file the test gives `PathPlanner.route` a visible ball at rest at `x_mm`, `y_mm` and compares `status`, `ball_cell`, `distance_to_exit_cells` and every point of `target_points_mm` (within 0.000001 mm).
4. **No path.** For a maze whose start cell has -1 in `steps`, a ball on the start cell gives `no_path`.
5. **The list has a maze without a path from its start cell.** At least one maze in the list must make check 4, or the test FAILs (C-R7: one maze without a path).

A maze file that is not valid (`MazeGrid.validate`), a maze or expected file that is missing or cannot be read, or an expected file without routes is one failed check, and the test goes on with the next maze. No camera, broker or other module is needed.

The expected files were calculated by a separate program, without the planning code of `shared/mazes` (the distances by repeated relaxation), and afterwards compared with that code: all matched.

ASSUMPTIONs (#59):

- The design document does not give the format of the expected file. `steps` is written with the values of `plan/distance_map` and each route with the fields of `plan/route`.
- The design document does not say which ball positions are tried. The test tries every position in the expected file: each cell centre and six special points (see above). The ball is visible and at rest.
- Where two neighbours are equally near the exit, the route takes them in the order N, E, S, W (`shared/mazes/README.md`); the expected routes follow it.

### What can be edited

- `params.json`: add your own maze file and its expected file to the list. For a new maze write `steps` by hand: the exit cell is 0, every cell with a path is one more than its nearest open neighbour, and a cell without a path is -1. The first check names the first cell or route that breaks the rules. `routes` needs at least one position and can be as short as that. At least one maze in the list must have no path from its start cell: when you give your own list, keep `c-t7-no-path.json` and its expected file, or add a maze of your own with -1 at its start cell in `steps`.
- The maze files: a wall is a flag of two cells, so change it in both cells. When a wall changes, the expected file must change with it, or the first check FAILs.
- The expected files: other ball positions in `routes`. The `distance_to_exit_cells` and the first target point of a route must fit `steps`.

**To see a FAIL:** copy this folder and run with `--input <copy>` after one of these changes:

- Change `steps[7][0]` in `c-t7-demo.expected.json` from 52 to 51: the "fits the maze file" check of that maze FAILs.
- Delete the `c-t7-no-path.json` entry from `params.json`: the "the list has a maze without a path from its start cell" check FAILs.
- Change `distance_to_exit_cells` of one route in `c-t7-demo.expected.json`: the "fits the maze file" check FAILs, with the route and the `steps` value (the file is wrong, not the planner).
- Change the second or third point in `target_points_mm` of one route: the "routes" check FAILs.
