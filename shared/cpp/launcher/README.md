# Launcher

One program that starts the station broker and the programs, writes each program's output to its own log file and
stops everything cleanly (design document IF-03 "Launcher", PORTING.md bus fixes 4 and 6, issue #279).

## Build and run

Built with the rest of the C++ code (`cmake --preset windows-msvc`, then `cmake --build --preset windows-release`).
The launcher and the programs it starts are built into `build/<preset>/bin/<config>` (`ondos_station_program()` in
`shared/cpp/cmake`). Start it from the repository root, because the station broker settings
(`shared/bus/station.conf`) use paths relative to it:

```
build/windows-msvc/bin/Release/launcher.exe                         # shared/cpp/launcher/station.json
build/windows-msvc/bin/Release/launcher.exe --config my_station.json
```

Ctrl+C stops the station. No other broker may run on port 1883 (for example the Mosquitto Windows service): the
launcher starts the station broker itself, with the topic ACL of `shared/bus/station.acl`.

## Configuration

```json
{
  "cpp_folder": "build/windows-msvc/bin/Release",
  "serial_port": "COM3",
  "camera_index": 0,
  "programs": {
    "bridge": {"mode": "cpp"},
    "vision": {"mode": "cpp"},
    "auto_controller": {"mode": "stub", "stub_script": "auto-controller/fixtures/stand_in.py"},
    "game_manager": {"mode": "cpp"},
    "recorder": {"mode": "python"},
    "cs_app": {"mode": "python"},
    "replay": {"mode": "off"}
  }
}
```

`station.json` is for Windows. On Linux, copy it, change these two keys and start the launcher with `--config`:

```json
  "cpp_folder": "build/linux-gcc-release/bin/Release",
  "serial_port": "/dev/ttyUSB0",
```

```
build/linux-gcc-release/bin/Release/launcher --config my_station.json
```

| Key | Meaning |
| --- | --- |
| `cpp_folder` | Folder of the C++ programs, relative to the repository: `build/<preset>/bin/<config>` |
| `serial_port` | Serial port of the ESP32; given to the bridge as `--port` |
| `camera_index` | USB camera of Vision; given to Vision as `--camera` |
| `programs` | The mode of every program; all seven must be listed |

Modes:

| Mode | Started as |
| --- | --- |
| `cpp` | The program's executable in `cpp_folder` (`.exe` on Windows): `platform_bridge` from `tilting-platform/`, `game_manager`, `recorder` and `replay` from `control-station/`; the programs not ported yet under their program id |
| `python` | As before the port: the Python programs with `.venv` Python (`-m bridge` from `tilting-platform/`, `-m vision`, `auto-controller/auto_controller_app.py`, `-m shared.tools.replay listen`); the TypeScript programs of the Control Station with Node.js from `control-station/` (GameManager and the Recorder through tsx, the app through Electron, which needs `npm run build`) |
| `stub` | The Python script `stub_script` (relative to the repository), with `.venv` Python, from the repository root |
| `off` | Not started |

In `cpp` mode Vision also gets `--variables-file vision/cpp/config/vision_variables.json`: it loads the values set in
the app from this file at start and saves them after every change, so they stay after a restart. Git ignores the file;
delete it to go back to the defaults.

Before anything starts the launcher checks the file and that every program's executable, interpreter and files
exist, and lists each problem with what to do.

## What it does

- Starts Mosquitto with `shared/bus/station.conf`, then the programs that are not `off`, in a fixed order: bridge,
  vision, auto_controller, game_manager, recorder, cs_app, replay (the Recorder before the app, so that nobody can
  start a game before it listens). It waits for each `sys/online/<program>` = true (at most 30 s) before it starts the
  next one. Replay is not waited for: it is online only while it plays a recording. The line "station started" names
  every program that did not start, exited or is not online.
- Programs are started directly, never through a shell. Each one's stdout and stderr go to `logs/<program>.log`
  (`logs/broker.log` for the broker), emptied at every start.
- Closing the app's window stops the station, as Ctrl+C does: the app then ends with exit code 0. If the app ends in
  any other way (a crash), the station goes on, so a game and its recording do too, and the app is started again; an
  app that fails within 3 s of its start is not. A `stub` app does neither.
- Any other program that exits on its own is reported and not restarted; the station goes on. What it started is killed, and
  its retained topics are cleared (connected as the user `launcher`, bus fix 4), except `game/state` (GameManager
  restores its game from it), `cs/variables/*` (the Python modules read their values from it) and
  `sys/online/<program>` (its Last Will has set it to false). If the launcher is not connected to the broker at that
  moment, they are cleared once it is connected again.
- If the broker exits, the launcher stops the station and exits with an error: nothing works without the broker.
- While the station runs, saving the configuration file with a new `serial_port` or `camera_index` restarts the
  program that gets it (#401): the bridge for `serial_port`, Vision for `camera_index`, in `cpp` or `python` mode (a
  `stub` gets neither). The launcher reads the file once it has been left alone for 0.5 s, then stops that program
  as at Ctrl+C, clears its retained topics with the same exceptions as on exit, starts it again and waits for its
  `sys/online`. A program that had exited is started again too, for example a bridge that exited because the port
  was wrong. Its log file is kept: the new output follows the line `[launcher] restarted with the saved settings`.
  Every other key (a mode, `cpp_folder`) takes effect at the next start of the station, which the launcher says. A
  file with problems (an empty `serial_port` too) is reported and changes nothing. A file that an editor or a virus
  scanner holds while it is read is tried again for 5 s.
  Change `serial_port` only when no game is playing: while the bridge is away, GameManager pauses, and in AI and PID
  mode the plate levels, but in glove mode the ESP32 sees a lost laptop and keeps following the hand (IF-02) until
  the new bridge sends the paused state. With a wrong port that does not end by itself, and the app's E-STOP cannot
  reach the plate; the E-stop button still works.
- Ctrl+C (or SIGTERM, or closing the terminal on Linux): stops the programs in reverse order, then the broker. Each
  program gets SIGTERM on Linux or CTRL_BREAK on Windows; whatever of it still runs after 5 s is killed. A program
  counts as stopped only when the processes it started have ended too. Nothing is cleared: the station broker keeps
  no retained messages once it stops.
- If the launcher itself ends, on Windows every process it started ends too (a job object per program). On Linux the
  launcher kills each program's process group when it ends normally; if it is killed (SIGKILL) or crashes, only the
  programs themselves end (PR_SET_PDEATHSIG), and processes they started (by tsx, Electron) can stay.

## Tests

`ondos_launcher_tests` (under `ctest`): the configuration checks, the commands of each mode, the retained topics of
each program and the ones cleared on exit, starting, logging, stopping and killing real processes and the processes
they start, noticing a saved configuration file and which programs it restarts, the launcher's broker client against
a broker of its own, and the whole station with a broker of its own and stand-in programs (`tests/fake_program.cpp`):
a program that exits and the process it started, a broker that exits, and saved settings (the broker tests are
skipped without the mosquitto program).
