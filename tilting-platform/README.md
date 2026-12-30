# A · Tilting Platform

Team: `@korzion/tilting-platform` · Design: *Ondos Module Design*, Part II-A

| | |
| --- | --- |
| Members | Beyzanur, Enis Talha, Mohammed, Aayan |
| Runs on | Platform ESP32 (ESP32-S3); platform bridge on the station laptop |
| Languages | C++ (PlatformIO) on the ESP32; C++17 for the bridge; Python 3.11 for the tests |
| Interfaces | Owns IF-02. Uses IF-01, IF-05, IF-06, IF-07. |

## Port to C++

- The C++ bridge and `pretend_esp32` go in `tilting-platform/cpp/`. The firmware stays as it is.
- Plan, owners and status: row A in [PORTING.md, section 13](../docs/porting/PORTING.md#13-modules).
- What the module keeps, ports or deletes (bridge unit tests, demo scripts) is listed in its first port issue.

## Parts (from the design document)

- Firmware (ESP32-S3): PlatformController, MotorController, IMUHandler, SafetyManager, GloveHandler, SerialHandler
- Platform bridge (C++): PlatformBridge, MQTTHandler
- Serial test script for the Dec 4 demo

Serial packet headers (IF-02) in `shared/` are owned by A. Firmware and bridge use the generated packet definitions in `shared/firmware/include/` (C++) and `shared/protocol/` (Python) instead of writing packet structs by hand; the byte layout is a DRAFT to be confirmed by A and B (`shared/interfaces/README.md`).

The internal folder layout of this module is decided by the module team.

## Firmware unit tests

The Unity tests in `firmware/host_tests/` run on the PC and need no ESP32:

```
cd firmware
pio test -e native
```

MotorController's own tests are separate; the command is at the top of `firmware/test/test_motor_controller.cpp`.

## Platform bridge

Connects the ESP32 (USB serial, IF-02) to the MQTT bus. A C++ program in `cpp/bridge/`: one event loop, no threads of its own and no locks. The [launcher](../shared/cpp/launcher/README.md) starts it with the rest of the station. Only one program can have the serial port, so never start two bridges.

> **Warning: don't run the bridge with the servos powered yet.** The bridge resends Settings every second (an ESP32 that restarted gets its limits back), and sends a saved `e_stop` before any other packet after it reconnects. Until these are checked on the board, test with the servos unpowered.

Build and test (Windows, from the repository root; needs CMake, Visual Studio 2022 and `VCPKG_ROOT`; on Linux use the presets `linux-gcc-release` to run the bridge and `linux-gcc-debug` for the tests, after installing the system packages listed in [the Control Station README](../control-station/README.md#build-and-test-the-c-part)):

```
cmake --preset windows-msvc
cmake --build --preset windows-release
ctest --preset windows-release
```

Run it alone, from the repository root, with the broker running (`mosquitto -c shared/bus/mosquitto.conf`):

```
build/windows-msvc/bin/Release/platform_bridge.exe --port COM5
```

On Linux: `build/linux-gcc-release/bin/Release/platform_bridge --port /dev/ttyUSB0`.

- `--port` is required. It is read once at start; to use another port, restart the bridge. After a USB unplug the bridge reconnects to the same port. It also opens the port again when the board sent packets before and then none for 3 s: the USB of the ESP32 can stop sending while the port stays open.
- The platform and glove variables are kept in `cpp/config/bridge_config.json` (`--config` for another file). The bridge creates it at the first change; git ignores it.
- `--broker-host` / `--broker-port` point the bridge at another broker (default `127.0.0.1:1883`), `--inject` is for A-T2, and `--help` lists all options.
- Without a broker the bridge keeps trying to connect.
- Watch the output with `mosquitto_sub -t "platform/state" -t "glove/state" -v`.
- Without the board: `python tools/pretend_esp32.py` plays the ESP32 over TCP, and the bridge runs with `--port socket://127.0.0.1:7000` (see [tools/README.md](tools/README.md)).
- A command or variable change with a `request_id` is answered on `sys/reply/bridge` (IF-07). With `socket://`, a reply can come up to 2 s late while the pretend board is not running, because Windows waits that long for a closed TCP port.

A-T3, A-T4 and the last part of A-T5 start the bridge themselves, so build it first. They take it from `build/windows-msvc/bin/Release` (Linux: `build/linux-gcc-release/bin/Release`); `ONDOS_CPP_FOLDER` names another folder, relative to the repository, for example `build/windows-msvc/bin/Debug`. Each test gives it a variables file of its own in the temp folder, so it starts with the defaults and neither reads nor changes your `cpp/config/bridge_config.json`. For A-T1 and A-T2 start the bridge by hand.

`ONDOS_BRIDGE_CMD` replaces the whole command (PowerShell, from `tilting-platform/`). It is split like a shell would, so put a path with spaces in quotes and write it with `/`, not `\`. The test adds `--port`, `--broker-host` and `--broker-port` itself. Give `--config` with a file of its own:

```
$env:ONDOS_BRIDGE_CMD = '"C:/path/to/platform_bridge.exe" --config "C:/path/to/test_config.json"'
python run_test.py A-T3
Remove-Item Env:ONDOS_BRIDGE_CMD
```

The comparison test (`cpp/tests/comparison/`) replays recorded scenarios; what they hold is in [cpp/tests/golden/bridge/README.md](cpp/tests/golden/bridge/README.md).

## Tests and Dec 4 demo

Every test has its inputs in `fixtures/<TEST-ID>/` (input files + a README saying what can be edited) and runs with

```
python run_test.py <TEST-ID>
```

which prints PASS or FAIL for every check. Set up Python once, from the repository root: `pip install -e ".[serial]"`. The test computes the expected result itself and never needs another module.

A-T2, A-T3 and A-T4 are already ported to C++ (#293) and run with `run_test A-T2`, `run_test A-T3` and `run_test A-T4`, see [fixtures/A-T2](fixtures/A-T2/README.md), [fixtures/A-T3](fixtures/A-T3/README.md) and [fixtures/A-T4](fixtures/A-T4/README.md). `run_test.py` stays until all five tests are ported.

| Test | Requirement | Fixtures |
| --- | --- | --- |
| A-T1 Two-axis tilt | A-R1 | [fixtures/A-T1](fixtures/A-T1/) |
| A-T2 Glove control | A-R2 | [fixtures/A-T2](fixtures/A-T2/) |
| A-T3 Laptop commands | A-R3 | [fixtures/A-T3](fixtures/A-T3/) |
| A-T4 State publishing | A-R4 | [fixtures/A-T4](fixtures/A-T4/) |
| A-T5 Safe state | A-R5 | [fixtures/A-T5](fixtures/A-T5/) |

### Demo scripts (not A-T tests)

These need the board on USB and the broker running. Start them from this folder; each starts the bridge itself, so do not run another bridge.

| Script | What it does |
| --- | --- |
| `demo_live.py` | A live session through the bridge: simple mode with the arrow keys, ai mode (the A-T3 cases), glove mode (the fake hand of A-T2), the mode button, the software E-stop (`e`, `c`) and the physical E-stop button |
| `demo_all.py` | The five A tests one after the other, without judging the IMU |
| `demo_led.py` | The five-LED front panel |
| `demo_glove.py`, `demo_maze.py` | The glove and the maze demos that the others reuse |

```
python demo_live.py --bridge-port COM4 --led
```

`--led` and the fake glove need the LED firmware (`pio run -e esp32-s3-n16r8-led -t upload`, from `firmware/`). It is the test build plus the front panel LEDs: white = simple, blue = ai, yellow = glove, red = E-stop (GPIO 38 to 42, see `firmware/src/LedPanel.h`).
