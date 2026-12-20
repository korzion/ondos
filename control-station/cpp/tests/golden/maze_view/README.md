# Golden data of the MazeView comparison test

`ts_golden.json` holds what the TypeScript `MazeView` (`control-station/src/renderer/mazeView.ts`) drew for 53 scenarios.

| Key | What it holds |
| --- | --- |
| `width_px`, `height_px` | Size of the view. |
| `mazes` | The `vision/maze` fields of each maze: the example of `shared/interfaces/examples`, the files of `shared/mazes/` and a 3 x 3 room without inner walls. |
| `walls` | The wall lines drawn for each maze, `[x1, y1, x2, y2]`; they are the same in all its scenarios. |
| `scenarios` | `name`, `maze`, `messages` and `expected`. |
| `messages` | `[topic, age_ms, fields]`: how old each message was when the view was drawn. The maze itself was 6000 ms old. |
| `expected` | In pixels: `wall_hit` (lines), `exit`, `ball` and `ball_lost` (circles `[x, y, radius]` or null), `path` (points) and `text`. |

The scenarios cover the ball in four cells of every maze, and on `maze-1` and the example: a lost, old or missing ball;
an old, missing or invalid route, and a route or map of another maze; no path; a hand in the playfield, and an old or
missing `vision/edit_state`; fresh, old and impossible wall hits.

## How it was made

The generator was run once and is not kept in the repository. It ran the real TypeScript class on a fake page: a canvas
context that recorded every line, circle and text by its colour, and a fake clock. The distance maps were made by the
generator (breadth first from the exit cell). Nothing in the TypeScript files was changed.

## What is compared

`maze_view_comparison_test.cpp` publishes the same messages at the same ages on the fake bus, draws the C++ view and
compares its scene, turned into pixels of the same view size, within 1e-5 px.

## Left out on purpose

- A selected target: the TypeScript class does not read `target_cell`. Checked in `maze_scene_test.cpp` and
  `maze_view_test.cpp`.
- The age of a message: the TypeScript class counted from its arrival, the C++ class counts from `timestamp_s`, as the
  shared `Freshness` helper does (IF-03). In the scenarios both are the same.
- A maze with an open outer border: the TypeScript class drew a path in it, the C++ class draws the maze without a
  path. Vision publishes only mazes that pass its checks.
