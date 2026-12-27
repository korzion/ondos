# E-T2 Button states

Requirement: E-R2

**Method:** E-owned fixture sends commands and telemetry to GameManager for every state.

**Pass if:** Buttons match the IF-07 table; E-stop is always enabled.

## Inputs

The test starts the real GameManager and plays the other modules for it: steady telemetry in the background, and
a list of steps on top that moves GameManager through every state. The files say only what is sent. Which state
follows and which buttons must be enabled are worked out by the test (see "What the test checks").

| File | What it holds |
| --- | --- |
| `maze.jsonl` | The retained `vision/maze` and `plan/distance_map` (a 2×2 maze). Played by the `play` step; until then GameManager stays in `setup`. |
| `telemetry.json` | `streams`: the messages that play in a loop the whole time, each with its `topic`, `rate_hz` and `msg`. The ball lies still in the start cell, the route is valid, `edit_state` is clear, the platform and the glove are connected. GameManager needs all of them fresh to start, resume and keep playing. |
| `steps.json` | `steps`: what happens, in order, one step every `step_s`. |
| `params.json` | Timing and the UI log path (below). |

Each line of `maze.jsonl` and each `msg` holds only the topic's own fields; the playback tool adds `timestamp_s`,
`seq`, `version` and `writer` (the program the fixture stands in for). While the streams play, every program that
writes one of them (`vision`, `bridge`) is online on `sys/online/<program>`.

The test fills some fields from `maze.jsonl`, so a changed maze needs no other edit. `vision/ball` `x_mm`/`y_mm` and
`meas_x_mm`/`meas_y_mm` are set to the centre of the maze's `start_cell`. `plan/route` `maze_id`, `status`,
`ball_cell`, `target_points_mm` and `distance_to_exit_cells` are what the shared route function (`shared/mazes/`)
gives for that ball; GameManager takes the ball's cell from the route. `vision/edit_state` `maze_id` is the maze's.

### Steps

| Step | Does |
| --- | --- |
| `{"play": file}` | Plays a fixture file of this folder once. |
| `{"command": cmd}` | Sends `cs/command` as the app would. `mode`, `file`, `speed` may be added to the step, e.g. `{"command": "set_mode", "mode": "ai"}`; missing ones are sent as `null`. |
| `{"set": {topic: {field: value}}}` | Changes fields of a stream's message from now on, e.g. `platform/state` `is_e_stop`. |
| `{"reset": topic}` | Puts a stream's message back as it was at the start. |
| `{"stop_stream": topic}` / `{"start_stream": topic}` | Stops or restarts one stream, so its data goes stale or fresh again. GameManager pauses when the ball, platform or glove data stops while playing. |

The steps in the file go `setup → ready → playing → paused` (the route's `status` becomes `no_path`, so Resume greys
out, then the route is valid again) `→ playing → finished → ready → playing → e_stop → setup → ready`. After the
last step the test always stops GameManager and checks the "No GameManager" case: no `game/state` for 300 ms, game
buttons disabled, E-stop still enabled (E.8).

<<<<<<< HEAD
The platform releases its E-stop one step before `clear_e_stop`: GameManager waits only 1 s after `clear_e_stop` for a
platform without E-stop, then the command fails (IF-07), and `step_s` is longer than that.
=======
The E-stop is released (`reset` of `platform/state`) before `clear_e_stop`: GameManager gives up a `clear_e_stop`
after 1 s while the platform still reports the E-stop (IF-07). In the other order the game would stay in `e_stop`, and
the test would still pass.
>>>>>>> origin/main

The design document gives the app no age limit for `plan/route` (only GameManager's 300 ms), so the test takes the
status of the last route sent: a route stream that stops keeps its last status.

### `params.json`

| Key | Meaning |
| --- | --- |
| `ui_log_path` | UI log file, relative to `control-station/`. |
| `step_s` | Time between two steps, so every state lasts at least this long. |
| `ui_settle_ms` | How long the app may take to update its buttons after `game/state` changes. The buttons are compared with the table this long after each state change. |
| `no_game_manager_wait_s` | After GameManager is stopped, the longest the test waits for the game buttons to go off (it passes as soon as they do). Must be longer than the 300 ms of E.8. How fast the app notices the missing GameManager is checked by E-T6, not here. |

The design document gives no settle time; the values above are our choice.

### What the instructor can edit

- The steps: their order, more steps, other commands. A command that is not allowed in the current state is
  refused by GameManager and the state stays; the test still checks the buttons of the real state.
- The maze in `maze.jsonl`, as long as both lines stay valid for their topic, have the same `maze_id`, and the maze
  has a `start_cell`.
- The stream values and rates. The rates must stay above GameManager's age limits (`vision/ball` and
  `platform/state` 200 ms, `glove/state` 200 ms, `plan/route` 300 ms, `vision/edit_state` 2 s), otherwise
  GameManager pauses by itself.
- `step_s` and `ui_settle_ms`.

## What the test checks

