# Golden data of the maze comparison test

Used by `maze_comparison_test.cpp` (issue #261). The data was made once with the old code and is kept here with the way it was made (PORTING.md, section 12: a generator that only produced data once is deleted, its data stays).

## `python_maze_golden.json`

What the old Python code (`shared.mazes`: `MazeGrid`, `build_distance_map`, `plan_route`) answers about 59 maze files, made on commit `af36e76`. One maze file per line.

| Field | What it holds |
| --- | --- |
| `name` | The case, or the path of the file in the repository it was copied from |
| `maze_file` | The maze file itself, so the test does not depend on files of other modules |
| `accepted` | Whether `MazeGrid.load` took the file (the `maze_file` schema); `python_error` names the exception if not |
| `is_valid` | The answer of `validate()` |
| `saved_text` | The file that `save()` wrote, byte for byte |
| `ascii`, `cell_centres_mm`, `steps` | For a valid maze: `to_ascii()`, `cell_centre_mm` of every cell as `[row][col] -> [x, y]`, and `build_distance_map` |
| `routes[]` | For a valid maze, per probe point: `point_mm`, `cell_of` (`[row, col]` or `null`) and the fields of `plan_route` (`status`, `ball_cell`, `target_points_mm`, `distance_to_exit_cells`) |

The cases:

- 7 maze files of the repository: `shared/mazes/demo.json`, D-T3, D-T7, the two of C-T3, C-T4 and C-T6.
- 10 valid mazes written by hand: a 3 x 3 maze with one inner wall, the same without the `start_cell` field and with `start_cell` null, a maze split in two (cells without a path), open rooms of 1 x 5, 4 x 1, 1 x 1 and 5 x 6 cells, integers written as floats (`"rows": 3.0`) and an exit marker on the border of its cell. One more with negative wall sizes, which the schema allows.
- 29 files that the schema refuses: a missing required field (4), an unknown field, `rows` that is 0, a text, a fraction or `true`, sizes that are 0, negative or a text, a `maze_id` that is a number, a null origin, walls that are not arrays, wall flags that are 16, negative, a fraction or a text, and cells that are null, negative, incomplete, a text, a fraction or have an extra field.
- 12 files that load in Python and are not valid: three with walls of another shape than rows x cols, an open border (2), neighbours that disagree about their wall (2), an exit or start outside the grid, start equal to exit, and an exit marker in another cell or outside the grid.

Probe points of a valid maze: the centre of every cell, the origin corner, points 1e-6 mm inside and outside the borders, points on the far borders, a point on an inner cell border, and two points far outside. 692 points in the 18 valid mazes.

The C++ code must accept and refuse the same files, call the same ones valid, write the same bytes, and give the same drawing, cell centres, distance map, cells and routes; numbers are compared exactly.

## Known difference

The three files with walls of another shape (`walls_too_few_rows`, `walls_row_too_short`, `walls_empty`) load in Python and fail `validate()`. The C++ `MazeGrid` keeps one flag per cell, so it cannot hold such a grid and refuses the file in `from_json`. Either way no distance map is built for them. The test names the three cases and checks that C++ refuses them.

## Not in the golden data

A selected target cell (`build_distance_map(maze, target_cell)`, PORTING.md section 8): the Python functions always plan to the exit. The unit tests in `planning_test.cpp` cover it.
