# E-T3 Commands

Requirement: E-R2

**Method:** Press each button, and compare click times with mosquitto_sub output.

**Pass if:** Correct command on the bus within 100 ms.

## Inputs

A person presses the buttons; the test tells them which one, and plays GameManager so that button is enabled. For
every press, the app writes the click time to its UI log, and the test, subscribed to `cs/command` in place of
mosquitto_sub, checks the command that arrives. The files say only what to press and in which state. The expected
message and the time limit are worked out by the test (see "What the test checks").

| File | What it holds |
| --- | --- |
| `presses.json` | `presses`: the buttons to press, in order. Each has the `state` to put the game in and the command to `press`; `set_mode` also has the `mode` to select first. |
| `game_state.json` | The `game/state` the test publishes in place of GameManager, at `rate_hz` (10 Hz, IF-05). The test replaces `state` before each press; the other fields stay as they are. |
| `maze.jsonl` | `vision/maze`, `plan/distance_map` and one valid `plan/route`, played once at the start. The app enables Resume only with a valid route for the current maze (section 5.3). |
| `params.json` | The time limit, timings and the UI log path (below). |

Each line of `maze.jsonl` and each `msg` holds only the topic's own fields; the playback tool adds `timestamp_s`,
`seq`, `version` and `writer`. The test sets `maze_id` of `plan/route` and `game/state` to the maze's, so a changed
maze needs no other edit.

GameManager itself does not run: a press changes nothing, and the next press sets its own state. This keeps E-T3 to
what E-R2 asks of the app. GameManager and the app together are tested in E-T2.

### `params.json`

| Key | Meaning |
| --- | --- |
| `ui_log_path` | UI log file, relative to `control-station/`. |
| `max_delay_ms` | Longest allowed time from the click to the command on the bus (E-R2: 100 ms). |
| `press_timeout_s` | How long the test waits for the person to press a button before that press fails. |
| `state_settle_ms` | Time after the state changes before the test asks for the press, so the button is enabled. The C++ test fails the press at once if the app still shows the button disabled. |

### What the instructor can edit

- The presses: their order, the states and the selected mode. Every press must be allowed in its state by the
  IF-07 table, otherwise the button is disabled and cannot be pressed; the test checks this before it starts and
  names the press that is wrong.
- `max_delay_ms`, `press_timeout_s` and `state_settle_ms`.
- The maze, as long as the three lines stay valid for their topic and have the same `maze_id`.

The replay buttons (`replay`, `replay_pause`, `replay_resume`, `replay_stop`) are not part of this test: they need
the replay tool and a recording, and the app also sends `replay_stop` without a click.

## What the test checks

For every press:

- the named button is clicked within `press_timeout_s` (clicks on other buttons are skipped: they test the person,
  not the app);
- exactly one `cs/command` arrives for each click since the prompt (a click on another button before the named one
  must send its own command too);
- its fields are `cmd` = the pressed command, `mode` = the selected mode for `set_mode` and `null` otherwise,
  `file` and `speed` = `null` (IF-07), and `writer` = `cs_app`. The C++ test also checks that `target_cell` is `null`
  and that the command has a `request_id`, which no other command of the run has (the replies need it, IF-07);
