# E-T1 Plot rate

Requirement: E-R1

**Method:** Replay a sample game and log draw times.

**Pass if:** Plots update at 20 Hz, with the last 30 s visible.

## Inputs

`params.json` is the only input file. The test builds the sample game from it (35 s of `vision/ball`, `platform/state`,
`glove/state`, `control/target_tilt` and `vision/status`, every plotted field moving on a slow wave around its example
value) and plays it with the playback tool in fixture mode.

| Key | Meaning |
| --- | --- |
| `play_duration_s`, `publish_rates_hz` | Length of the sample game and the publish rate of each plotted topic. |
| `plots` | The charts checked: `name` as in the draw log (topic and unit, as the chart heading), `topic`, and the `fields` the fixture moves. |
| `plots[].draw_rate_hz`, `plots[].rate_tolerance_hz` | Wanted draw rate and how far the mean may be from it. The app's own rate is `plot_rate_hz` in `shared/interfaces/variables.json` (20 Hz). A plot is only redrawn when new data arrived, so `vision/status` (1 Hz) is drawn once per message. |
| `plots[].max_draw_gap_ms` | Longest allowed pause between two draws of one plot. One draw every 50 ms is normal; 120 ms lets one tick come a little late (timer jitter) but not two missed ticks. For `vision/status`: one message every 1000 ms plus the same 120 ms. |
| `plot_window_s`, `plot_window_tolerance_s` | Wanted width of the time axis, after the first `plot_window_s` of the game. |
| `plots[].min_data_span_s` | The stored data must cover at least this much of the window. One sample per second can leave up to 1 s uncovered, so `vision/status` needs 28 s. |

The design document gives no tolerances; the values above are our choice.

## How to run

### Before the first run (once)

Install Python 3.11 or newer and Mosquitto (Windows: the installer's default folder `C:\Program Files\mosquitto`;
Linux: `sudo apt install mosquitto`). Build the app: [Build the C++ part](../../README.md#build-and-test-the-c-part). Then, from the repository root:

```
python -m venv .venv
.\.venv\Scripts\Activate.ps1      # Linux: source .venv/bin/activate
pip install -e .                  # shared Python library: paho-mqtt, jsonschema
```

### Every run (three terminals)

1. **Broker**, from the repository root. Skip this if a broker is already running.
   ```
   mosquitto -c shared/bus/mosquitto.conf
   ```
   On Windows, if `mosquitto` is not on the PATH:
   ```
   & "C:\Program Files\mosquitto\mosquitto.exe" -c shared/bus/mosquitto.conf -v
   ```
2. **App with the draw log on**, in `control-station/`. Close any app that is already open first: it writes no draw
   log.
   ```
   $env:ONDOS_DRAW_LOG = "out/e-t1-draw-log.jsonl"; ../build/windows-msvc/bin/Release/cs_app.exe
   ```
   On Linux: `ONDOS_DRAW_LOG=out/e-t1-draw-log.jsonl ../build/linux-gcc-release/bin/Release/cs_app`. The variable stays set in that PowerShell
   window; open a new one for normal use of the app.

   Without the variable the app writes no log. Keep the **Plots** panel in front of its tabs (it is
   at the start) and the window visible. Do not open another tab over it while the test runs: the plots are not drawn
   then, so the test shows a long gap and a lower draw rate.
3. **Test**, from the repository root, and answer `y` to the one manual check:
   ```
   .\.venv\Scripts\Activate.ps1
   cd control-station
   python run_test.py E-T1
   ```
   The test plays the game for about 35 s, reads the draw log and prints PASS or FAIL for each plot.

If the test stops with `No module named 'paho'`, the venv is not active in that terminal. If it says
`log ... not found: was the app started with ONDOS_DRAW_LOG?`, the app was started without the variable.

Each line of the draw log is one redraw of a plot: `t_s` (wall clock), `plot` (the chart heading, topic and unit,
e.g. `vision/ball (mm/s)`), `x_min_s`, `x_max_s`, `oldest_s` and `points`.

## Broken version (end of the demo)

In the constructor of `PlotsPanel` (`cpp/app/plots_panel.cpp`), write `redraw_timer_(5)`, build again, restart the app as
in step 2 and run the test again.
The mean draw rate and the longest gap of the 20 Hz plots fail, so the test prints FAIL (the 1 Hz `vision/status` plot
still passes). Remove the change afterwards.
