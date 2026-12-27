# A-T1 Two-axis tilt

Requirement: A-R1

**Method:** Command different X and Y tilt angles and measure the platform using the IMU.

**Pass if:** The platform reaches the requested angles within the defined limits.

## Inputs

- `targets.json`: Sequence of `(target_tilt_x_deg, target_tilt_y_deg)` targets streamed over MQTT (`game/state` + `control/target_tilt`) at `command_rate_hz` (`>= 10 Hz`, safely under the `200 ms` `COMMAND_TIMEOUT_MS` limit) while monitoring `platform/state` and `platform/variables_spec`.
  - Checks that `sys/online/bridge` is true (and neither `game_manager` nor `auto_controller` is running on the same broker), requires live valid `platform/variables_spec` (`max_tilt_deg`, `max_tilt_speed_deg_s`), and clears retained `game/state` when finished.
  - Requires at least `3.0°` excursion and an `>= 8.0°` transition on both X and Y axes (including after clamping to `max_tilt_deg`), `speed_margin_deg_s <= 5.0°/s`, `tolerance_deg <= 1.0°`, `settle_timeout_s <= 1.0 s`, and `hold_s >= settle_timeout_s + 0.3 s`.
  - Checks that every requested angle is reached by the IMU (`tilt_x_deg`, `tilt_y_deg`) within `±tolerance_deg` within `settle_timeout_s` and stays settled with `applied_tilt_*` within `±0.2°`, `source == mode == "simple"`, and `is_laptop_connected == true` across all post-settle samples without gaps `> 0.15 s`.
  - Checks that `applied_tilt_*` stays within `±max_tilt_deg` (`±0.05°`) and IMU angles stay within `±(max_tilt_deg + 1.0°)` measurement margin, step-to-step jumps and short (`0.06 s`) / `0.10 s` windowed slew rates stay within limits, NaNs are rejected, and `is_e_stop == false` / `fault == "none"`.
  - Includes an over-limit command (`over_limit_clamped`: `(20°, -20°)`) verifying clamping to `±max_tilt_deg`.
  - Prompts separate manual checks for `+X`, `-X`, `+Y`, and `-Y` directions showing the measured IMU angle for physical comparison.

### What can be edited

You may edit any target angles (`target_tilt_x_deg`, `target_tilt_y_deg`) provided both axes reach `>= 3.0°` with a transition `>= 8.0°` (including after clamping), `hold_s >= settle_timeout_s + 0.3 s`, `tolerance_deg <= 1.0`, `settle_timeout_s <= 1.0`, `command_rate_hz >= 10.0`, fallback limits, or `speed_margin_deg_s <= 5.0` in `targets.json`, or pass another folder containing `targets.json` with `--input DIR`.

### Examples that fail (for demo)

- **Moving platform speed failure (repeatable):** run `A-T1` with the default `targets.json` against a simulated (or misconfigured) platform whose `platform/variables_spec` advertises `60°/s` while moving at `80°/s` or skipping `±12°` clamping on `over_limit_clamped` (`20°, -20°`) — `A-T1: FAIL` reports the slew or bound violation even while the platform moves cleanly to every step.
- **Fixture validation failure:** set `plus_x.hold_s` to `0.5` or `speed_margin_deg_s` to `10.0`.

## Running

Start the local MQTT broker in its own terminal, start the Platform Bridge in a second terminal with the ESP32 connected (and `game_manager` / `auto_controller` stopped), then run `A-T1` in a third terminal:

```bash
# Terminal 1: MQTT broker
mosquitto -c shared/bus/mosquitto.conf

# Terminal 2: Platform Bridge with ESP32 connected (build it first, see ../../README.md)
build/windows-msvc/bin/Release/platform_bridge.exe --port <PORT>   # e.g. COM5 on Windows, /dev/ttyUSB0 on Linux

# Or without the board (dev verification only; demo results must come from the real board):
# python tilting-platform/tools/pretend_esp32.py --port 7000
# build/windows-msvc/bin/Release/platform_bridge.exe --port socket://127.0.0.1:7000

# Terminal 3: Run A-T1
python tilting-platform/run_test.py A-T1
python tilting-platform/run_test.py A-T1 --input /path/to/custom/dir
```
