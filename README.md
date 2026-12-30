<div align="center">

# ONDOS

### A physical maze, a digital twin, and an intelligent way through.

Tilt a real ball maze with your hand, or let an AI or a PID controller play it.

![Course](https://img.shields.io/badge/GTU-CSE%20396-1B2026)
[![C++ checks](https://github.com/korzion/ondos/actions/workflows/cpp-checks.yml/badge.svg?branch=main)](https://github.com/korzion/ondos/actions/workflows/cpp-checks.yml)
![C++17](https://img.shields.io/badge/C%2B%2B-17-13A3A3)
![Platforms](https://img.shields.io/badge/Windows%20%7C%20Linux-13A3A3)

CSE 396 Computer Engineering Project · Gebze Technical University · Group 2 · **Korzion**

[How it works](#how-it-works) · [Control Station](#control-station) · [Modules](#modules) · [Status](#status) · [Run it](#run-it) · [Tests](#tests) · [Documents](#documents)

<img src="docs/media/ondos-ai-game.webp" width="560" alt="The AI rolls the ball through the real maze to the exit, seen by the camera above the plate">

*The AI plays on the real platform, 27 December 2026. Vision draws the walls it read (blue), the ball (yellow), the next part of the route (magenta) and the exit (green).*

</div>

Ondos is a ball-maze game on a platform that tilts in two directions. The player wears a glove with a motion sensor, and the plate follows the hand. A camera above the maze reads the walls, follows the ball and plans the route to the exit. The Control Station runs the game, shows it live and records it.

| Mode | Who tilts the plate |
| --- | --- |
| **Glove** | The player's hand, with vibration warnings in the glove |
| **AI** | A trained neural network that follows the planned route |
| **PID** | A classic controller on the same route, to compare with the AI |

The walls can be moved during a game: the game pauses, Vision reads the new maze and plans a new route, and the operator presses Resume.

## How it works

![Devices and programs: the glove ESP32-C3 talks to the platform ESP32-S3 over ESP-NOW; the platform and the USB camera are connected to the station laptop](docs/module-design/ondos-diagrams/fig02-devices.png)

- **Separate programs, one bus.** The laptop programs exchange JSON messages over MQTT. Modules never call each other's code, and every topic has one writer.
- **One source for the interfaces.** Topic names, message fields, packet layouts and variable ranges come only from [`shared/interfaces/`](shared/interfaces/).
- **Safety on the platform itself.** The ESP32 enforces the tilt limits, the command timeout and the E-stop. If AI or PID commands stop coming, the plate levels.

## Control Station

![The Control Station app during a game: game buttons, status, the maze with the ball and its route, and live plots](docs/media/ondos-control-station.webp)

One page for the operator: game controls, the maze with the ball and its route, live plots, control variables and the E-stop. The 3D Twin shows the plate, the ball and the tilt live:

<img src="docs/media/ondos-3d-twin.webp" width="420" alt="3D Twin: the maze plate with its walls, the ball and the exit">

*Both screenshots show the C++ app with test data.*

## Modules

| Module | Folder | What it does |
| --- | --- | --- |
| A Tilting Platform | [`tilting-platform/`](tilting-platform/) | Two servos, plate IMU, limits and E-stop; the bridge between the ESP32 and the bus |
| B Glove Controller | [`glove-controller/`](glove-controller/) | Measures the hand tilt, sends it over ESP-NOW and plays the vibration warnings |
| C Vision | [`vision/`](vision/) | Follows the ball, reads the maze, detects a hand and plans the route |
| D Auto Controller | [`auto-controller/`](auto-controller/) | AI and PID controllers; offline training in [`ai/`](auto-controller/ai/) |
| E Control Station | [`control-station/`](control-station/) | Game states and rules, operator app with live plots, camera and 3D Twin, game recorder and replay |
| Shared | [`shared/`](shared/) | Interfaces, bus helpers, maze files, launcher and test base |

Each module folder has its own README with its parts, commands and tests.

## Status

*30 December 2026*

On 27 December the whole station ran in C++ on the real platform for the first time. Glove, PID and AI games all reached the exit, and a PID game continued after a wall was added in the middle of it.

All seven laptop programs (platform bridge, Vision, Auto Controller, GameManager, recorder, Control Station app and replay tool) now have a C++17 version, and that station ran all of them in C++. The steps in [Run it](#run-it) start the same setup. On 29 December the last integration tests, INT-01 (platform and glove) and INT-06 (E-stop and lost connections), passed with the C++ programs.

The default [`station.json`](shared/cpp/launcher/station.json) starts every program in C++. The old Python and TypeScript versions stay in the repository until the final cleanup.

Still open:

- The remaining tests in C++ ([#336](https://github.com/korzion/ondos/issues/336)) and the final cleanup ([#339](https://github.com/korzion/ondos/issues/339))

The plan is in [PORTING.md](docs/porting/PORTING.md); daily progress is on the [team activity page](https://korzion.github.io/ondos/).

## Run it

These steps run the whole station in C++; they need no Python or Node.js. The [installation guide and user manual](docs/guide/README.md) has every step in detail, from the firmware to playing a game.

**You need**

- Windows with Visual Studio 2022 (C++), or Ubuntu 24.04 with gcc
- CMake 3.25 or newer, and [vcpkg](https://github.com/microsoft/vcpkg) with `VCPKG_ROOT` set to its folder
- [Mosquitto](https://mosquitto.org/download/) installed but not running: the launcher starts its own broker on port 1883
- For a real game: the platform, the glove and a USB camera above the maze

On Linux, first install the [system packages](control-station/README.md#build-and-test-the-c-part).

**1. Build**, from the repository root. The first configure takes long, because vcpkg builds OpenCV and the other libraries.

```
# Windows
cmake --preset windows-msvc
cmake --build --preset windows-release

# Linux
cmake --preset linux-gcc-release
cmake --build --preset linux-gcc-release
```

**2. Configure.** Copy [`shared/cpp/launcher/station.json`](shared/cpp/launcher/station.json) to `my_station.json` in the repository root (keep it out of git) and change:

- `serial_port` to the port of the platform, for example `COM3` or `/dev/ttyUSB0`
- `camera_index` to the camera above the maze
- on Linux, `cpp_folder` to `build/linux-gcc-release/bin/Release`

For a real game, the marker size and positions in [`vision/config/vision_config.json`](vision/config/vision_config.json) must match your maze plate.

**3. Start**, from the repository root:

```
build/windows-msvc/bin/Release/launcher.exe --config my_station.json      # Windows
build/linux-gcc-release/bin/Release/launcher --config my_station.json     # Linux
```

The launcher starts the broker and every program, and opens the app. Each program writes its log to `logs/`. Closing the app or pressing Ctrl+C stops the station. All settings are in the [launcher README](shared/cpp/launcher/README.md).

**Firmware** is built with [PlatformIO](https://platformio.org/): run `pio run -t upload` in [`tilting-platform/firmware/`](tilting-platform/firmware/) (ESP32-S3) and in [`glove-controller/firmware/`](glove-controller/firmware/) (ESP32-C3).

## Tests

The C++ unit, comparison and requirement tests that need no hardware run with one command, and on every pull request on Windows and Linux:

```
ctest --preset windows-release          # Linux: linux-gcc-release
```

The design has 41 requirement tests, from A-T1 to E-T16. Each has its inputs in `<module>/fixtures/<TEST-ID>/` and prints PASS or FAIL. Each module's README lists its tests and how to run them.

## Repository layout

```
tilting-platform/     A: ESP32-S3 firmware, platform bridge
glove-controller/     B: ESP32-C3 firmware, test receiver
vision/               C: camera, ball, maze and route
auto-controller/      D: PID and AI controllers, training, models
control-station/      E: app, GameManager, Recorder, replay
shared/               interfaces, bus helpers, mazes, launcher, test base
docs/                 design document, port plan, proposal, presentation, films
dashboard/            source of the team activity page
```

The C++ code of a module is in `<module>/cpp/`; the Python and TypeScript next to it is the version being replaced.

## Documents

| Document | What it is |
| --- | --- |
| [Module Design Document](docs/module-design/Ondos%20Module%20Design.md) | Architecture, interfaces, requirements and tests; the code follows it |
| [Installation guide and user manual](docs/guide/README.md) | How to set up the station, play, and solve problems (draft) |
| [PORTING.md](docs/porting/PORTING.md) | The move to C++: goal, plan and reasons |
| [CONTRIBUTING.md](CONTRIBUTING.md) | Team workflow and code rules (English and Turkish) |
| [docs/](docs/) | Project proposal and presentation |

## Concept films

Two early design studies of Ondos. They show the idea, not the finished product. Click a film to watch it with sound.

| Blueprint | Product film |
| --- | --- |
| [![Ondos concept film: Blueprint](docs/media/ondos-concept-01-blueprint.webp)](docs/media/ondos-concept-01-blueprint.mp4) | [![Ondos concept film: Product film](docs/media/ondos-concept-02-product-film.webp)](docs/media/ondos-concept-02-product-film.mp4) |

## Team

Ahmet Arif Aygün · Beyzanur Bilir · Enis Talha Şahin · Süleyman Mevlid Uzun · Mohammed Z A Alaklouk · Talha Tanrıverdi · Mert Sezer Güler · İbrahim Ahmetoğlu · Yağmur Gül · Aayan Mustafa
