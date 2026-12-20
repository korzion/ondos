# Golden data of the PlotsPanel comparison test

`ts_golden.json` holds what the TypeScript `PlotsTab` and `Plot` (`control-station/src/renderer/plotsTab.ts`, `plot.ts`)
showed.

| Key | What it holds |
| --- | --- |
| `titles` | `[field, title]`: the title of the chart of every field name in `shared/interfaces` (schemas and variables) and of three made-up names. It shows the unit read from the name. |
| `messages` | The fields each topic's messages start from (the example of `shared/interfaces/examples`). |
| `scenarios` | `name`, `steps` and `expected`. |
| `steps` | `[t_ms, kind, ...]`. `online`: program, true or false. `message`: topic, writer, how old its `timestamp_s` is in ms, changed fields. `repeat`: the last message again. `add_field`, `remove_field`: topic, field. `draw`. |
| `expected` | For every `draw` step the charts in their order: `title`, `times_s`, and once there is data the time axis `x_min_s`, `x_max_s` and the `series` (null is a gap). Times count from the start. |

The scenarios cover a game of 40 s with the 30 s window, a replayed game, no data, a retained `vision/status` whose
writer is offline or that is too old, a repeated message, missing values, and fields added and removed.

## How it was made

The generator was run once and is not kept in the repository. It ran the real TypeScript classes with a fake clock; only
uPlot and the page were replaced by stand-ins that kept the data and the axis. Nothing in the TypeScript files was
changed.

## What is compared

`plots_panel_comparison_test.cpp` publishes the same messages at the same times on the fake bus and compares the data of
each chart, and the time axis as ImPlot reports it in the draw log, within 1e-5.
