# Golden data of the TwinPanel comparison test

`ts_golden.json` holds what the TypeScript `TwinTab` (`control-station/src/renderer/twinTab.ts`) and
`ThreeTwinViewport` (`threeTwinViewport.ts`) gave for the inputs below (#332). Used by
`twin_panel_comparison_test.cpp`.

| Key | What it holds |
| --- | --- |
| `start_time_s` | The clock at the start of the TwinTab run (Unix seconds). |
| `mazes` | 8 `vision/maze` messages: the 6 maze files of `shared/mazes/` (with `source` `file` and `target_cell` null), the example of `shared/interfaces/examples/messages.json`, and `maze-1` without a start cell. For each: the walls (`[x, y, z, width, depth, height, is_outer]` in the viewport's order), the plate box, the exit marker (`[x, y, radius]`), the ball radius, the view size and centre, the start side of the camera (`view_turn_rad`), the camera position after `reset_view` and its zoom limits, and the four side labels. |
| `tilts` | 6 tilts (level, 5 deg on each axis, mixed, the example `platform/state`, 10 deg): 5 plate points each and where the viewport's frames put them in the board frame. |
| `run` | `steps`: `[t_ms, topic, message]` for a message (`t_recv_s` = the clock at `t_ms`), `[t_ms, "frame"]` for a drawn frame and `[t_ms, "click_stats"]` for a click on the FPS text. `frames`: for each frame, the stale flag given to the view, the frame given to `update` (ball, look, tilt, AI points), the status text, the FPS text and the frame log line (`drawn_s`, `sent_s`). |

The run is 3.2 s with frames every 16 ms (200 frames): no maze for the first 300 ms; `vision/ball` and
`platform/state` at 50 Hz with `timestamp_s` a few ms before they arrive; `ai/status` at 10 Hz with 1 to 3 points
until 1.5 s; the ball predicted from 1.2 s and not visible from 1.4 s; no ball from 1.7 s to 2.1 s (stale); one ball
message without `timestamp_s` (1.0 s); `platform/state` stops at 2.5 s and the ball at 2.9 s; two clicks on the FPS
text. So every status line, every ball look, the stale view, the AI points going stale and the FPS text are covered.

## How it was made

The generator was run once and is not kept in the repository. It bundled the two TypeScript files with esbuild and
three 0.187.0 (the version of `control-station/package.json`), and ran them in Node without a browser:

- `ThreeTwinViewport`: a viewport object without a canvas, its fields set as its constructor sets them, so `set_maze`,
  `move` and `reset_view` ran unchanged. The module-private `maze_walls` and `view_turn_rad` were exported in memory
  while bundling. Points were read in Three.js's frame and turned back into the board frame (x, -z, y).
- `TwinTab`: with stand-ins for `BusClient` (the generator called the subscribed callbacks), `twinLog` (recorded the
  lines), the viewport (recorded `set_maze`, `set_stale` and `update`), `nowS` (the generator's clock) and the few DOM
  calls the tab makes. `requestAnimationFrame` kept the frame callback, which the generator called for each frame.

Nothing in the TypeScript files was changed.

## What is compared

- `TwinSceneComparison`: `twin_maze_parts`, `view_turn_rad`, `default_camera` and `tilted_point` against `mazes` and
  `tilts`, within 1e-9 (Math.sin and three.js's vector arithmetic against std::sin and ours).
- `TwinPanelComparison`: the same steps go to `TwinPanel::on_message`, `toggle_stats` and `run_frame` at the same
  clock; per frame the stale flag, the built frame, the status and FPS texts must match, and the frame log the same
  `drawn_s` and `sent_s`.

## Left out on purpose

- How the scene looks (colours, light, shadows): the C++ scene is drawn by the CPU into an ImGui draw list (twin_scene.h,
  ASSUMPTION), so pixels cannot be compared. `twin_panel_test.cpp` checks that a frame draws the scene.
- The side labels' text: the same as the TypeScript view ("+x", "−x", "+y", "−y", with the minus sign U+2212 that IBM Plex Sans
  has), but not in the golden data.
- `target_cell`: the TypeScript view knew only the exit marker; every maze here has `target_cell` null. The selected
  target (PORTING.md section 8) is checked in `twin_panel_test.cpp`.
- The FPS text's mouse click and the turning and zooming with the mouse: ImGui input, checked by hand.
