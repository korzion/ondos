# Golden data of the `pretend_esp32` comparison test

Used by `pretend_esp32_comparison_test.cpp` (issue #291). Generated once from `tilting-platform/tools/pretend_esp32.py` (`PretendPlatform`) on the commit this file was added in; the one-off generator script is not committed (PORTING.md, section 17, Cut list, item 2).

## `python_pretend_esp32_golden.json`

Six scenarios feeding packed IF-02 serial payloads (`HostState`, `TargetTilt`, `Settings`, `Command`, `Warning`, plus malformed payloads) and timestamps into `PretendPlatform`:

| Scenario | What it covers |
| --- | --- |
| `ai_mode_follow_slew_and_timeout` | `ai` mode following a clamped target at `max_tilt_speed_deg_s`, then dropping to `source = none` after the 200 ms command timeout and leveling back to 0. |
| `simple_mode_and_settings_limits` | `simple` mode, `Settings` hardware limit clamping (`0..15°`, `20..120°/s`), and ignoring negative/zero-speed/NaN/infinite settings. |
| `e_stop_and_safe_state_clears_target` | Immediate leveling on `e_stop`, `clear_e_stop` not resuming the old target, and `paused` clearing the stored target. |
| `host_state_timeout_and_nan_target` | 300 ms `HostState` timeout (`is_laptop_connected = false`, fallback mode `glove`) and NaN/infinite `TargetTilt` rejection without resetting command timeout. |
| `glove_mode_connected` | `--glove` synthetic hand circle, `glove_deadzone_deg` and `glove_gain`, `GloveDataFwd` and `GloveStatusFwd`. |
| `large_dt_and_misc_payloads` | `dt > 200 ms` clamped to `DEFAULT_DT_S (20 ms)`, disconnected glove in `glove` mode, `Warning` and `calibrate_glove` handling, and dropping malformed payloads. |

The C++ `PretendPlatform` must match every state field, counter, and float32 wire value (`EXPECT_FLOAT_EQ`).
