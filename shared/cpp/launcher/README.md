# Launcher

One program that starts the station broker and the programs, writes each program's output to its own log file and
stops everything cleanly (design document IF-03 "Launcher", PORTING.md bus fixes 4 and 6, issue #279).

## Build and run

Built with the rest of the C++ code (`cmake --preset windows-msvc`, then `cmake --build build/windows-msvc --config
Release`). Start it from the repository root, because the station broker settings (`shared/bus/station.conf`) use
paths relative to it:

```
build/windows-msvc/shared/cpp/launcher/Release/launcher.exe                       # shared/cpp/launcher/station.json
build/windows-msvc/shared/cpp/launcher/Release/launcher.exe --config my_station.json
```

Ctrl+C stops the station. No other broker may run on port 1883 (for example the Mosquitto Windows service): the
launcher starts the station broker itself, with the topic ACL of `shared/bus/station.acl`.

## Configuration

```json
{
  "cpp_folder": "build/windows-msvc/bin",
  "serial_port": "COM3",
  "camera_index": 0,
  "programs": {
    "bridge": {"mode": "python"},
    "vision": {"mode": "cpp"},
    "auto_controller": {"mode": "stub", "stub_script": "auto-controller/fixtures/stand_in.py"},
    "game_manager": {"mode": "python"},
    "cs_app": {"mode": "python"},
    "recorder": {"mode": "python"},
    "replay": {"mode": "off"}
  }
}
```

| Key | Meaning |
| --- | --- |
| `cpp_folder` | Folder of the C++ programs, relative to the repository; each one is `<program>` (`<program>.exe` on Windows) |
| `serial_port` | Serial port of the ESP32; given to the bridge as `--port` |
| `camera_index` | USB camera of Vision; given to Vision as `--camera` |
| `programs` | The mode of every program; all seven must be listed |

Modes:

| Mode | Started as |
| --- | --- |
| `cpp` | `<cpp_folder>/<program>`, from the repository root |
| `python` | As before the port: the Python programs with `.venv` Python (`-m bridge` from `tilting-platform/`, `-m vision`, `auto-controller/auto_controller_app.py`, `-m shared.tools.replay listen`); the TypeScript programs of the Control Station with Node.js from `control-station/` (GameManager and the Recorder through tsx, the app through Electron, which needs `npm run build`) |
| `stub` | The Python script `stub_script` (relative to the repository), with `.venv` Python |
| `off` | Not started |

Before anything starts the launcher checks the file and that every program's executable, interpreter and files
exist, and lists each problem with what to do.

## What it does

- Starts Mosquitto with `shared/bus/station.conf`, then the programs that are not `off`, in the fixed order of
  IF-03: bridge, vision, auto_controller, game_manager, cs_app, recorder, replay. It waits for each
  `sys/online/<program>` = true (at most 30 s) before it starts the next one. Replay is not waited for: it is online
  only while it plays a recording.
- Programs are started directly, never through a shell. Each one's stdout and stderr go to `logs/<program>.log`
  (`logs/broker.log` for the broker), emptied at every start.
- A program that exits on its own is only reported on the console; the station goes on and nothing is restarted.
- Ctrl+C: stops the programs in reverse order (SIGTERM on Linux, CTRL_BREAK on Windows, then a kill after 5 s),
  clears the retained topics the started programs own (connected as the user `launcher`), then stops the broker.
- If the launcher itself ends, its programs end too (a job object on Windows, PR_SET_PDEATHSIG on Linux).

## Tests

`ondos_launcher_tests` (under `ctest`): the configuration checks, the commands of each mode, the retained topics of
each program, and starting, logging and killing real processes.
