# E-T5 Variables

Requirement: E-R3

**Method:** Publish a spec for a made-up module with number, bool and choice variables.

**Pass if:** Controls appear with no code change; the panel shows the value the module reports back.

## Inputs

The test plays the made-up module: it publishes the spec from `spec.json`, answers what the app sends on
`cs/variables/<key>` as each case says, and later publishes `changed_spec.json` as a new version of its spec. A person
changes one control per case on the Variables tab. Nothing in the app is built for this module: the files can be
changed and the test run again without touching the app.

The made-up module uses an existing key (`glove` by default) and that key's variable names from
`shared/interfaces/variables.json`, because the shared bus drops a key or a name it does not know. Everything else
(types, values, limits, steps, choices, live flag, descriptions) is made up.

| File | What it holds |
| --- | --- |
| `spec.json` | `key`, and `variables`: the module's first spec, in the IF-07 format. Needs at least one number, one bool and one choice. |
| `cases.json` | `cases`: one per change, in order. `variable` is the one the person changes; `answer` is how the module answers (below); `answer_after_ms` (optional, default 0) delays the answer. |
| `changed_spec.json` | `variables`: the spec the module publishes after the cases. A variable may change its type, limits or choices, be left out, or keep its layout and change only its value. Needs one variable that keeps its control (switch, slider or choice): the person changes it after this spec. |
| `params.json` | Timings and the UI log path (below). |

`answer` is one of:

- `"apply"`: what IF-07 asks of a module: a number is clamped to `min`..`max`, a wrong type or a choice not in the list
  is refused and the old value kept, and the spec is published again with the value in use;
- `"none"`: the module does not answer;
- a value of the variable: the module reports that value whatever it gets, as a module with a limit of its own would.
  The person is asked to set another value, so the panel can only pass by showing the module's.

A rule stays with its variable until a later case changes it. The app sends all the values the person set on every
change (IF-07, retained), so the module answers those again by their own rules.

### `params.json`

| Key | Meaning |
| --- | --- |
| `ui_log_path` | UI log file, relative to `control-station/`. |
| `appear_timeout_ms` | How long after a spec is published the controls must show it. |
| `settle_ms` | How long after the person's last change the test reads the panel. At least 1.5 s: the app waits 1 s for an answer before it shows the old value again (`MODULE_ANSWER_TIMEOUT_MS`, #78). Longer than every `answer_after_ms` by 0.5 s. |
| `press_timeout_s` | How long the test waits for the person to change the control before that case fails. |

The design document gives no times for E-R3; the values above are our choice.

### What the instructor can edit

- `spec.json` and `changed_spec.json`: other types, values, limits, steps, choices, `is_live`, descriptions, a
  variable left out, or another key with that key's names. A number needs `min` and `max`; a value must be one the
  control can show (inside `min`..`max`, on a step of the slider, one of the choices).
- The cases: more of them, other variables, `"apply"`, `"none"`, a fixed value, a delay.
- The timings, within the limits above.

The test checks the files before it starts and names every edit it cannot use.

## What the test checks

After each spec is published, within `appear_timeout_ms`:

- every variable has a row of the control IF-07 asks for (switch for a bool, slider for a number, choice for a
  choice list) offering what the spec says: `min`, `max`, `step`, the choices, the "not live" tag, the description;
- every row shows the value in the spec;
- a variable that is not in the spec has no row; one whose layout did not change keeps its row.

For every case, once the person has left the control alone for `settle_ms`:

- the app sent the value the person set on `cs/variables/<key>`;
- the panel shows the value the module reports now, not what the person set (unless the module took it).

After the changed spec, the person changes one more variable: the first one in `changed_spec.json` that keeps its
control (a variable whose control changed would replace its own old value). The TypeScript app sends all the values the
person set on every change (IF-07, retained), so this send shows what the app still keeps. The C++ app sends one change
per message; there the check covers every message after the changed spec:

