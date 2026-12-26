# Tools of A · Tilting Platform

## pretend_esp32.py: work on the bridge and the A tests without the board

A small Python program that plays the platform ESP32 over TCP instead of USB. The real bridge connects to it with a `socket://` URL and cannot tell the difference: the same IF-02 frames (COBS + CRC-16) and packets as the firmware.

**It is a dev tool, not a fixture.** A test that passes against it shows that the test script works. A-T3 and A-T4 results for the demo must come from a run on the real board: change `--port` and run the same test.

### Run

The broker must be running (`mosquitto -c shared/bus/mosquitto.conf` from the repository root, or the Mosquitto Windows service). From `tilting-platform/`:

```
python tools/pretend_esp32.py                      # terminal 1: the pretend board on port 7000
python run_test.py A-T3                            # terminal 2: the test starts the bridge itself
```

For A-T4, start the pretend board with `--glove`, so glove/state has something to measure:

```
python tools/pretend_esp32.py --glove              # terminal 1
python run_test.py A-T4                            # terminal 2
```

To work with the bridge by hand instead, start it yourself in terminal 2, from the repository root:
`build/windows-msvc/bin/Release/platform_bridge.exe --port socket://127.0.0.1:7000`. The pretend board prints `bridge connected` when it is ready. Watch the bus with
`mosquitto_sub -t "platform/state" -t "glove/state" -v`.

On the board, the port changes and nothing else: `serial_port` in `fixtures/A-T3/params.json`, or `--port COM5`.

### What it does

Simplified from `firmware/src/SafetyManager.cpp` and `PlatformController.cpp`:

- Sends PlatformState at 50 Hz. No glove packets, like the firmware today (GloveHandler is not wired yet, so glove/state never comes from the board). With `--glove` it also sends GloveDataFwd at 50 Hz + GloveStatusFwd at 1 Hz (a made-up hand moving in a slow circle).
- Follows TargetTilt only in ai / simple mode, while `playing`, with HostState younger than 300 ms and a finite target younger than 200 ms (command timeout). Otherwise `source = none` and the plate goes back to level.
- Clamps to `max_tilt_deg` and moves at most `max_tilt_speed_deg_s`, both from Settings (defaults 12° and 60°/s), so it takes 0.2 s to reach 12°.
- `e_stop` levels at once and holds until `clear_e_stop`.
- With `--glove`, in glove mode it follows the made-up hand after `glove_deadzone_deg` and `glove_gain`.

Not modelled: the IMU (measured tilt = applied tilt), IMU calibration (the board reports `fault = calibration` until the plate is level once), faults, the mode button, the E-stop button, Warning patterns, the glove without the laptop.

### Options

| Option | Use |
| --- | --- |
| `--port 7000` | TCP port to listen on |
| `--rate-hz 50` | PlatformState / GloveDataFwd rate; e.g. `40` to see A-T4 FAIL on the rate |
| `--gap-every-s 5 --gap-ms 80` | Go quiet for 80 ms every 5 s, to see A-T4 FAIL on the gap only (100 ms every 2 s fails the rate too) |
| `--glove` | Also send glove packets (GloveDataFwd, GloveStatusFwd), e.g. to work on the glove/state half of A-T4 before the firmware sends them |
| `-v` | Log every packet the bridge sends |

### Good to know when writing the tests

- **Writer names:** `Bus(...)` accepts only the writers in `shared/topics.py` (`WRITER_VALUES`). A test that plays GameManager publishes `game/state` as `game_manager`, and target tilts as `auto_controller`. Use `replay` for the replay case.
- **NaN cannot travel over MQTT:** the bus helper writes JSON with `allow_nan=False` and checks the schema, so a NaN target never reaches the bridge from the bus. That case belongs in the bridge unit tests (call `GameStateGate::allows_target` directly) and the firmware host tests.
- **Broken frames:** the bridge writes only good frames. To send a broken one, the test has to talk to the port itself.
