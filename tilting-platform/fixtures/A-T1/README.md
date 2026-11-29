# A-T1 Two-axis tilt

Requirement: A-R1

**Method:** Command different X and Y tilt angles and measure the platform using the IMU.

**Pass if:** The platform reaches the requested angles within the defined limits.

## Inputs

- `targets.json`: Sequence of `(target_tilt_x_deg, target_tilt_y_deg)` targets streamed over MQTT (`game/state` + `control/target_tilt`) at `command_rate_hz` (below the 200 ms `COMMAND_TIMEOUT_MS` threshold) while monitoring `platform/state` and `platform/variables_spec`.
  - Checks that every requested angle is reached by the IMU (`tilt_x_deg`, `tilt_y_deg`) within `±tolerance_deg` (default `±1.0°`) within `settle_timeout_s` (`1.0 s`) and stays settled at the end of `hold_s`.
  - Checks that `applied_tilt_*` and IMU readings never exceed `max_tilt_deg` (from `platform/variables_spec`, falling back to `max_tilt_deg_fallback` if absent), slew rate stays within `max_tilt_speed_deg_s + speed_margin_deg_s`, and `is_e_stop == false` / `fault == "none"`.
  - Includes an over-limit command (`over_limit_clamped`: `(20°, -20°)`) verifying clamping to `±max_tilt_deg`.

### What can be edited

You may edit any target angles (`target_tilt_x_deg`, `target_tilt_y_deg`), `hold_s`, `tolerance_deg`, `settle_timeout_s`, `command_rate_hz`, `max_tilt_deg_fallback`, `max_tilt_speed_deg_s_fallback`, or `speed_margin_deg_s` in `targets.json`, or pass another folder containing `targets.json` with `--input DIR`.

## Running

Start a local MQTT broker and the Platform Bridge (with the ESP32 connected), then run:

```bash
mosquitto -c shared/bus/mosquitto.conf
python tilting-platform/run_test.py A-T1
python tilting-platform/run_test.py A-T1 --input /path/to/custom/dir
```
