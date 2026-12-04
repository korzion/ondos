# E-T16 Windows and Linux

Requirement: E-R12

**Method:** Build the app on both systems and run the fixture tests.

**Pass if:** All tests pass on both; same tabs and controls.

## How to run

Run the test once on Windows and once on Linux, from this module's folder, with the Python venv active:

```
python run_test.py E-T16
```

Both systems use the same files of this folder. When each system matches them, the two systems match each other.
The test prints which system it ran on.

Before the run:

- `npm ci` at the repository root and in `control-station/`, and the Python packages of the venv.
- Mosquitto is installed. The test starts the broker if none runs, and stops it again at the end.
- The app, GameManager, the fixture publisher and every other module program are closed. The test and the tests it
  runs start what they need.

## What the test checks

1. **Build:** `npm run typecheck` and `npm run build` end without an error, and the build wrote
   `out/main/main.js`, `out/preload/preload.js` and `out/renderer/index.html`. If the build fails, the test stops here.
2. **Tabs and controls:** the test starts the app with the UI log on (`ONDOS_UI_LOG`). When the app builds its
   window, it writes one `layout` line: the controls of the top bar, and the title and controls of each tab in the
   order of the tab bar. The test compares this line with `layout.json`, in the same order.
3. **The other tests:** every test in `params.json` `tests` runs in its own process, as
   `python run_test.py <TEST-ID>` runs it. Its output appears in the same window, so a manual question can still be
   answered. A test passes when it ends with PASS. All of them use the one broker E-T16 started, so a retained
   message one test leaves behind reaches the next. If a test fails inside E-T16 but passes on its own, look
   there first.

ASSUMPTION (rule 9, recorded in #103): the `layout` line of the UI log is not in the design document. E-R12 asks
for the same tabs and controls on both systems, and only the app knows what it shows.

## Inputs

| File | What it holds |
| --- | --- |
| `layout.json` | The tabs and controls the app must show. |
| `params.json` | The tests to run, the UI log path and the build time limit. |

### `layout.json`

- `top_bar`: the controls of the top bar.
- `tabs`: one entry per tab, in the order of the tab bar: its `title` and its `controls`.

A control is written as the app shows it: a button by its text, a choice list as `<select>`, any other input as
`<input TYPE>` (for example `<input checkbox>`). The Variables tab has no controls at start. Its rows come later
from each module's `variables_spec`, and E-T5 checks them.

Edit this file when the app's screens change on purpose. Then both systems are checked against the new layout.

### `params.json`

| Field | Meaning |
| --- | --- |
| `tests` | The tests to run after the build, in order. E-T16 cannot run itself. |
| `ui_log_path` | Where the app writes its UI log, relative to this module's folder. |
| `build_timeout_s` | How long `npm run typecheck` and `npm run build` may each take. |

The list in the file holds the tests that run with nobody at the computer: E-T2, E-T7, E-T8, E-T10, E-T11,
E-T13 and E-T15. They start everything themselves. To check all of E-R12, put every test from E-T1 to E-T15 in
`tests` and stay at the computer:

| Tests | What they need |
| --- | --- |
| E-T3, E-T4, E-T5 | A person presses buttons or changes values in the app when the test says so. |
| E-T1, E-T6, E-T9, E-T14 | The app started with the test's own log on, and y/n answers. Start the app as the test says. |
| E-T12 | Nothing, but it logs `game/state` for 10 minutes. |

## Linux in a virtual machine

Linux can run in a virtual machine, for example VirtualBox with Ubuntu 24.04 LTS (the system the design document
names, and the one `ubuntu-latest` runs in CI).

- Ubuntu 24.04 does not let Electron start its sandbox until it belongs to root. Run once after every `npm ci`:
  `sudo chown root:root node_modules/electron/dist/chrome-sandbox` and
  `sudo chmod 4755 node_modules/electron/dist/chrome-sandbox`.
- Give it at least 4 CPUs and 8 GB of memory.
- Run Mosquitto inside the virtual machine. A broker on the host adds network delay, and E-T3 allows only 100 ms.
- Electron does not trust the virtual graphics card and turns WebGL off, so the window does not open or the Twin
  tab cannot start. Before the run, in the same terminal:
  `export ELECTRON_CLI_ARGS='["--ignore-gpu-blocklist","--enable-unsafe-swiftshader"]'`.
  The tests pass these switches to every app they start. When you start the app yourself (E-T1, E-T6, E-T9 and
  E-T14 ask you to), give them after `--`, because electron-vite drops the variable when there is no `--`:
  `npx electron-vite dev -- --ignore-gpu-blocklist --enable-unsafe-swiftshader`. (`npm run dev -- ...` does
  not work: npm takes the first `--` for itself.)
- If the host runs Hyper-V (VirtualBox shows a green turtle in the status bar, for example when Windows Memory
  integrity is on), the virtual machine's timing is uneven. GameManager then misses `platform/state` for more
  than 200 ms and pauses, and E-T10, E-T11 and E-T13 fail although the app is right.
- A virtual machine has no real graphics card, so the 3D Twin draws slowly. E-T14 (60 FPS) and E-T1 (20 Hz) can
  fail there although the app is right. Write down that the run was in a virtual machine.
