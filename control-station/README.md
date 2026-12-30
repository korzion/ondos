# E · Control Station

Team: `@korzion/control-station` · Design: *Ondos Module Design*, Part II-E

| | |
| --- | --- |
| Members | Mohammed, Arif, Beyzanur, Süleyman, Yağmur |
| Runs on | Station laptop: desktop app plus background services (Windows and Linux) |
| Languages | C++: the app with the 3D Twin, GameManager, Recorder and replay tool. The TypeScript versions stay until the platform reruns pass (#338) |
| Interfaces | Owns IF-05, IF-07 and IF-09. |

## Port to C++

- GameManager, the Recorder, the replay tool (from `shared/tools/replay`), the one-page UI with the Twin, and the fixture tools go in `control-station/cpp/`.
- Plan, owners and status: row E in [PORTING.md, section 13](../docs/porting/PORTING.md#13-modules).
- The E tests start the programs and read the bus or the log files. They run against the C++ programs; only the Python versions of E-T2 to E-T5 still test the TypeScript app (`run_test` has their C++ versions).
- What the module keeps, ports or deletes is listed in its first port issue.

### Build and test the C++ part

`control-station/cpp/` has the library `ondos::control_station_fixtures` (today: `PretendPlatform`, the C++ version of `fixtures/pretend_platform.py`) and its tests, `ondos_control_station_tests`: unit tests on the fake bus and a comparison test against golden data made with the Python class (`cpp/tests/golden/pretend_platform/`). No broker is needed.

On Linux (Ubuntu 24.04), first install the system packages that vcpkg needs to build GLFW for the app (`cs_app`, #327). The repository has one vcpkg manifest, so every module's build needs them, not only E's. The CI job installs the same list (`.github/workflows/cpp-checks.yml`):

```
sudo apt-get install -y ninja-build libxinerama-dev libxcursor-dev xorg-dev libglu1-mesa-dev pkg-config autoconf autoconf-archive automake libtool
```

From the repository root, with `VCPKG_ROOT` set to your vcpkg folder (vcpkg installs the libraries in the configure step):

```
# Windows (MSVC 2022)
cmake --preset windows-msvc
cmake --build --preset windows-release
ctest --preset windows-release -R PretendPlatform

# Linux (gcc)
cmake --preset linux-gcc-release
cmake --build --preset linux-gcc-release
ctest --preset linux-gcc-release -R PretendPlatform
```

For Debug, use `windows-debug` in the build and test commands (the configure step is the same), or `linux-gcc-debug` in all three Linux commands (it also runs AddressSanitizer and UndefinedBehaviorSanitizer). Without `-R PretendPlatform`, `ctest` runs the tests of every module.

`replay` is the C++ playback tool (`cpp/replay/`, tests: `-R "Replay|SafeReplay"`). Without a mode it waits for the replay commands of the app and reads `recordings/` in the folder it is started from, so start it in `control-station/`:

```
replay                                          # listen mode
replay replay recordings/<game_id>.jsonl --speed 2
replay --port 1884 fixture <file>               # test broker only
```

## Parts (from the design document)

- App: BusClient, TopBar, StartTab, StatusPanel, MazeView, VariablesTab, PlotsTab, Plot, TwinTab, CameraTab, TopicHealthMonitor, ReplayController
- Background processes: GameManager, Recorder
- 3D Twin: ThreeTwinViewport
- Fixture publisher script (in `fixtures/`) for the Dec 4 demo

Sample recordings in `shared/samples/` are owned by E.

The internal folder layout of this module is decided by the module team.

## Desktop app

The [launcher](../shared/cpp/launcher/README.md) starts the C++ app (`cpp/app/`) with the rest of the station. To start it alone, with a broker running, start it in `control-station/`, because the Replay panel lists the files of `recordings/` in the folder the app is started from:

```
../build/windows-msvc/bin/Release/cs_app.exe                       # Linux: ../build/linux-gcc-release/bin/Release/cs_app
../build/windows-msvc/bin/Release/cs_app.exe mqtt://host:port      # another broker
```

It is one page with panels; the View menu opens and closes them. The replay controls are in the Replay panel, a tab beside the Log; see [Replay](#replay).

### TypeScript app (old)

It stays until INT-05 and INT-06 pass again on the platform with the C++ app (#338). To go back to it, set `cs_app` to `python` in `shared/cpp/launcher/station.json`. The main process is in `src/main/`, the UI in `src/renderer/`. The UI imports `shared/` from the repository root (`@shared/bus/bus`, `@shared/topics`, `@shared/mazes/mazes`), so both folders need their packages; otherwise typecheck and build fail with `mqtt` and `ajv` not found:

```
npm ci              # in the repository root: mqtt and ajv for shared/
cd control-station
npm ci              # Electron, electron-vite and electron-builder
```

Then, in `control-station/`:

| Command | What it does |
| --- | --- |
| `npm run dev` | starts the app with live reload |
| `npm run typecheck` | checks the types of the app and GameManager without building |
| `npm run build` | builds the app into `out/` |
| `npm run dist:win` | Windows installer in `dist/` |
| `npm run dist:linux` | Linux AppImage in `dist/` |

The app connects to the broker over WebSocket at `ws://127.0.0.1:9001` (IF-03). Mosquitto opens that port only with the shared config:

```
mosquitto -c ../shared/bus/mosquitto.conf
```

On Ubuntu 24.04 the AppImage needs `sudo apt install libfuse2t64`, or run it with `--appimage-extract-and-run`.

### Maze view

The Start tab's right column shows the maze, north (+y) up: walls, the start cell, the exit marker (green), the path to the exit (yellow) and the ball (a grey ring when it is lost or older than 200 ms). A wall hit (`vision/event`) turns that wall red for 1 s. The path follows `plan/distance_map` from the `ball_cell` of `plan/route` with the shared maze helper (`shared/mazes/mazes.ts`), and is drawn only while the maze, the map and the route have the same `maze_id`, the route is younger than 300 ms and `vision/edit_state` is `clear` (a missing or stale edit state counts as not clear). "No path to the exit" is shown only for a route with status `no_path`. It redraws at 20 Hz while the Start tab is open (`maze_view_rate_hz` follows with the cs variables, #142).

## GameManager

A C++ background process in `cpp/game_manager/`, separate from the app. The [launcher](../shared/cpp/launcher/README.md) starts it with the rest of the station. To start it alone, build it ([above](#build-and-test-the-c-part)), then from the repository root:

```
build/windows-msvc/bin/Release/game_manager.exe                       # broker at mqtt://127.0.0.1:1883
build/windows-msvc/bin/Release/game_manager.exe mqtt://host:port      # another broker
build/windows-msvc/bin/Release/game_manager.exe --config <file>       # another variables file
```

On Linux: `build/linux-gcc-release/bin/Release/game_manager`.

- Its variables are kept in `cpp/config/game_manager_config.json` (IF-07). It creates the file at the first change; git ignores it. A value out of range is limited; a file that cannot be used gives the defaults of E.7, with a warning.
- Without a broker it waits and connects when the broker is there.
- To leave `e_stop`, release the E-stop button first, then press Clear E-stop. While the platform still reports the E-stop, GameManager gives up after 1 s (IF-07), and the TypeScript app shows no message.
- Unit tests and the comparison with the TypeScript GameManager: `ctest --preset windows-release -R "^(GameManager|GameVariables|GameId|WarningRules|Variables(File|Saver))"`.
- E-T2, E-T10 … E-T13 and E-T15 start it themselves (see [Tests](#tests-and-dec-4-demo)).
- The TypeScript GameManager it replaces is still in `game-manager/` (`npm run game-manager`; `python` mode in the launcher). It is deleted after INT-06 passes again on the platform with the C++ one (#324).

## Recorder

A C++ background process in `cpp/recorder/`, separate from the app: it goes on when the app closes. The launcher starts it with the rest of the station. To start it alone, from this folder:

```
../build/windows-msvc/bin/Release/recorder.exe                    # broker at mqtt://127.0.0.1:1883
../build/windows-msvc/bin/Release/recorder.exe mqtt://host:port   # another broker
```

It writes one IF-09 JSONL file per game into `recordings/` in this folder by default. The recording folder and tail duration come from the Control Station variable spec and applied settings (`recording_folder` and `recording_tail_s`). The tail defaults to 2 seconds. The TypeScript Recorder is still in `recorder.ts` (`npm run recorder`; `python` mode in the launcher).

## Station: the background programs in one terminal

The [launcher](../shared/cpp/launcher/README.md) starts the whole station with the C++ programs. `npm run station` is the older way and still starts the TypeScript GameManager and Recorder and the Python replay tool, so do not run it next to the launcher.

GameManager, the Recorder and the shared replay tool (`listen` mode, for the app's replay controls) run outside the app. Run `npm ci` once at the repository root and once in this folder (`concurrently` comes from here). Start the broker first, activate the Python venv (the replay tool is Python), then from this folder:

```
npm run station
```

- Each line starts with the program's name: `[game-manager]`, `[recorder]`, `[replay]`.
- Each program is its own process: if one stops, the others go on, and closing the app stops none of them (E-R5).
- Ctrl+C stops all three.
- **Keep this terminal open during a game.** Closing it stops the programs, and so the recording too.
- The app is started separately (`npm run dev` or the built app).
- The same command works on Windows and Linux (E-R12).
- It always uses the local broker (`127.0.0.1:1883`); for another broker, start the three programs one by one (`npm run game-manager <broker-url>`, ...).
- The programs connect to the broker at start and stop if it is not there; start the broker first. GameManager and the Recorder print "no broker", the replay tool a `ConnectionRefusedError`.

## Replay

The launcher starts the C++ replay tool in listen mode: it waits for the replay commands and plays files of `recordings/` in this folder. In the app, open the Replay panel (a tab beside the Log), choose a recording and a speed (0.5x, 1x, 2x) and press Play. Pause, Play (to continue) and Stop work while it plays. Click or drag the timeline to go to another position; before Play, it chooses where the replay starts. The plots start empty at the new position. The top bar then shows the "Replay" banner, and the panel shows the position and the recorded state, mode, time, progress and result. The list is read again every time it is opened, newest recording first.

A recording can also be played without the app's controls, from this folder:

```
../build/windows-msvc/bin/Release/replay.exe replay recordings/<game_id>.jsonl --speed 1
```

The tool skips every topic whose real writer is online. To see a whole game, set `bridge`, `vision`, `auto_controller` and `game_manager` to `off` in a copy of `station.json` and start the launcher with `--config`.

### With the TypeScript app

The replay controls are on the Start tab (ReplayController). They list the files in `recordings/` in this folder, and the shared replay tool plays the chosen file. `npm run station` starts the tool together with GameManager and the Recorder (see above). To start it alone, from this folder with the Python venv active (it runs `python -m shared.tools.replay listen` from the repository root with the same folder):

```
npm run replay
```

The replay tool skips every topic whose real writer is online, so stop the fixture publisher before a replay. The publisher also has a script: `npm run fixture-publisher` (options after `--`, e.g. `npm run fixture-publisher -- --no-respond`).

Then choose a file and a speed (0.5x, 1x, 2x) and press Play. Pause, Play (to continue) and Stop send `replay_pause`, `replay_resume` and `replay_stop`. While the replay runs, the top bar shows the "Replay" banner and the controls show the recorded state, mode, time, progress and result.

## Watching the bus during the demo

`mosquitto_sub` is hard to follow in the demo: game/state comes 10 times a second. `tools/bus_narrator.py` prints one line per change instead (a command, a state transition, a warning, a program going offline), with who wrote it:

```
python control-station/tools/bus_narrator.py      # from the repository root, venv active, broker running
```

It only listens and publishes nothing. Its unit tests: `python -m pytest control-station/tools -q`.

## Tests and Dec 4 demo

Every test has its inputs in `fixtures/<TEST-ID>/` (input files + a README saying what can be edited) and runs with

```
python run_test.py <TEST-ID>
```

which prints PASS or FAIL for every check. The test computes the expected result itself and never needs another module.

The tests start the C++ GameManager, Recorder and replay tool, so build them first ([above](#build-and-test-the-c-part)). They take it from `build/windows-msvc/bin/Release` (Linux: `build/linux-gcc-release/bin/Release`); `ONDOS_CPP_FOLDER` names another folder, relative to the repository, for example `build/windows-msvc/bin/Debug`. Each test gives GameManager a variables file of its own in `out/`, so it neither reads nor changes the station's values.

| Test | Requirement | Fixtures |
| --- | --- | --- |
| E-T1 Plot rate | E-R1 | [fixtures/E-T1](fixtures/E-T1/) |
| E-T2 Button states | E-R2 | [fixtures/E-T2](fixtures/E-T2/) |
| E-T3 Commands | E-R2 | [fixtures/E-T3](fixtures/E-T3/) |
| E-T4 E-stop not confirmed | E-R2 | [fixtures/E-T4](fixtures/E-T4/) |
| E-T5 Variables | E-R3 | [fixtures/E-T5](fixtures/E-T5/) |
| E-T6 Missing data | E-R4 | [fixtures/E-T6](fixtures/E-T6/) |
| E-T7 Recording | E-R5 | [fixtures/E-T7](fixtures/E-T7/) |
| E-T8 No replay in the recording | E-R5 | [fixtures/E-T8](fixtures/E-T8/) |
| E-T9 Camera and 3D | E-R6 | [fixtures/E-T9](fixtures/E-T9/) |
| E-T10 Game states | E-R7 | [fixtures/E-T10](fixtures/E-T10/) |
| E-T11 Finish | E-R8 | [fixtures/E-T11](fixtures/E-T11/) |
| E-T12 Heartbeat | E-R9 | [fixtures/E-T12](fixtures/E-T12/) |
| E-T13 Warnings | E-R10 | [fixtures/E-T13](fixtures/E-T13/) |
| E-T14 3D Twin | E-R6 | [fixtures/E-T14](fixtures/E-T14/) |
| E-T15 Safe replay | E-R11 | [fixtures/E-T15](fixtures/E-T15/) |
| E-T16 Windows and Linux | E-R12 | [fixtures/E-T16](fixtures/E-T16/) |
