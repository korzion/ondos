# Golden data of the VariablesPanel comparison test

`ts_golden.json` holds what the TypeScript `VariablesTab` (`control-station/src/renderer/variablesTab.ts`) showed, sent
and logged for 13 scenarios.

| Key | What it holds |
| --- | --- |
| `scenarios` | `name`, `steps`, `shown`, `published` and `log`. |
| `steps` | `[t_ms, kind, ...]`. `spec`: key, variables. `set`: key, name, value (the person changes a control). `answer`: key, name, variables (the module's new spec after that change). `connection`: true or false. `wait`: only time passes. |
| `shown` | After every step, what the controls showed: `{key: {name: value}}`, a choice as its text. |
| `published` | Every message on `cs/variables/<key>`: `[topic, fields]`. |
| `log` | The UI log lines of test E-T5 (`variable_built`, `variable_value`, `variable_removed`) without `t_s`. |
| `slider_values` | `[min, max, step, position, value]`: the value Chromium's slider took at a position. |

The scenarios cover every variable of `shared/interfaces/variables.json`; the cases and both specs of E-T5; one part of
the layout changing at a time; choices that are numbers; numbers without limits and a text; changes that are answered,
limited, answered late or never; two changes that wait together; a bus that is not connected; variables that cannot be
shown; and variables that leave the spec and come back.

## How it was made

The generator was run once and is not kept in the repository. It ran the real TypeScript class in a hidden Electron
window, so the controls were Chromium's, with a fake clock and a stand-in for `BusClient` that kept what was published.
A `set` step put the value into the control and fired its `input`, `change` and `blur` events. Nothing in the TypeScript
files was changed.

## What is compared

`variables_panel_comparison_test.cpp` plays the same steps at the same times on the fake bus and compares, numbers
within 1e-9:

- what every row shows after every step;
- the changes sent, in order;
- the log lines of every variable, in order.

An `answer` is the new spec and then a `done` on `sys/reply/<program>`: the TypeScript class had no replies and took the
spec as the answer.

## Differences on purpose

- **One change per message** (bus fix 3): the TypeScript class sent all the values the person had set again with every
  change. The test compares the one that changed, and that the C++ message holds nothing else but its `request_id`.
- **A live slider logs every value it sends**: during a drag the C++ class writes a line with `by` = `user` for each
  change it sends; the TypeScript class wrote one when the slider was let go. E-T5 reads the last one.
- **The order of log lines of different variables**: the TypeScript class logged a new row and its value together, the
  C++ class logs all new rows first.
- **The order of the rows**: the C++ class follows the spec; the TypeScript class put a new variable last.

## Left out on purpose

- Values from a retained `cs/variables/<key>`, and values kept for a changed spec: redundant guards (bus fix 3).
- An answer that changes nothing: without replies the TypeScript class waited for its timeout; the C++ class shows the
  module's value as soon as the reply comes. Checked in `variables_panel_test.cpp`.
- A drag, and a spec that comes while the person holds a control: ImGui and Chromium differ in their events. Checked in
  `variables_panel_frame_test.cpp`.
- A live slider while the bus is not connected: the TypeScript class put the old value back on the slider's `input`
  event and then logged that value as the person's. The scenario uses a slider that is not live.
- A value that is not on a step of its slider: Chromium showed the nearest step, the C++ class shows the module's value.
- A variable listed twice in one spec: the TypeScript class took the last one, the C++ class keeps the first and logs
  the other.
