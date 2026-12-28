# E-T14 3D Twin

Requirement: E-R6

**Method:** Fixture telemetry at 50 Hz.

**Pass if:** 60 FPS, ≤ 20 ms from message to screen.

## Inputs

`params.json` is the only input file. The test builds the fixture from it (the example maze of
`shared/interfaces/examples/messages.json`, then 30 s of `vision/ball` and `platform/state` at 50 Hz, the ball and
the tilt moving on slow circles; the ball circles around the centre of the maze's start cell, so it does not run
through a wall) and plays it with the playback tool in fixture mode.

| Key | Meaning |
| --- | --- |
| `play_duration_s`, `publish_rates_hz` | Length of the fixture and the publish rate of each topic. |
| `circle_radius` | Size of the circle each topic moves on: mm for `vision/ball` (at most 12 mm, so the ball stays inside the 40 mm start cell), deg for `platform/state`. |
| `twin_log_path` | Twin frame log file, relative to `control-station/`. |
| `settle_s` | Left out at the start of the frame rate and delay checks: the maze is built and the first messages arrive. |
| `tail_s` | Time the test waits after the fixture, so the frames that draw the last messages are in the log. |
| `min_fps` | Lowest allowed mean frame rate over the measured time. |
| `delay_percentile`, `max_delay_ms` | This percentile of all message-to-screen delays must be at most `max_delay_ms`. |

The test also checks that the Twin drew every `vision/ball` and `platform/state` message it played.

Agreed in #101 (marked ASSUMPTION in the code, as the design document does not say it):

- The delay of a message is the time from its envelope `timestamp_s` (as `ageS` does, so the broker hop is included)
  to the end of the frame that first draws it, right after `render()`. Every message counts, not only the latest one
  per frame. The playback tool and the app run on one machine, so they share the wall clock. If the system clock
  is corrected during the run or while the app is open, the delays are off by the correction: restart the app and
  run the test again.
- "≤ 20 ms" is checked on the 99th percentile of all delays (the measure D-T3 uses), not on the worst single value,
  so one hiccup does not fail the test. The worst delay of each second, as the Twin shows it in its corner, is
  printed too.
- "60 FPS" is checked as a mean of at least 58 over the run, leaving out the first `settle_s`: the app draws at a
  fixed 60 Hz (`kFrameRateHz` in `cpp/app/main.cpp`), so it gives just under 60.
- The test also prints the refresh rate of the screen the window is on, as the app reports it ("unknown" when
  it gives 0). The frame rate cannot go above it, so a result on one screen says little about another one.
- The test needs a screen faster than 60 Hz. On a 60 Hz screen the wait for the next frame alone can be 16.7 ms,
  so the 99th percentile sits at the 20 ms limit whatever else runs. E-T14 is shown on the demo laptop, whose
  screen is faster than 60 Hz; on Windows it passed at 240 Hz (p99 about 10 ms).

## How to run

1. Start a local broker: `mosquitto -c shared/bus/mosquitto.conf`.
   On Windows, if `mosquitto` is not on the PATH:
   `& "C:\Program Files\mosquitto\mosquitto.exe" -c shared/bus/mosquitto.conf -v`
2. Start the app ([Build the C++ part](../../README.md#build-and-test-the-c-part)) with the twin log on, in `control-station/`:
   - PowerShell: `$env:ONDOS_TWIN_LOG = "out/e-t14-twin-log.jsonl"; ../build/windows-msvc/bin/Release/cs_app.exe`
   - bash: `ONDOS_TWIN_LOG=out/e-t14-twin-log.jsonl ../build/linux-gcc-release/bin/Release/cs_app`

   Without the variable the app writes no log. Bring the **Twin** panel to the front and keep the window visible: a minimized window,
   or one covered by other windows, draws fewer frames and the test then correctly fails. Do not switch to another
   tab while the test runs: the Twin draws nothing while another tab is open.
3. In another terminal (venv active, in `control-station/`): `python run_test.py E-T14` and answer `y` to the one
   manual check. The test plays the fixture for about 30 s, reads the twin log and prints PASS or FAIL.

Each line of the twin log is either one frame the Twin drew, with: `t_s` (wall clock, end of the
frame), `drawn_s` (the same moment on the bus clock of the envelopes) and `sent_s`, the envelope `timestamp_s` of
each message the frame drew first (empty when no new message came); the test computes each delay as
`drawn_s - sent_s`. Or the screen line, written when the window is shown and when the
refresh rate under it changes: `t_s` and `display_hz`. Keep the window on one screen during the test.

## Broken version (end of the demo)

Run the test again and, about 10 s into it, open the Maze tab for 5 s, then go back to the Twin
tab. The Twin draws nothing while it is not shown (E.10), so the mean frame rate falls below `min_fps` and the test
prints FAIL.
