# A · Tilting Platform

Team: `@korzion/tilting-platform` · Design: *Ondos Module Design*, Part II-A

| | |
| --- | --- |
| Members | Beyzanur, Enis Talha, Mohammed, Aayan |
| Runs on | Platform ESP32 (ESP32-S3); platform bridge on the station laptop |
| Languages | C++ (PlatformIO) on the ESP32; Python 3.11 for the bridge (being ported to C++) |
| Interfaces | Owns IF-02. Uses IF-01, IF-05, IF-06, IF-07. |

## Port to C++

- The C++ bridge and `pretend_esp32` go in `tilting-platform/cpp/`. The firmware stays as it is.
- Plan, owners and status: row A in [PORTING.md, section 13](../docs/porting/PORTING.md#13-modules).
- A-T1 … A-T4 run unchanged against the C++ bridge; set `ONDOS_BRIDGE_CMD` to start the C++ bridge instead of the Python one (see "C++ bridge (not in use yet)"). A-T5 talks to the ESP32 directly and does not change.
- What the module keeps, ports or deletes (bridge unit tests, demo scripts) is listed in its first port issue.

## Parts (from the design document)

- Firmware (ESP32-S3): PlatformController, MotorController, IMUHandler, SafetyManager, GloveHandler, SerialHandler
- Platform bridge (Python): PlatformBridge, MQTTHandler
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

Connects the ESP32 (USB serial, IF-02) to the MQTT bus. Code in `bridge/`: `platform_bridge.py` (serial side and the target-tilt gate), `mqtt_handler.py` (topics), `variables.py` (the platform and glove variables; type, default and range from `shared/rules.py`).

> **Warning: don't run the bridge with the servos powered yet.** The bridge now resends Settings every second (an ESP32 that restarted gets its limits back), and sends a saved `e_stop` before any other packet after it reconnects. Until these are checked on the board, test with the servos unpowered.

Setup, once, from the repository root:

```
pip install -e ".[serial]"
```

Run, from this folder, with the broker running (`mosquitto -c shared/bus/mosquitto.conf` from the repository root):

```
python -m bridge
```

- The ESP32's serial port comes from `bridge/config/bridge_config.json` (`serial_port`: `COM5`, `/dev/ttyUSB0`, ...); set it once for your laptop. `--config` reads another file.
- `--port COM7` overrides the file for one run; a wrong name prints the ports found.
- `--port loop://` runs without the board: whatever the bridge writes comes back on the same port.
- The port is set at start and does not change while the bridge runs. To use another port, change the config file (or give `--port`) and restart the bridge. After a USB unplug the bridge reconnects to the same port. It also opens the port again when the board sent packets before and then none for 3 s: the USB of the ESP32 can stop sending while the port stays open. After updating from a version where the Control Station could change the port, update the bridge and the Control Station together and restart Mosquitto once.
- `--broker-host` / `--broker-port` point the bridge at another broker (default `127.0.0.1:1883`, from `shared/topics.py`).
- Watch the output with `mosquitto_sub -t "platform/state" -t "glove/state" -v`.
- Without the board: `python tools/pretend_esp32.py` plays the ESP32 over TCP, and the bridge runs with `--port socket://127.0.0.1:7000` (see [tools/README.md](tools/README.md)).

Unit tests of the bridge (fake serial ports and a fake bus, no board or broker), from the repository root:

```
python -m unittest discover tilting-platform/tests -v
```

### C++ bridge (not in use yet)

The same bridge in C++ (#290), in `cpp/`: one event loop, no threads of its own and no locks. The Python bridge above stays the one that runs on the station until the switch described in [PORTING.md](../docs/porting/PORTING.md). Only one of the two can have the serial port, so never start both. The warning about powered servos counts for this one too.

Build and test (Windows, from the repository root; needs CMake, Visual Studio 2022 and `VCPKG_ROOT`; on Linux use the preset `linux-gcc-debug` in all three, after installing the system packages listed in [the Control Station README](../control-station/README.md#build-and-test-the-c-part)):

```
cmake --preset windows-msvc
cmake --build --preset windows-release
ctest --preset windows-release
```

Run, from the repository root, with the broker running:

```
build/windows-msvc/bin/Release/platform_bridge.exe --port COM5
```

- `--port` is required, because the serial port is not a variable of the bridge. It is read once at start; after a USB unplug the bridge reconnects to the same port.
- The platform and glove variables are kept in `cpp/config/bridge_config.json` (`--config` for another file). The bridge creates it at the first change; git ignores it. The Python bridge's `bridge/config/bridge_config.json` is neither read nor written.
- `--broker-host`, `--broker-port` and `--inject` are as in the Python bridge; `--help` lists all options.
- Without the board: start `python tools/pretend_esp32.py` and use `--port socket://127.0.0.1:7000`. `loop://` does not exist in C++.
- Without a broker the bridge keeps trying to connect (the Python bridge stops).
- A command or variable change with a `request_id` is answered on `sys/reply/bridge` (IF-07); the Python bridge sends no replies. With `socket://`, a reply can come up to 2 s late while the pretend board is not running, because Windows waits that long for a closed TCP port.

Run A-T3 and A-T4 against the C++ bridge (PowerShell, from `tilting-platform/`, broker running, `python tools/pretend_esp32.py --glove` in another terminal as in the test READMEs): `run_test.py` starts the Python bridge unless `ONDOS_BRIDGE_CMD` holds another command. It is split like a shell would, so put a path with spaces in quotes and write it with `/`, not `\`. The test adds `--port`, `--broker-host` and `--broker-port` itself. Give `--config` with a file of its own, so that the test does not read or write your `cpp/config/bridge_config.json`:

```
$env:ONDOS_BRIDGE_CMD = '"C:/path/to/ondos/build/windows-msvc/bin/Release/platform_bridge.exe" --config "C:/path/to/test_config.json"'
python run_test.py A-T3
python run_test.py A-T4
Remove-Item Env:ONDOS_BRIDGE_CMD
```

`cpp/tests/comparison/` checks that both bridges do the same: `make_golden.py` plays scenarios on the Python bridge and writes `cpp/tests/golden/bridge/python_bridge_golden.json` (see the README there), and the C++ test replays them. After a wanted change of the Python bridge, write the file again from the repository root:

```
python tilting-platform/cpp/tests/comparison/make_golden.py
```

## Tests and Dec 4 demo

Every test has its inputs in `fixtures/<TEST-ID>/` (input files + a README saying what can be edited) and runs with

```
python run_test.py <TEST-ID>
```

which prints PASS or FAIL for every check. The test computes the expected result itself and never needs another module.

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
