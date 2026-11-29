# A-T2 Glove control

Requirement: A-R2

**Method:** Recorded GloveData for both axes injected over the serial port (test build, `MSG_INJECT_GLOVE_DATA = 40`); compare `glove/state` with `platform/state`.

**Pass if:** The plate follows the hand tilt within ±3° and never exceeds `max_tilt_deg`.

## Inputs

- `glove_data.json`: Sequence of recorded `GloveData` poses (`hand_tilt_x_deg`, `hand_tilt_y_deg`, `hold_s`) streamed at `sample_rate_hz` (50 Hz) while `game/state` is published in `mode="glove"`, `state="playing"`.
  - Computes the expected plate tilt from each `glove/state` sample using `glove_gain`, `glove_deadzone_deg`, and `max_tilt_deg` from `platform/variables_spec` (falling back to the `*_fallback` values in `glove_data.json` if absent).
  - Checks that `platform/state` follows the expected hand tilt within `±tolerance_deg` (default `±3.0°`) within `settle_timeout_s` (`1.0 s`) and at the end of each step.
  - Checks that `applied_tilt_*` and IMU readings (`tilt_*`) never exceed `±max_tilt_deg`, and that `is_e_stop == false` and `fault == "none"`.
  - Includes an inside-deadzone pose (`(1.2°, -1.2°)`) and an over-limit pose (`(25°, -25°)`) verifying clamping to `±max_tilt_deg`.

### What can be edited

You may edit any pose (`hand_tilt_x_deg`, `hand_tilt_y_deg`, `hold_s`), `tolerance_deg`, `settle_timeout_s`, `sample_rate_hz`, `max_tilt_deg_fallback`, `glove_gain_fallback`, or `glove_deadzone_deg_fallback` in `glove_data.json`, or pass another folder containing `glove_data.json` with `--input DIR`.

## Running

Start a local MQTT broker and the Platform Bridge (with the ESP32 test build connected and injecting `glove_data.json`), then run:

~~~bash
mosquitto -c shared/bus/mosquitto.conf
python tilting-platform/run_test.py A-T2
python tilting-platform/run_test.py A-T2 --input /path/to/custom/dir
~~~
