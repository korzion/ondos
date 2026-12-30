# A-T2 Glove control

Requirement: A-R2

**Method:** Recorded `GloveData` for both axes injected as `InjectGloveData` (`MSG_INJECT_GLOVE_DATA = 40`) at `sample_rate_hz` while `game/state` streams `mode="glove"`, `state="playing"`; compare fixture steps, `glove/state`, and `platform/state`.

**Pass if:** The plate follows the hand tilt within ±3° after `settle_timeout_s` and never exceeds `max_tilt_deg`.

> **Hardware note:** The physical glove must be **powered off or unpaired** during A-T2 so its ESP-NOW `GloveData` does not mix with the injected packets.

## Inputs

- `glove_data.json`: Sequence of recorded `GloveData` poses (`hand_tilt_x_deg`, `hand_tilt_y_deg`, `hold_s`) streamed at `sample_rate_hz` (50 Hz).
  - Synthetic `InjectGloveData` fields sent with each pose: `ax_m_s2 = 0.0`, `ay_m_s2 = 0.0`, `az_m_s2 = 9.81`, `gx_deg_s = 0.0`, `gy_deg_s = 0.0`, `gz_deg_s = 0.0`, `is_calibrated = true`.
  - Reads `max_tilt_deg`, `glove_gain` (`>= 0`), and `glove_deadzone_deg` (`>= 0`) from `platform/variables_spec` (fails if missing).
  - Computes expected plate tilt from the **fixture steps** using the firmware formula: `sign(hand) * max(0, |hand| - deadzone) * gain`, clamped to `±max_tilt_deg`.
  - Verifies `glove/state` matches the fixture hand tilts (`±0.5°`), `is_connected == true`, `is_calibrated == true`, and `platform/state` reports `source == "glove"`, `mode == "glove"`, `is_laptop_connected == true`, `is_glove_connected == true` after a `0.5 s` startup grace period.
  - Verifies every `platform/state` sample after `settle_timeout_s` (within a `50 ms` step-boundary margin) stays within `±tolerance_deg` (`±3.0°`).
  - Verifies `applied_tilt_*` stays within `±(max_tilt_deg + 0.05°)` and IMU `tilt_*` stays within `±(max_tilt_deg + 0.5°)` (`0.5°` measurement noise margin, separate from tracking tolerance), with `is_e_stop == false` and `fault == "none"`.
  - On exit (`finally`), publishes `game/state` with `state="setup"` so the ESP32 stops following glove data, waits `0.25 s`, then clears the retained `game/state` message.

### What can be edited

You may edit any pose (`hand_tilt_x_deg`, `hand_tilt_y_deg`, `hold_s`), `tolerance_deg`, `settle_timeout_s`, or `sample_rate_hz` in `glove_data.json`, or pass another folder containing `glove_data.json` with `--input DIR`.

## Running

Flash the ESP32 test build (`pio run -e esp32-s3-n16r8-test -t upload` from `tilting-platform/firmware/`), keep the physical glove off, start a local MQTT broker, and start the Platform Bridge (build it first, see [the module README](../../README.md#platform-bridge)) with `--inject tilting-platform/fixtures/A-T2/glove_data.json` (or `--inject /path/to/custom/dir/glove_data.json` when using `--input`), then run:

~~~bash
# all from the repository root, each program in its own terminal
mosquitto -c shared/bus/mosquitto.conf
build/windows-msvc/bin/Release/platform_bridge.exe --port <PORT> --inject tilting-platform/fixtures/A-T2/glove_data.json
build/windows-msvc/tilting-platform/cpp/Release/run_test.exe A-T2
build/windows-msvc/tilting-platform/cpp/Release/run_test.exe A-T2 --input /path/to/custom/dir
~~~

On Linux: `build/linux-gcc-release/tilting-platform/cpp/run_test A-T2`. The Python runner (`python tilting-platform/run_test.py A-T2`) stays until all five A tests are ported (#293).

> **Restart between runs:** The bridge's `--inject` loop runs once per bridge start and keeps sending even after the game leaves `playing`, so a second A-T2 run needs a bridge restart.

### Offline unit tests

The C++ unit tests and Python golden comparison tests run under `ctest` (`ondos_platform_run_test_tests`). The Python offline unit tests can still be run manually with:

~~~bash
python tilting-platform/tests/test_a_t2.py
~~~