- it arrives at most `max_delay_ms` after the click. The click time comes from the UI log (the app's clock),
  the arrival time from the test's own subscriber. Both read the same computer's clock,
  but they can differ by a few ms that change between runs, so a command can look a little earlier than its
  click. The test therefore collects clicks and commands from the prompt, not from the click. A delay down to
  20 ms below 0 is shown but is not a fault (`kClockDifferenceMs` in `cpp/run_test/command_timing.h`,
  `CLOCK_SKEW_MS` in `run_test.py`); a command earlier than that belongs to another click, and the press fails.

The C++ test also checks that the app ran and that its own connection to the broker stayed up until the end, so a
closed window or a lost connection is not taken for a command that the app did not send.

## How to run (C++)

Build `control_station_run_test` (it builds the app too), then start it from the repository folder:

```
cmake --preset windows-msvc                                                    # Linux: linux-gcc-release
cmake --build --preset windows-release --target control_station_run_test       # Linux: linux-gcc-release
build/windows-msvc/control-station/cpp/Release/run_test.exe E-T3               # Linux: build/linux-gcc-release/control-station/cpp/run_test E-T3
```

The test always starts its own app, and the MQTT broker (`shared/bus/mosquitto.conf`) if none runs. It stops them
again at the end. No other station program may run, also not the Control Station app: the test checks their
`sys/online` flags and names the ones to close.

The app opens maximized, in front of the terminal. Make its window smaller first, so that you see both; every press
has `press_timeout_s` (30 s). Then press each button the test names (`>>> 5/11: press Start`). For Set mode, select the
named mode first. The test prints `OK, got Start`, collects commands for 1 s and moves on by itself. A click on another
button, or on a cell of the maze, is reported (`that was Resume, still waiting for Start`) and does not count.

The app shows some warnings during the test: no other module runs, nobody answers its commands ("no reply") and
nobody confirms the E-stop. They do not matter here.

The test clears the retained `game/state`, `vision/maze` and `plan/distance_map` before and after the run. These files
are written to `control-station/out/`:

| File | What it holds |
| --- | --- |
| `e-t3-ui-log.jsonl` | The app's UI log (`ONDOS_UI_LOG`) with every click: `t_s` (wall clock), `kind` (`click`) and `command`. |
| `e-t3-input.jsonl` | The maze messages the test sent. |
| `test-app-output.txt`, `test-broker-output.txt` | What the programs printed. The broker's file (only when the test started it) also has every connect and disconnect. |

**Broken version (end of the demo):** in `GamePanel::draw_command_grid` (`cpp/app/game_panel.cpp`), write
`command.cmd = Command::kPause;`, build again and run the test. Every button except Set mode, Pause and E-STOP then
sends the wrong command, so the test prints FAIL. Remove the change afterwards.

## How to run (Python, with the TypeScript app)

With the venv active, in `control-station/`:

```
python run_test.py E-T3
```

The test starts what it needs and is not running yet, and stops only what it started:

- the MQTT broker (`mosquitto -c shared/bus/mosquitto.conf`; on Windows also found in `C:\Program Files\mosquitto`);
- the app, with the UI log on (`ONDOS_UI_LOG` = `out/e-t3-ui-log.jsonl`). It takes 5 to 90 s to build and connect; its output goes to
  `out/test-app-output.txt`.

An app that is already running is used as it is, if it writes this test's UI log. Start it, in `control-station/`,
with:

```
$env:ONDOS_UI_LOG = "out/e-t3-ui-log.jsonl"; npm run dev      # PowerShell
ONDOS_UI_LOG=out/e-t3-ui-log.jsonl npm run dev               # Linux / WSL
```

If it does not write this log (started without the variable, or for the other test), the test fails with "the app
writes its UI log": close the app and run the test again.

GameManager, the fixture publisher and the other modules' programs must not run; the test checks their
`sys/online` flags and names any that are running. The test plays GameManager itself.

Press each button the test names (`>>> 5/11: press Start`); keep the terminal next to the app window. For Set
mode, select the named mode first. The test prints `OK, got Start` and moves on by itself. A click on another
button is reported (`that was Resume, still waiting for Start`) and does not count: the test keeps waiting for the
named button, up to `press_timeout_s`. Afterwards it clears the retained `game/state`, `vision/maze` and
`plan/distance_map`.

Each click adds a line to the UI log: `t_s` (wall clock), `kind` (`click`) and `command`.

## Broken version of the TypeScript app (end of the demo)

In `send_command` in `src/renderer/startTab.ts`, send `{ cmd: "pause", ... }` for every button. Restart the app and
run the test again: every press except Pause and E-stop gets the wrong command, so the test prints FAIL. Undo the
change afterwards.
