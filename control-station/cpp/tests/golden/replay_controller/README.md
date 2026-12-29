# Golden data of the ReplayController comparison test

`ts_golden.json` holds what the TypeScript `ReplayController` (`control-station/src/renderer/replayController.ts`)
showed and sent while it replayed `20261204-140500.jsonl`, a short recording written for this test.

| Key | What it holds |
| --- | --- |
| `scenarios` | `name`, `steps` and `expected`. |
| `steps` | `[t_ms, kind, value]`. `open`, `play` (speed), `pause`, `stop`: calls of the class. `online`: the replay tool goes on or off the bus. `bus`: the broker goes up or down. `check`. |
| `expected` | For every `check` step: the texts, which buttons can be pressed, the replay banner, and the commands sent since the last check. |

No check is close to a full second: the TypeScript panel showed the position every 100 ms, the C++ panel in every frame.

## How it was made

The generator was run once and is not kept in the repository. It ran the real TypeScript class with `tsx`; only the
page, the clock and the bus were replaced by stand-ins. Nothing in the TypeScript files was changed.

## What is compared

`replay_controller_comparison_test.cpp` makes the same calls at the same times and compares everything exactly, except
two texts that named `npm run replay`, and the mode, which has the name of the design (AI, not ai).
