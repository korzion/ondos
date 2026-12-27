# A-T3 Laptop commands

Requirement: A-R3

**Method:** Send valid, invalid and outdated TargetTilt commands through the Bridge.

**Pass if:** Valid commands are applied; invalid and outdated commands are rejected.

## Inputs

`cases.json`: `defaults` holds the values every case starts from, and each case in `cases` changes only what is different.

| Key | Meaning |
| --- | --- |
| `name` | Shown in the PASS / FAIL line. |
| `target` | `[x, y]` in degrees, sent as `target_tilt_x_deg`, `target_tilt_y_deg`. |
| `expect` | `applied` or `rejected`. |
| `state`, `mode`, `maze_id` | The game/state the test sends during the case (as GameManager). |
| `game_state_age_ms` | How old game/state is: sent at the normal rate, but with `timestamp_s` this far in the past. |
| `topic` | `ai/target_tilt` or `control/target_tilt`. |
| `writer` | `auto_controller` (live) or `replay`. |
| `target_maze_id` | The `maze_id` in the target message. |

`params.json`:

| Key | Meaning |
| --- | --- |
| `serial_port` | Where the test starts the bridge: the board's port (`COM5`, `/dev/ttyUSB0`) or `socket://127.0.0.1:7000` for `tools/pretend_esp32.py`. |
| `bridge_start_timeout_s` | How long the test waits for the first platform/state. |
| `game_state_rate_hz` | Rate of game/state (GameManager's heartbeat is 10 Hz). |
| `target_rate_hz` | Rate of the target stream in each case. |
| `settle_s` | Wait after changing game/state, before the targets, so the board has the new HostState. |
| `stream_s` | How long each case streams its target. |
| `after_stream_s` | How long a rejected case keeps watching after the stream (a late move is a FAIL too). |
| `level_timeout_s` | How long the test waits for the plate to be level before it starts, and between cases. |
| `tolerance_deg` | Allowed difference between the expected and the reported applied tilt. |

### What can be edited

The cases (add, remove or change targets and game/states) and the values in `params.json`, for example
`serial_port` for the board. Another folder can be given with `--input DIR`.

The expected result is computed by the test from the case: an `applied` case must reach the target clamped to
`max_tilt_deg` from the source of its topic (`ai` or `simple`); a `rejected` case must not move the plate.

## How the test runs

The test starts the real bridge itself on `serial_port` and stands in for GameManager and the controllers with
`LaptopStandIn` (`fixtures/laptop_stand_in.py`):

1. Checks that no other bridge is running (no platform/state on the bus), then starts the bridge. Its log goes to
   the temp folder (`ondos-A-T3-bridge.log`) and its path is printed.
2. Waits for platform/state and platform/variables_spec, reads `max_tilt_deg` from the spec, and waits until the
   board takes commands: `is_e_stop = false` and `fault = none`.
3. For every case:
   1. Sends game/state with the case's state, mode, maze_id and age at `game_state_rate_hz` and waits `settle_s`.
   2. Streams the target at `target_rate_hz` for `stream_s` on the case's topic, as the case's writer.
   3. `applied`: the last platform/state of the stream has the expected `source` and `applied_tilt_x_deg`,
      `applied_tilt_y_deg` within `tolerance_deg` of the clamped target, and no platform/state goes beyond
      `max_tilt_deg`. `rejected`: every platform/state from the start of the stream until `after_stream_s` after
      it has `source = none` and a level applied tilt.
   4. Stops the stream and waits until the command timeout has levelled the plate.
4. Stops the bridge and clears the retained game/state it sent.

Applied tilt is the target the board is applying after its limits (IF-02), so the test checks the commands, not
how well the servos follow them (that is A-T1). The whole run takes about 25 s.

```
python run_test.py A-T3
```

The test is also there in C++ (`cpp/run_test/a_t3.cpp`, #293), with the same checks and output. From the repository
root, after the build:

```
build/windows-msvc/tilting-platform/cpp/Release/run_test.exe A-T3
```

On Linux: `build/linux-gcc-release/tilting-platform/cpp/run_test A-T3`. It always starts the `platform_bridge` of its
own build, so `ONDOS_BRIDGE_CMD` and `ONDOS_CPP_FOLDER` do not change it. A value in `cases.json` that the C++ test does
not know (for example a typing mistake in `expect`) stops it with a FAIL.

A broker must run on 127.0.0.1:1883, and GameManager, the controllers and any other bridge must not run: the test
is their only stand-in. On the board, the plate must be free to move, the E-stop released, and the plate level for
a moment after power-on so the IMU is calibrated.

### Without the board

```
python tools/pretend_esp32.py      # one terminal: the pretend board on port 7000
python run_test.py A-T3            # another terminal
```

This shows that the test works; it does not test the firmware (see `tools/README.md`). For the result on the board,
set `serial_port` to the board's port.

### What is not in this test

- **NaN targets:** JSON has no NaN, and the bus helper refuses to send one, so a NaN target cannot reach the bridge
  over MQTT. The bridge's NaN check (`GameStateGate::allows_target`) and the firmware's
  (`SafetyManager::onTargetTilt`) are left to unit tests.
- **Broken frames:** the bridge only writes good frames. The board's CRC check is left to the firmware tests.

## Showing a FAIL

In `cpp/bridge/game_state_gate.cpp`, `allows_target`, change

```cpp
  if (!state_->maze_id || *state_->maze_id != target_maze_id) {
```

to `if (!state_->maze_id) {` and build again. The bridge then forwards targets for another maze, and
`target for another maze: rejected` shows FAIL (the plate follows the target to 5°). Change it back and build again
afterwards.
