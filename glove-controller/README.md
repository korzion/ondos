# B · Glove Controller

Team: `@korzion/glove-controller` · Design: *Ondos Module Design*, Part II-B

| | |
| --- | --- |
| Members | Aayan, Arif, Mert |
| Runs on | Glove ESP32 (ESP32-C3) |
| Languages | C++ (PlatformIO firmware); C++17 (`cpp/` for the test runner, analyses and bench tools) |
| Interfaces | Owns IF-01. B never talks to the laptop. |

## Parts (from the design document)

- Glove firmware (`firmware/`): `ImuFilter`, `HapticController`, `EspNowLink`
- Receiver ESP32 test firmware (`receiver/`): stand-in for the platform on the bench; sends `GameInfo` at 5 Hz, prints packets, sends `Haptic` commands
- C++ test runner, offline analyses and bench tools (`cpp/`): `run_test`, `bench_session`, `capture_serial`

ESP-NOW packet headers (IF-01) and the pairing MAC config header in `shared/` are owned by B. Firmware and bridge use the generated packet definitions in `shared/firmware/include/`.

## Build, run and test

### Firmware (ESP32-C3, PlatformIO)

From `glove-controller/firmware/`:

```bash
pio run -e esp32-c3                 # normal glove firmware
pio run -e esp32-c3 -t upload       # flash the glove
pio run -e esp32-c3-bt1 -t upload   # B-T1 serial-logging test build
```

Host unit tests for the B-T1 log lines and `EchoQueue` (run from the repository root, as in `firmware/test/test_bt1_log.cpp`):

```bash
g++ -std=gnu++17 -Wall -Wextra -Werror glove-controller/firmware/test/test_bt1_log.cpp -o /tmp/test_bt1_log && /tmp/test_bt1_log
```

### C++ test runner and bench tools

From the repository root (Windows MSVC 2022 + `VCPKG_ROOT`; on Linux use `linux-gcc-release` to run and `linux-gcc-debug` for tests with sanitizers):

```bash
cmake --preset windows-msvc
cmake --build --preset windows-release
# Four B-T1..B-T4 requirement tests:
ctest --preset windows-release -R glove_controller
# All Module B requirement, unit and comparison tests:
ctest --preset windows-release -R "glove_controller|BenchSession|BenchTools|Bt[1-4]Analysis|BtAnalyses|CaptureSerial|LineJoiner|SessionLog|FixedText"
```

### Requirement tests (`run_test`)

Every test has its inputs in `fixtures/<TEST-ID>/` (input files + a README saying what can be edited) and prints `PASS` or `FAIL` for every check. The test computes the expected result itself and never needs another module.

```bash
# Windows (from the repository root)
build/windows-msvc/glove-controller/cpp/Release/run_test.exe <TEST-ID>
build/windows-msvc/glove-controller/cpp/Release/run_test.exe <TEST-ID> --input <DIR>

# Linux
build/linux-gcc-release/glove-controller/cpp/run_test <TEST-ID>
```

| Test | Requirement | Fixtures |
| --- | --- | --- |
| B-T1 Rate and delay | B-R1 | [fixtures/B-T1](fixtures/B-T1/) |
| B-T2 Vibration patterns | B-R2 | [fixtures/B-T2](fixtures/B-T2/) |
| B-T3 Disconnect | B-R4 | [fixtures/B-T3](fixtures/B-T3/) |
| B-T4 Calibration and signs | B-R3 | [fixtures/B-T4](fixtures/B-T4/) |

### Bench capture tools (`bench_session`, `capture_serial`)

To re-record fixture captures with the glove and receiver boards on USB (both ports are opened with DTR and RTS off via `ondos::SerialPort`, so the ESP32-C3 is not reset):

```bash
# Windows (from the repository root)
build/windows-msvc/glove-controller/cpp/Release/bench_session.exe B-T1 --glove COM4 --receiver COM5
build/windows-msvc/glove-controller/cpp/Release/capture_serial.exe COM5 out.log --seconds 70

# Linux
build/linux-gcc-release/glove-controller/cpp/bench_session B-T1 --glove /dev/ttyACM0 --receiver /dev/ttyUSB0
```

## Serial Log Lines (B-T2)

- `haptic_rx,<pattern_id>,<rx_us>`: printed when a `Haptic` ESP-NOW packet is received (microseconds since boot), paired with `motor_on,<pattern_id>,<on_us>` to measure haptic latency.
