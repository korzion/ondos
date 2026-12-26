# Golden data of the TopicHealthMonitor comparison test

`ts_golden.json` holds what the TypeScript `TopicHealthMonitor`
(`control-station/src/renderer/topicHealthMonitor.ts`) showed.

| Key | What it holds |
| --- | --- |
| `scenarios` | `name`, `steps` and `expected`. |
| `steps` | `[t_ms, kind, ...]`. `message`: topic, writer, seq. `online`: program, true or false. `check`. |
| `expected` | For every `check` step: `rows` (topic, writer, age, max delay, seq, status, whether the row is red), `programs` (the badge texts) and `missing` (the warnings that turned on or off since the last check, `[topic, is_missing]`). |

The scenarios cover no data at all, every topic stopping and coming back around its max delay, two programs writing one
topic, and programs going on and offline. No age is an exact half of a tenth of a second (e.g. 0.25 s): JavaScript and
C++ round such a number differently.

Replayed messages are not in the scenarios: the TypeScript class skips them itself, in C++ the bus drops them
(`topic_health_monitor_test.cpp`).

## How it was made

The generator was run once and is not kept in the repository. It ran the real TypeScript class with `tsx`; only the page
was replaced by a stand-in that kept the texts. Nothing in the TypeScript files was changed.

## What is compared

`topic_health_comparison_test.cpp` calls the C++ class with the same messages at the same times and compares every text,
the red rows and the warning changes exactly.