- the same two checks as a case (the module applies it);
- no value from the old spec goes out: every value sent is of a variable in the changed spec, of its type, one of its
  choices or within its `min`..`max` (#78). Steps are not checked: the app sends a number within the limits as the
  person set it, and the module checks it.

The C++ test also checks that every `cs/variables/<key>` message carries one change and a `request_id` of its own
(IF-07), and that the value on screen at the end was put there by the app, not left over from the person.

The cases in the file therefore check: a switch the module takes, a slider the module takes, a slider the module
answers with its own value (25), a choice taken 1.5 s late (after the app has already put the old value back), and a
choice the module never answers. `changed_spec.json` then gives the slider new limits, turns the choice into a slider
and leaves the switch out. The last change, of the slider, then checks that the choice set in cases 4 and 5 (a
string) is not sent again for what is now a number.

## How to run (C++)

Build `control_station_run_test` (it builds the app too), then start it from the repository folder:

```
cmake --preset windows-msvc                                                    # Linux: linux-gcc-release
cmake --build --preset windows-release --target control_station_run_test       # Linux: linux-gcc-release
build/windows-msvc/control-station/cpp/Release/run_test.exe E-T5               # Linux: build/linux-gcc-release/control-station/cpp/run_test E-T5
```

The test always starts its own app, and the MQTT broker (`shared/bus/mosquitto.conf`) if none runs. It stops them
again at the end. No other station program may run, also not the Control Station app: the test checks their
`sys/online` flags and names the ones to close. It plays the module itself, with `PretendModule`
(`cpp/fixtures/pretend_module.h`). After every change that the module answers, it first publishes the spec with the
value in use, then replies on `sys/reply/<program>` (IF-07): `done`, `done` with a reason when it used another value, or
`rejected`.

The app opens maximized, in front of the terminal. Make its window smaller first, so that you see both; every change
has `press_timeout_s` (60 s). Open the Variables tab (beside Plots) and do what the test asks (`>>> 3/6: in the
Variables panel, move the vibration_intensity_pct slider (now 75) to anything but 25 and let go, then wait`). It prints
`OK, set to 50` once you have left the control alone for `settle_ms`, and moves on by itself. A change to another
control is reported and skipped.

The test clears the retained `<key>/variables_spec` and `cs/variables/<key>` before it starts the app and after it has
closed it. (`cs/variables/<key>` stays retained until the switch to the C++ app, #338.) On demo day, run E-T5 before
setting real values for that key on the same broker.

These files are written to `control-station/out/`:

| File | What it holds |
| --- | --- |
| `e-t5-ui-log.jsonl` | The app's UI log (`ONDOS_UI_LOG`): every row built or removed and every value change on screen. |
| `test-app-output.txt`, `test-broker-output.txt` | What the programs printed. The broker's file (only when the test started it) also has every connect and disconnect. |

**Broken version (end of the demo):** in `VariablesPanel::render` (`cpp/app/variables_panel.cpp`), remove the line
`row.spec = entry;` under `const bool is_rebuilt`, build again and run the test. The controls still appear, but the
panel never follows the module again: every case shows the first value instead of the module's answer, and so do the
rows after the changed spec, so the test prints FAIL. Put the line back afterwards.

## How to run (Python, with the TypeScript app)

With the venv active, in `control-station/`:

```
python run_test.py E-T5
```

The test starts the broker and the app with the UI log on (`ONDOS_UI_LOG` = `out/e-t5-ui-log.jsonl`) if they are
not running, and stops only what it started, as in E-T2 and E-T3. Open the Variables tab and do what the test asks
(`>>> 3/6: on the Variables tab, move the vibration_intensity_pct slider (now 100) to anything but 25, then wait`);
it moves on by itself. A change to another control is reported and skipped. The platform bridge (owner of `glove`),
GameManager, the fixture publisher and the other modules' programs must not run; the test checks their `sys/online`
flags. The test clears the retained `cs/variables/<key>` before it starts the app. Close the app before E-T5: an app
that is already open has loaded those values, which then go out again with the first change. At the end the test
publishes an empty spec, so the app drops the made-up controls, and clears the retained `<key>/variables_spec` and
`cs/variables/<key>`.
On demo day, run E-T5 before setting real values for that key on the same broker: the test clears them.

The UI log gets a line each time the Variables tab builds a row (`variable_built`: the control and what it offers,
read from the row), removes one (`variable_removed`), and each time a value on screen changes (`variable_value`, with
`by` = `user` for the person's change or `app` for a value the app shows).

## Broken version of the TypeScript app (end of the demo)

In `src/renderer/variablesTab.ts`, `on_spec()`, let the tab take a spec only for variables it does not know yet:

```ts
for (const spec of valid_specs) if (!this.specs.get(key)!.has(spec.name)) this.update(key, spec);
```

The controls still appear, but the panel never follows the module again: every case shows the old value instead of
the module's answer, and the changed spec builds no new rows, so the test prints FAIL. Put the line back to
`for (const spec of valid_specs) this.update(key, spec);` afterwards.
