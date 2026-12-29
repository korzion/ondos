# E-T9 Camera and 3D

Requirement: E-R6

**Method:** Publish test JPEGs at 10 Hz, then open the 3D tab during a replay.

**Pass if:** Camera keeps up; the twin shows the replayed game.

## Inputs

| File / key | Meaning |
| --- | --- |
| `test_image_a.jpg`, `test_image_b.jpg` | The test JPEGs (640 px wide, as `vision/image` in IF-04). They are published in turn, so each new image is visible on the screen. |
| `image_files`, `image_rate_hz`, `image_duration_s` | Which JPEGs are published on `vision/image`, how often and for how long. |
| `camera_log_path` | Camera image log file, relative to `control-station/`. |
| `min_shown_fraction`, `min_image_rate_hz`, `max_image_gap_ms` | "Camera keeps up": the share of published images the Camera panel shows, its mean image rate and the longest gap between two images. |
| `replay_duration_s`, `replay_rates_hz`, `circle_radius` | The recorded game the test replays: the example maze, then `vision/ball` and `platform/state` at these rates, the ball circling in its start cell and the plate tilting (as in E-T14). |
| `twin_log_path` | Twin frame log file (the E-T14 log), relative to `control-station/`. |
| `min_drawn_fraction` | "The twin shows the replayed game": the share of replayed `vision/ball` and `platform/state` messages the Twin draws. |
| `tail_s` | Images and messages sent just before the end are shown a moment later, so the count takes this much more. |

ASSUMPTIONs: the design document gives no numbers for "keeps up" and "shows the replayed game"; the values above are
our choice. `vision/image` has no envelope and no `timestamp_s` (IF-04), so the camera part measures how many images
are shown and how evenly, not a delay. The test starts the replay itself with the C++ replay tool, as E-T8 does
(the messages get `writer = replay`), so it needs no other program and no recording file in `recordings/`. A line
of the camera log is written when the Camera panel takes the new image, not when the screen has painted it:
the camera part checks that the panel keeps up with the images, not how long they take to appear.

## How to run

1. Start a local broker: `mosquitto -c shared/bus/mosquitto.conf`.
   On Windows, if `mosquitto` is not on the PATH:
   `& "C:\Program Files\mosquitto\mosquitto.exe" -c shared/bus/mosquitto.conf -v`
2. Start the app ([Build the C++ part](../../README.md#build-and-test-the-c-part)) with both logs on, in `control-station/`:
   - PowerShell: `$env:ONDOS_CAMERA_LOG = "out/e-t9-camera-log.jsonl"; $env:ONDOS_TWIN_LOG = "out/e-t9-twin-log.jsonl"; ../build/windows-msvc/bin/Release/cs_app.exe`
   - bash: `ONDOS_CAMERA_LOG=out/e-t9-camera-log.jsonl ONDOS_TWIN_LOG=out/e-t9-twin-log.jsonl ../build/linux-gcc-release/bin/Release/cs_app`

   Open the **Camera** panel (View > Camera) and keep the window visible. No Vision, fixture publisher or replay tool may run: the
   replay tool skips topics whose real writer is online.
   Only this test may use the broker while it runs. A second publisher on `vision/ball` or `platform/state` changes
   the Twin's count, and a `sys/online/vision` or `sys/online/platform` still `true` from an earlier program makes
   the replay tool skip that topic: then stop that program, or restart the broker.
3. In another terminal (venv active, in `control-station/`): `python run_test.py E-T9`.
   - Answer `y` to the first manual check. The test publishes the JPEGs for about 20 s: the Camera panel switches
     between image A and image B.
   - When asked, bring the **Twin** panel to the front and answer `y`. The test replays the game for about 15 s.
   - Answer the last manual check: did the Twin show the maze, the ball circling and the plate tilting?

   The test prints PASS or FAIL for each check.

Each line of the camera log is one image the Camera panel showed: `t_s` (wall clock) and `bytes` (size of the JPEG).
The twin log is described in `fixtures/E-T14/README.md`.

## Broken version (end of the demo)

Run the test again and, while the JPEGs are published, close the Camera panel for 3 s (View > Camera). It receives no
images while it is closed (E.5), so the shown share, the mean rate and the longest gap fail.
