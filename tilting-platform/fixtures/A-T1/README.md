# A-T1 Two-axis tilt

Requirement: A-R1

**Method:** Command different X and Y tilt angles and measure the platform using the IMU.

**Pass if:** The platform reaches the requested angles within the defined limits.

## Inputs

- `targets.json`: Sequence of `(target_tilt_x_deg, target_tilt_y_deg)` targets streamed over MQTT (`game/state` + `control/target_tilt`) at `command_rate_hz` (`>= 10 Hz`, safely under the `200 ms` `COMMAND_TIMEOUT_MS` limit) while monitoring `platform/state` and `platform/variables_spec`.
  - Checks that `sys/online/bridge` is true (and neither `game_manager` nor `auto_controller` is running on the same broker), and clears retained `game/state` when finished.
  - Checks that every requested angle is reached by the IMU (`tilt_x_deg`, `tilt_y_deg`) within `±tolerance_deg` (up to `±1.0°`) within `settle_timeout_s` (`<= 1.0 s`) and stays settled with `applied_tilt_*` within `±0.2°`, `source == mode == "simple"`, and `is_laptop_connected == true` across all post-settle samples without gaps `> 0.15 s`.
  - Checks that `applied_tilt_*` stays within `±max_tilt_deg` (`±0.05°`) and IMU angles stay within `±(max_tilt_deg + 1.0°)` measurement margin, step-to-step jumps are rejected, windowed slew rate (`0.10 s`) stays within `max_tilt_speed_deg_s + speed_margin_deg_s` (and `max_tilt_speed_deg_s + 10.0°/s` on smoothed IMU), and `is_e_stop == false` / `fault == "none"`.
  - Includes an over-limit command (`over_limit_clamped`: `(20°, -20°)`) verifying clamping to `±max_tilt_deg`.
  - Prompts a short manual checklist at the end to verify physical direction (`+X/-X`, `+Y/-Y`) matches the commanded angles.

### What can be edited

You may edit any target angles (`target_tilt_x_deg`, `target_tilt_y_deg`) as long as both axes move (`>= 1°`), `hold_s >= settle_timeout_s + 0.3 s`, `tolerance_deg <= 1.0`, `settle_timeout_s <= 1.0`, `command_rate_hz >= 10.0`, fallback limits, or `speed_margin_deg_s` in `targets.json`, or pass another folder containing `targets.json` with `--input DIR`.

### Example that fails (for demo)

To see `A-T1: FAIL`, try either editing `hold_s` on `plus_x` to `0.5` (rejected by fixture validation because `hold_s < settle_timeout_s + 0.3`), lowering `command_rate_hz` to `2.0`, or running against a simulated platform whose speed exceeds `max_tilt_speed_deg_s + speed_margin_deg_s` (`> 65°/s`) or omits `applied_tilt_*` clamping.

## Running

Start the local MQTT broker in its own terminal, start the Platform Bridge (`#28`) in a second terminal with the ESP32 connected (make sure `game_manager` and `auto_controller` are stopped), then run `A-T1` in a third terminal:

```bash
# Terminal 1: MQTT broker
mosquitto -c shared/bus/mosquitto.conf

# Terminal 2: Platform Bridge (#28) with ESP32 connected

# Terminal 3: Run A-T1
python tilting-platform/run_test.py A-T1
python tilting-platform/run_test.py A-T1 --input /path/to/custom/dir
```