For every state that lasted at least `ui_settle_ms`, the enabled buttons in the UI log must be exactly:

| State (`game/state`) | Enabled |
| --- | --- |
| `setup` | Set mode, Read maze, Calibrate camera, Calibrate glove, E-stop |
| `ready` | Start, Set mode, Read maze, Calibrate camera, Calibrate glove, E-stop |
| `playing` | Pause, Stop, E-stop |
| `paused` | Resume, Stop, Read maze, Calibrate glove, E-stop |
| `finished` | New game, E-stop |
| `e_stop` | Clear E-stop, E-stop |
| no `game/state` | E-stop |

This is the "Allowed in" column of the IF-07 `cs/command` table, plus E-stop in every state. Resume is also
disabled while the route is not valid (section 5.3). It also checks that every one of the six states was
reached, so an edited step list that skips a state fails.

## How to run (C++)

Build `control_station_run_test` (it builds the app and GameManager too), then start it from the repository folder:

```
cmake --preset windows-msvc                                                    # Linux: linux-gcc-release
cmake --build --preset windows-release --target control_station_run_test       # Linux: linux-gcc-release
build/windows-msvc/control-station/cpp/Release/run_test.exe E-T2               # Linux: build/linux-gcc-release/control-station/cpp/run_test E-T2
```

The test always starts its own app and its own GameManager, and the MQTT broker (`shared/bus/mosquitto.conf`) if none
runs. It stops them again at the end. No other station program may run, also not the Control Station app: the test
checks their `sys/online` flags and names the ones to close. The app's window opens during the test. Do not close
it or press its buttons; it may be covered or minimized.

The test clears the retained `game/state`, `vision/maze` and `plan/distance_map` before and after the run. The steps
take about 21 s. These files are written to `control-station/out/`:

| File | What it holds |
| --- | --- |
| `e-t2-ui-log.jsonl` | The app's UI log (`ONDOS_UI_LOG`), described below. |
| `e-t2-input.jsonl` | Every message the test sent, with its time. |
| `test-app-output.txt`, `test-game-manager-output.txt`, `test-broker-output.txt` | What the programs printed. The broker's file (only when the test started it) also has every connect and disconnect. |

Every command carries a `request_id` (`e-t2-<step>`), as the C++ app sends it.

**Broken version (end of the demo):** in `GamePanel::update_buttons` (`cpp/app/game_panel.cpp`), write
`const bool is_allowed = is_command_allowed(cmd, *state) || cmd == Command::kStop;`, build again and run the test. Stop
is then enabled in every state, so the test prints FAIL. Remove the change afterwards.

## How to run (Python, with the TypeScript app)

With the venv active, in `control-station/`:

```
python run_test.py E-T2
```

The test starts what it needs and is not running yet, and stops only what it started:

- the MQTT broker (`mosquitto -c shared/bus/mosquitto.conf`; on Windows also found in `C:\Program Files\mosquitto`);
- the app (`npm ci` first, see the module README), with the UI log on (`ONDOS_UI_LOG` = `out/e-t2-ui-log.jsonl`). It takes 5 to 90 s to build and connect; its output goes to
  `out/test-app-output.txt`.

An app that is already running is used as it is, if it writes this test's UI log. Start it, in `control-station/`,
with:

```
$env:ONDOS_UI_LOG = "out/e-t2-ui-log.jsonl"; npm run dev      # PowerShell
ONDOS_UI_LOG=out/e-t2-ui-log.jsonl npm run dev               # Linux / WSL
```

If it does not write this log (started without the variable, or for the other test), the test fails with "the app
writes its UI log": close the app and run the test again.

GameManager, the fixture publisher and the other modules' programs must not run; the test checks their
`sys/online` flags and names any that are running. The test starts its own GameManager, the C++ program, so build it first:
[Build the C++ part](../../README.md#build-and-test-the-c-part).

The test clears the retained `game/state`, `vision/maze` and `plan/distance_map`, starts GameManager, plays the
steps (about 21 s), stops GameManager and prints PASS or FAIL for each step. Afterwards it clears the three
retained topics again. The commands are sent on a connection of their own as `cs_app`, so when it closes the health
panel may show `cs_app` offline although the app is still running.

The app window does not need to be visible: the app keeps its timers at full speed while it is covered or
minimized (`backgroundThrottling: false` in `src/main/main.ts`; tested minimized for 7+ minutes).

Each line of the UI log is one change of the enabled buttons of one panel: `t_s` (wall clock), `kind` (`buttons`),
`panel` (`start_tab` for the game buttons, `top_bar` for E-stop) and `enabled` (the commands whose button is
enabled; Set mode stands for the mode select too). The buttons enabled at a moment are the latest `start_tab` line
and the latest `top_bar` line before it, together.

## Broken version of the TypeScript app (end of the demo)

Add `"stop"` to `ready` in `ALLOWED_COMMANDS` in `src/renderer/startTab.ts`, restart the app as in step 2 and run
the test again. The `ready` check fails, so the test prints FAIL. Remove it afterwards.
