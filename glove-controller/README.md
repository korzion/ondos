# B · Glove Controller

Team: `@korzion/glove-controller` · Design: *Ondos Module Design*, Part II-B

| | |
| --- | --- |
| Members | Aayan, Arif, Mert |
| Runs on | Glove ESP32 (ESP32-C3) |
| Languages | C++ (PlatformIO); Python 3.11 for the test analyses and bench tools (being ported to C++) |
| Interfaces | Owns IF-01. B never talks to the laptop. |

## Port to C++

- The firmware is already C++. The analyses (`bt1`–`bt4`), the test runner and the bench tools go in `glove-controller/cpp/`.
- Plan, owners and status: row B in [PORTING.md, section 13](../docs/porting/PORTING.md#13-modules).
- B-T1 … B-T4 are rewritten in C++ and must give the same results from the same logs.
- What the module keeps, ports or deletes is listed in its first port issue.

## Parts (from the design document)

- Glove firmware: ImuFilter, HapticController, EspNowLink
- Receiver ESP32 test firmware (stand-in for the platform on Dec 4): sends GameInfo at 5 Hz, prints packets, sends Haptic commands

ESP-NOW packet headers (IF-01) and the pairing MAC config header in `shared/` are owned by B. Firmware and bridge use the generated packet definitions in `shared/firmware/include/` (C++) and `shared/protocol/` (Python) instead of writing packet structs by hand; the byte layout is a DRAFT to be confirmed by A and B (`shared/interfaces/README.md`).

The internal folder layout of this module is decided by the module team.

## Tests and Dec 4 demo

Every test has its inputs in `fixtures/<TEST-ID>/` (input files + a README saying what can be edited) and runs with

```
python run_test.py <TEST-ID>
```

which prints PASS or FAIL for every check. The test computes the expected result itself and never needs another module.

| Test | Requirement | Fixtures |
| --- | --- | --- |
| B-T1 Rate and delay | B-R1 | [fixtures/B-T1](fixtures/B-T1/) |
| B-T2 Vibration patterns | B-R2 | [fixtures/B-T2](fixtures/B-T2/) |
| B-T3 Disconnect | B-R4 | [fixtures/B-T3](fixtures/B-T3/) |
| B-T4 Calibration and signs | B-R3 | [fixtures/B-T4](fixtures/B-T4/) |

### Live demo with the receiver board

The glove on its battery, the receiver board on USB. `tools/demo_console.py` gives a numbered menu (the four Haptic patterns, vibration on/off, calibrate, GameInfo off/on) and a log view in a second terminal, because only one program can open the receiver's port. From `glove-controller/`, with `pip install pyserial` once:

```
python tools/demo_console.py menu --receiver COM5     # terminal 1 (/dev/ttyUSB0 on Linux)
python tools/demo_console.py log                      # terminal 2
```

The log view shows every command and answer, and a few of the 50 tilt lines a second with the measured rate (`--tilt-hz`). The log file is in the temp folder of the system, not in the repository.

## Serial Log Lines (B-T2)

- `haptic_rx,<pattern_id>,<rx_us>`: printed when a `Haptic` ESP-NOW packet is received (microseconds since boot), paired with `motor_on,<pattern_id>,<on_us>` to measure haptic latency.
