# Ondos – port to C/C++

The single source for the port. Read it at the start of every task: find your module's row (section 13) and the current phase. Rules for code and PRs are in [CONTRIBUTING.md](../../CONTRIBUTING.md#c-port).

> **Current phase (13 Dec 2026):** Phase 0 – Foundation and Phase 1 – Hardware and bench. Next: integration tests on today's (Python) system from Wed 16 Dec.

## Contents

1. [Goal and final state](#1-goal-and-final-state)
2. [Calendar and phases](#2-calendar-and-phases)
3. [How the work runs](#3-how-the-work-runs)
4. [Architecture after the port](#4-architecture-after-the-port)
5. [shared/cpp](#5-sharedcpp)
6. [Libraries](#6-libraries)
7. [Training](#7-training)
8. [Target selection](#8-target-selection)
9. [Control Station UI](#9-control-station-ui)
10. [Tests](#10-tests)
11. [CI](#11-ci)
12. [Cleanup](#12-cleanup)
13. [Modules](#13-modules)
14. [What stays outside C/C++](#14-what-stays-outside-cc)
15. [Measurements](#15-measurements)
16. [Final documents](#16-final-documents)
17. [Open items](#17-open-items)

## 1. Goal and final state

- **Final:** the integrated system with a live demo, an installation guide and a user manual. Final day: **Wed 30 December** (each group chooses 28 or 30; ours is 30). Our deadline: **Sun 27 December**, with the full system running integrated and every document finished.
- **Language share:** at least **85% C/C++** on the GitHub language bar of the repository; our target is **90%**. Every file that stays in another language has a written reason (section 14).
- **Improvement:** the old state (tag `v0.3-module-demo`, commit `5a5d75c`) is compared with the final state using the same measurements (section 15).
- **Target selection:** the maze target is selectable from the computer (section 8).
- **Extra task:** none given so far (20 Dec), and the instructor does not always give one. If one comes, we do it on the last weekend (26–27 December).
- **Final repository:**
  - Every runtime program is C++; the firmware stays C++ (PlatformIO).
  - The only Python left is the learning step of training (section 7) and, if not rewritten in time, `gen.py` and the dashboard, each with a written reason.

Starting point, measured on `1c4a927`: Python 77.5%, TypeScript 11.5%, C++ 8.9% (firmware only), HTML/CSS 2.1%. Runtime code is about 13 000 lines and tests about 23 000.

## 2. Calendar and phases

| Date | Milestone |
| --- | --- |
| Sun 13 Dec | Issues opened; documents updated |
| Mon 14 Dec | 12:00 everyone assigned in their module; evening check-in (20–30 min); `shared/cpp` headers ready and agreed |
| Wed 16 Dec | New platform ready; INT tests on the Python system start (in person) |
| Sun 20 Dec | INT tests pass on Python; bridge, D runtime and GameManager switched to C++; language bar measured; training option decided |
| Wed 23 Dec | All modules switched to C++; final measurements taken |
| 24–27 Dec | Documents, presentation, rehearsal on the demo laptop (Windows); extra task, if one comes, on 26–27 Dec |
| Sun 27 Dec | Everything finished |
| Wed 30 Dec | Final |

| Phase | Dates | What |
| --- | --- | --- |
| 0 Foundation | 13–15 Dec | Documents, `shared/cpp` headers, CMake and vcpkg, CI, bus fixes on today's system |
| 1 Hardware and bench | 13–16 Dec | New platform, bench (plate, fixed camera, glove, laptop), tilt limit and target sticker tests |
| 2 Integration | 16–20 Dec | INT-01 … INT-07 on today's system, in person, with the Recorder on |
| 3 Port and switch | 14–23 Dec | C++ parts per module, then one switch PR per module |
| 4 Finish | 24–27 Dec | Final cleanup, measurements, documents, presentation, rehearsal |

Critical path: `shared/cpp` headers and CMake → Bus and EventLoop → first C++ processes → switches → final cleanup → rehearsal. Hardware path: new platform → bench → INT tests → switches.

Everyone posts the days they are busy; integration needs in-person meetings.

## 3. How the work runs

The rules are in [CONTRIBUTING.md](../../CONTRIBUTING.md#c-port) (folder, frozen Python, part PR, switch PR, comparison test, runner rule, event loop, C++ code rules, CI, reviews). In short:

- **Integration first:** this week the INT tests run on today's Python system. A part whose behaviour depends on integration switches to C++ only after its INT tests pass on Python, so bugs are not ported.
- **Parts that will not change** (PID, MazeGrid, Twin, GameManager, …) start at once, once the `shared/cpp` headers exist.
- **Python is frozen.** Integration fixes are labelled `also-fix-in-cpp` and linked to the port issue.
- **Switch order:** the Control Station app switches last: after every program that acts on `cs/command` (the bridge, Vision, GameManager, the replay tool), because it waits for their replies, and after the Auto Controller, which reads `cs/variables` and would lose its values once they are no longer retained.
- **Folder:** `<module>/cpp/` during the transition; the final cleanup PR moves it to the module root.
- **Ownership:** whoever wrote a part in the earlier issues ports it, tests included. New work is assigned at the check-in; load is rebalanced when needed.
- **AI tools:** see [CONTRIBUTING.md](../../CONTRIBUTING.md#ai-tools).

## 4. Architecture after the port

Unchanged in principle:

- Separate processes that talk only through **MQTT** topics: JSON messages with the envelope (`timestamp_s`, `seq`, `version`, `writer`). Topics, schemas, IF contracts and test IDs stay.
- Modules never call each other's code. A C++ module does not care whether the other side of a topic is Python or C++.
- **One event loop per C++ process:** serial data, MQTT messages and timers one after another in one thread, no locks. Blocking work (camera frames, Vision's edit detection, file dialogs, heavy computation) runs in a helper thread and posts its result into the loop's queue. For camera frames only the latest one is kept.
- **Freshness checks stay** (separate processes publish at their own rates); in C++ they are one shared helper in `shared/cpp`.
- **Safety checks stay regardless of anything else:** the bridge's 300 ms gate on `game/state`, the firmware's checks, the E-stop path. They work even if the launcher is not used or crashes.
- **Launcher:** one C++ program that starts the broker and the processes. Per module: `cpp`, `python`, `stub` or `off`. It waits for each `sys/online/<program>`, writes each process's output to its own log file and stops everything cleanly. Owners: Arif and Mohammed.

### Bus fixes

| # | Fix | When | Owner |
| --- | --- | --- | --- |
| 1 | **Topic ownership in the broker:** Mosquitto `acl_file`; each process connects with its own username; only the owner may publish a topic. Replay, stubs and the fixture publisher publish on real topics, so the ACL allows them too. The launcher has its own username, allowed to clear retained topics. The ACL is used only on the station broker that the launcher starts; the brokers of the test runners stay open, because the runners publish as stand-ins for other writers. | Now, today's system too | Mohammed |
| 2 | **Every command and variable change gets a reply:** `cs/command` and `cs/variables/<key>` carry a `request_id`; each program that acts on the command, or the owner of the key, answers on `sys/reply/<program>` (#269, #365). `rejected` (refused, nothing changed), `done` (it took effect) and `failed` (accepted, but it did not work) are last replies; `accepted` (working on it) is followed by `done` or `failed`. `rejected` and `failed` carry a reason. A command that finishes at once gets one reply, `done` or `rejected`; a variable change too, with `cmd` null. `read_maze` is answered by Vision only, `e_stop` / `clear_e_stop` by GameManager and the bridge; who answers each command is in IF-07. If no first reply arrives within the reply timeout (`COMMAND_REPLY_TIMEOUT_MS`, 1 s), the Control Station shows "no reply" and stops waiting; after `accepted` it shows "in progress" until the last reply or until the program goes offline (exception: `calibrate_glove`, IF-07). Until the Control Station switches to C++, `request_id` is optional; a C++ receiver replies when it is present. | In the C++ versions | Mohammed + Arif |
| 3 | **Commands are never retained:** `cs/variables/<key>` carries one change and is not retained; each module stores its own values in its own config file. For Vision this replaces the `fixtures/real-plate/variables.jsonl` workflow. C++ modules ignore retained `cs/variables` messages. | In the C++ versions | Mohammed + Arif |
| 4 | **The launcher owns the lifecycle:** fixed start order (IF-03); when a process exits, the launcher clears the retained topics it owns, and again before restarting it. Kept: `game/state` (GameManager restores from it), `cs/variables/<key>` (the modules read it while it is retained) and `sys/online/<program>` (set by the Last Will). | Now | Arif + Mohammed |
| 5 | **One source for shared rules:** type, range and default of every variable and the commands allowed in each game state live in `shared/interfaces`; `gen.py` generates them for the firmware, the C++ processes and the UI. | Now | Arif + owners |
| 6 | **Hardware settings at start:** `serial_port` and `camera_index` live in the launcher configuration; changing one restarts that process. The runtime port switch leaves the bridge. Interface change: both leave `shared/interfaces/variables.json`. | Now, today's system too | Mohammed (bridge), Talha (Vision) |

## 5. shared/cpp

The C++ counterpart of today's `shared/`. Header owner: **Arif**. Headers ready and agreed by **Mon 14 Dec evening**; after that everyone works against them, with fake implementations where a body is missing.

| Part | Body written by |
| --- | --- |
| Bus (online/LWT, retained, latest message), EventLoop (posting from other threads, queue-wait measurement), clock, freshness helper | Arif |
| C++ output of `gen.py`: topic constants, message structs, checks, shared rules | Arif |
| TestSuite (same PASS/FAIL output as today, fixture folder, JSON loading) | Arif |
| MazeGrid, BFS and route, BallFilter | C (whoever wrote the Python) |
| IF-09 recording read/write | Arif |
| Serial port helper (Asio, DTR/RTS off) | Mohammed |

CMake and the common CI: Arif. Mosquitto ACL: Mohammed.

**Checks in the generated code** follow the Checks rule of IF-07.

**`gen.py`:** stays Python during the transition (old versions need its `.py`/`.ts` output) and gains a C++ output now. At the end it is rewritten as a small C++ command-line tool run by CMake; if there is no time, it stays with a written reason (0.7% of the repository).

## 6. Libraries

| Library | Used for | Why |
| --- | --- | --- |
| C++17 | Everything | The firmware is `gnu++17`; `ondos_framing.h` and `ondos_packets.h` compile on the ESP32 and the laptop |
| CMake + vcpkg (manifest mode, binary caching) | Build | One build on Windows and Linux; pinned dependencies; cached in CI |
| libmosquitto | MQTT | Client library of the broker we already use |
| nlohmann/json | JSON messages and files | Header-only, plain C++ types |
| GoogleTest | Unit tests | Standard, runs under `ctest` |
| OpenCV 4.x (pinned: 4.14.0 from the vcpkg baseline; only the features Vision uses) | Vision | Same algorithms as today; pinned because a Vision test broke on 5.0 |
| Standalone Asio (`serial_port`) | Serial port (A bridge, B bench tools) | One helper in `shared/cpp`; DTR/RTS off, otherwise the glove resets |
| Dear ImGui (docking) + ImPlot + GLFW + OpenGL 3.3, glm, stb_image, portable-file-dialogs | Control Station UI and Twin | One page with docking and live plots, same on Windows and Linux. Not Qt |
| Bullet3, pybind11 | Training environment (option B) | Environment in C++, used from Python for the learning step |
| No JSON Schema validator | Message checks | Our schemas are 2020-12 with `unevaluatedProperties`, which the C++ validators do not fit; `gen.py` generates structs with `from_json`/`to_json` and the required, enum and range checks |
| Hand-written MLP | AI inference at runtime | Weights exported from Stable-Baselines3 to JSON, checked against golden vectors. No PyTorch, ONNX or LibTorch at runtime |

Compilers: MSVC 2022 on Windows, the gcc of Ubuntu 24.04 on Linux.

## 7. Training

- **Option B (planned):** only the learning algorithm (BC, PPO, the training script, model saving) stays in Python. TrainEnv, PlateWorld, SimulatedVision, the Evaluator and the RecordingReader move to C++ (Bullet) and are used from Python through pybind11. PID is exposed too, because training uses PID demonstrations.
- **Fallback option A:** the whole training chain stays in Python. Decided on **Sun 20 Dec** when the language bar is measured (open).
- The model is retrained on the C++ environment. Training is short and runs on Linux.
- RecordingReader separates training rows by target as well as by `maze_id` (D-R6).
- The AI was trained with one exit only. Other targets are checked in the Evaluator; if the AI does badly, the final shows target selection with PID.
- Real recordings and video for training are collected on the new platform from 16 Dec, with today's Python system.
- Justification document for the Python part: İbrahim. Reasons: offline only, never runs during a game, uses the tested reference implementation (Stable-Baselines3); the runtime has no Python.

## 8. Target selection

- The target is selected **only in the Control Station**, by clicking a cell in the 2D maze view, and only in `setup` and `ready`. The Twin only shows the current target.
- `cs/command` gets `set_target` with the field `target_cell` (a cell).
- `vision/maze` gets `target_cell` (cell or null; null = the exit marker). `maze_id` stays the same when the target changes.
- `plan/distance_map` and `plan/route` carry `target_cell` too, so a route for an old target can be told apart from the new one.
- `target_cell` is required in all three topics; today's Python Vision writes the current target, or null. The interface change adds `"target_cell": null` to every committed fixture that carries these topics, with a script; null is the exit marker, today's behaviour, so every existing test passes unchanged. The owners of the touched fixtures (C, D, E) review it.
- `is_on_exit` means "on the selected target": the measured ball centre is within `exit_radius_mm` of the target cell centre.
- With a selected target the maze scan does not need the physical exit marker. Without a selection, today's exit marker behaviour stays. When no exit marker is found, `exit_cell`, `exit_x_mm` and `exit_y_mm` give the selected target (its cell and the cell centre) and `exit_radius_mm` stays as it is (#268).
- Owners: schema and UI E (Arif); Vision side C (Talha).
- If `paused` is allowed later: the start distance for progress is reset, and Resume waits for the new route, as after a maze change.
- **Physical target:** it stays in one place; the target changes only in the Control Station (decided 20 Dec, #271). A thin sticker is tried on the new platform: with the plate's small tilt a slow ball may not climb even a thin edge, so check that the ball rolls onto it; if not, the default target is printed on the plate.

## 9. Control Station UI

- ImGui + ImPlot, **one page with docking**, details in pop-ups. Written directly in C++; there is no tab-based intermediate version.
- The drawing code is new. The logic comes from the old code (button states, replay states, topic health, BusClient), and the log lines that tests read stay the same.
- Panels: GamePanel (was StartTab), VariablesPanel, PlotsPanel, CameraPanel and TwinPanel, plus TopBar, StatusPanel, MazeView (with target selection), TopicHealthMonitor and ReplayController. The Tab base class goes.
- CameraPanel is **closed by default** and subscribes to `vision/image` only while open.
- TwinPanel shows the ball position (x, y in mm) and the plate tilt per axis (roll and pitch in degrees) as plain numbers.
- GameManager and the Recorder are separate headless C++ processes.

## 10. Tests

- Tests move with their module, not at the end.
- **Until a module switches,** its Python runner is the safety net and runs against the C++ binaries where it can:
  - **Run unchanged against the binary** (they start the process and use the bus or log files): A-T1 … A-T4, D-T4, all E tests.
  - **Rewritten in C++ with the module** (they import Python classes): all C tests; D-T1, D-T2, D-T3, D-T5, D-T6, D-T7; the B-T1 … B-T4 analyses.
  - A-T5 talks to the ESP32 directly and does not depend on the bridge's language.
- **Runner parts that change at the switch:**
  - A: the bridge start command in `fixtures/laptop_stand_in.py` (today `python -m bridge`) becomes configurable.
  - D: the runner imports `pid_controller` and `ai.recording_reader` at the top; the D switch removes these imports.
  - E: the Electron start is replaced; the log-file environment variables stay; the `npm` build step of E-T16 becomes the C++ build.
- **New command:** `run_test <TEST-ID>` (one C++ executable per module), same PASS/FAIL output as today.
- **Comparison test** in every part PR (CONTRIBUTING). Existing fixtures are used where they fit, e.g. D-T5 `sequences.json`.
- **Redundant guards:** guards that the new design makes impossible (e.g. the bridge's runtime port switch, its locks, handling of retained or repeated `cs/variables`) are not ported to C++ and are left out of the comparison tests. Each module lists them in its first port issue. The Python code keeps them until it is deleted.
- **Unit tests are ported selectively.** Tests of logic-heavy parts stay: PID, filter, BFS and route, framing, bridge gate, GameManager states, maze reading. Each module lists what it keeps, ports or deletes in its first port issue.
- Small `.jsonl` golden recordings may go into the repository; video clips go to Drive (CONTRIBUTING rule 5).
- **INT tests** (design document 9.1) are mostly manual bench procedures: run by hand following the document, with the Recorder on, results in a checklist. Checks that we automate are written in C++ with the TestSuite. No new Python test code.

## 11. CI

- One GitHub Actions workflow for the C++ side, on every PR and every push to `main`.
- Linux (gcc): Debug with ASan and UBSan. Windows (MSVC): Release.
- Warnings are errors in our code, not in vcpkg dependencies. vcpkg binary caching; with the cache a run stays under 15 minutes. A run that has to build the packages (after `vcpkg.json` changes) builds OpenCV too and may take up to the job limit of 60 minutes.
- `ctest`: all C++ unit tests and the requirement tests that need no hardware. Bus tests on Linux with a Mosquitto service. Hardware tests are skipped explicitly ("needs hardware"), never counted as passed. Logs are uploaded as artifacts on failure.
- The existing Python workflows stay until their runners are ported.
- **Language bar:** the percentage is posted on every PR, computed by a script in the repository that reproduces GitHub's numbers byte for byte; the final measurement uses the same script. Informational for two weeks, then red below 88%.
- Branch protection: Linux build, Windows build and tests are required checks; one approval.

## 12. Cleanup

Done after the tag `v0.3-module-demo`. Cleanup PRs: Arif.

**Delete** (no requirement test depends on them):

| Files | Also remove | When |
| --- | --- | --- |
| `tilting-platform/demo_all.py`, `demo_glove.py`, `demo_led.py`, `demo_live.py`, `demo_maze.py` | README section "Demo scripts (not A-T tests)" | After `run_test.py`'s A-T5 has the checks of `demo_all.py`'s A-T5 that it lacks (through the bridge, software E-stop while targets are still coming) |
| `glove-controller/tools/demo_console.py`, `glove-controller/tests/test_demo_console.py` | README section "Live demo with the receiver board" | Now |
| `vision/tools/demo_commands.py`, `vision/tests/test_demo_commands.py`, `vision/tests/test_demo_commands_tool.py` | README section "The demo with a recorded clip" | Now |
| `auto-controller/tools/` (`command_narrator.py`, `command_view.py`, `sim_view.py`, `d_t4_cases.py` and their four tests) | README sections "Watching the answers during the demo" and "Demo windows" | Now |
| `control-station/tools/bus_narrator.py`, `control-station/tools/test_bus_narrator.py` | README section "Watching the bus during the demo" | Now |

**Keep and port:**

| Today | In C++ |
| --- | --- |
| The 41 requirement tests | `run_test <TEST-ID>` of each module |
| `tilting-platform/tools/pretend_esp32.py` | A tool |
| `control-station/fixtures/fixture_publisher/`, `pretend_platform.py`, `game_world.py` | E fixture tools |
| `shared/tools/replay` (replay, fixture and listen modes) | E replay, part of the E port |
| `glove-controller/tools/bt1_analysis.py` … `bt4_analysis.py`, `session_log.py` | B analyses and runner |
| `glove-controller/tools/bench_session.py`, `capture_serial.py`, `line_joiner.py`, `serial_port.py` | B bench tools (lowest priority; if cut, B-T logs cannot be re-recorded) |
| `vision/demo_view.py` | C++ Vision `--show` / `--side-by-side` |
| `vision/tools/video_to_clip.py` | C++ Vision `--convert` |

**Dashboard:** stays in this repository (moving it could break links), listed in section 14; may be rewritten later.

**Final cleanup PR:** deletes the remaining Python (`shared/` Python, old runners) and the WebSocket listener (port 9001) in `shared/bus/mosquitto.conf`, and moves each `<module>/cpp/` to the module root.

## 13. Modules

| Module | Today runs as | First work (owners) | C++ code | Switched |
| --- | --- | --- | --- | --- |
| A Tilting Platform | Firmware C++; bridge Python | Bridge (~730 lines) and `pretend_esp32` with the Asio serial helper (Mohammed). A-T5 in `run_test.py` gets the bridge checks of `demo_all.py` (Beyzanur). New platform print, target Wed 16 Dec evening (Beyzanur). `max_tilt_deg` (default 12, range 0–15; mechanical limit measured about 5.6°) re-tested on the new platform, then updated (Beyzanur). IF-01 byte layout finalised in INT-01. | `tilting-platform/cpp/` | no |
| B Glove Controller | Firmware C++; analyses, runner and bench tools Python | Analyses `bt1`–`bt4` and bench tools (Aayan); `run_test` (Arif). Bench tools last; cut first if time runs short. | `glove-controller/cpp/` | no |
| C Vision | Python | Talha: VisionNode skeleton with fake parts first, then MazeReader, overlay, `--convert`. Mert: BoardCalibrator, then EditDetector, EditStateFlow and EditMonitor (EditMonitor stays a helper thread). MazeGrid, BFS and BallFilter in `shared/cpp` (C). In clip mode EditDetector takes its clock from the frame timestamps, so edit-state tests are deterministic. | `vision/cpp/` | no |
| D Auto Controller | Runtime and training Python | PIDController, OutputShaper and D-T5 (Süleyman); ObservationBuilder and action scaling (owner open); AIController, MLP from JSON with golden vectors (Talha); TrainEnv family with Bullet and pybind11 (Yağmur). No bus needed for the first PR. | `auto-controller/cpp/` | no |
| E Control Station | GameManager C++ (its TypeScript version is deleted after the INT-06 rerun, #324); Recorder and app TypeScript; replay tool Python | GameManager as a headless C++ process (Süleyman); E-T2 and E-T15 also start GameManager. IF-09 recording, Recorder and replay (Arif). UI, one page (Arif + Mohammed). Twin (Yağmur). Test runner parts are ported by the owner of the part each test checks. | `control-station/cpp/` | GameManager only |
| Shared | Python and TypeScript | Section 5 | `shared/cpp/` | – |

Each module's first port issue lists what it keeps, ports or deletes, including the redundant guards it does not port (section 10).

## 14. What stays outside C/C++

To be filled; each reason goes into the justification document.

| Part | Language | Reason | Written by |
| --- | --- | --- | --- |
| Learning step of training (option B) | Python | to be written | İbrahim |
| `gen.py`, if not rewritten | Python | to be written | Arif |
| Dashboard (`dashboard/`) | Python, HTML | to be written | Arif |

## 15. Measurements

Taken on `v0.3-module-demo` and on the final state with the same scripts:

- Auto Controller start-up (13–14 s today, because of PyTorch)
- D-T4 stability over repeated runs
- E-T14 on a 60 Hz screen (fails today)
- Vision CPU and frame time with the real camera; `frame_age_ms` with the real camera
- End-to-end latency: frame arrival → bridge serial write
- Process memory
- Install size (`.venv` + `node_modules` ≈ 1.6 GB today)
- Number of languages each shared rule is written in (2 today)

Decision latency is already about 1.3 ms; it is not presented as an improvement.

## 16. Final documents

| Document | Owner |
| --- | --- |
| Installation guide and user manual, assembled from the module READMEs | Arif |
| Final documentation: what was done, what changed | open |
| Justification for the non-C++ part | İbrahim (training), Arif (the rest) |
| Measurement comparison, old vs new | open |
| Presentation | open |

Each module updates its README (build, run, test) in its switch PR. An A3 poster is not planned unless the instructor asks.

## 17. Open items

- `max_tilt_deg` after the re-test on the new platform.
- Training option: B, or fallback A; decided Sun 20 Dec.
- Event loop and libmosquitto integration on Windows, to verify in the first days.
- Bench: Beyzanur sets up the bench and schedules the INT days; each session needs the owners of the modules it touches. Place and times open.

### Load check

- One day in an estimate is 6 focused hours.
- Each person gives their available hours per day for 13–23 Dec.
- Each owner checks the estimates of their issues.
- Estimates and available days are compared per person; where they do not fit, the cut list below is applied.
- The real constraints are the waiting points: the `shared/cpp` core, the platform and bench, the INT tests and reviews.

### Cut list

Decided on Sun 20 Dec with the language-bar measurement, in this order:

1. B bench tools (`bench_session`, `capture_serial`, `line_joiner`, `serial_port`).
2. Fixture generators: a generator that a test runs at test time from editable parameters is ported; one that only produced data once is deleted, and its data is kept with its parameters in the fixture README.
3. `gen.py` as a C++ tool.
4. Training: fallback A.
