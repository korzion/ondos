# A · Tilting Platform

Team: `@korzion/tilting-platform` · Design: *Ondos Module Design*, Part II-A

| | |
| --- | --- |
| Members | Beyzanur, Enis Talha, Mohammed, Aayan |
| Runs on | Platform ESP32 (ESP32-S3); platform bridge on the station laptop |
| Languages | C++ (PlatformIO) on the ESP32; Python 3.11 for the bridge |
| Interfaces | Owns IF-02. Uses IF-01, IF-05, IF-06, IF-07. |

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

Connects the ESP32 (USB serial, IF-02) to the MQTT bus. Code in `bridge/`: `platform_bridge.py` (serial side and the target-tilt gate), `mqtt_handler.py` (topics), `variables.py` (platform and glove variables with their defaults and limits).

> **Warning: don't run the bridge with the servos powered yet.** If the ESP32 restarts while USB stays open, it goes back to its defaults (12° / 60°/s) while `platform/variables_spec` still shows the stricter limits set in the Control Station. Until that is fixed and tested on the board (follow-up to #28), test with the servos unpowered.

Setup, once, from the repository root:

```
pip install -e ".[serial]"
```

Run, from this folder, with the broker running (`mosquitto -c shared/bus/mosquitto.conf` from the repository root):

```
python -m bridge --port COM5
```

- `--port` is the ESP32's serial port (`COM5`, `/dev/ttyUSB0`, ...); a wrong name prints the ports found.
- `--port loop://` runs without the board: whatever the bridge writes comes back on the same port.
- `--broker-host` / `--broker-port` point the bridge at another broker (default `127.0.0.1:1883`, from `shared/topics.py`).
- Watch the output with `mosquitto_sub -t "platform/state" -t "glove/state" -v`.
- Tests without the board: unplug it and use a separate test broker (`--broker-port`). A `serial_port` value kept on the usual broker can switch the bridge to the real port, even when it was started with `--port loop://`. Which one wins (`--port`, a config file or the saved value) is still open in #28.

Unit tests of the bridge (fake serial ports and a fake bus, no board or broker), from the repository root:

```
python -m unittest discover tilting-platform/tests -v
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
