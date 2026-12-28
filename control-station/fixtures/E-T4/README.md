# E-T4 E-stop not confirmed

Requirement: E-R2

**Method:** Press E-stop while the fixture publisher does not respond.

**Pass if:** Warning appears after 1 s.

## Inputs

A person presses E-STOP once for every case; the test plays the platform and decides, per case, whether and when
it confirms the E-stop. The app must show "E-stop not confirmed: use the E-stop button" 1 s after the click unless a
live confirmation came first (design document E.8). The files say only how the platform answers. Whether the
warning must appear, and when, is worked out by the test (see "What the test checks").

| File | What it holds |
| --- | --- |
| `cases.json` | `cases`: one per press, in order. `answer_after_ms` is when the platform confirms after the click (`platform/state` with `is_e_stop` = true), or `null` for never. `writer` is optional: `"replay"` sends the confirmation as a replayed message, which must not count. |
| `platform_state.json` | The `platform/state` the test publishes in place of the platform bridge, at `rate_hz`, with `is_e_stop` = false. The test changes only `is_e_stop`. |
| `params.json` | The 1 s rule, tolerances, timings and the UI log path (below). |

`msg` holds only the topic's own fields; the test adds `timestamp_s`, `seq`, `version` and `writer` (`bridge`, or
`replay` for a replayed confirmation).

A real platform keeps `is_e_stop` = true until `clear_e_stop`. Between two cases the test therefore resets: it
sends one live confirmation, so the warning of the last case is cleared, and then `is_e_stop` = false again.

### `params.json`

| Key | Meaning |
| --- | --- |
| `ui_log_path` | UI log file, relative to `control-station/`. |
| `confirm_timeout_ms` | Time without a live confirmation after which the warning must appear (E-R2: 1 s). |
| `early_tolerance_ms`, `late_tolerance_ms` | How much earlier or later than `confirm_timeout_ms` the warning may appear. `early_tolerance_ms` is 0: the click and the warning are both timed by the app's clock and its timer never fires early, so a warning before 1 s is a fault ("after 1 s", E-R2). |
| `watch_s` | How long after each click the test watches the warning. Must be longer than the latest `answer_after_ms` and `confirm_timeout_ms`. |
| `reset_ms` | Time the reset between two cases takes. |
| `press_timeout_s` | How long the test waits for the person to press E-STOP before that case fails. |

The design document gives no tolerances; the values above are our choice.

### What the instructor can edit

- The cases: more of them, other answer times, `null`, or `"writer": "replay"`. A live answer must not be within
  one `platform/state` period (1000 / `rate_hz` ms, 20 ms at 50 Hz) of `confirm_timeout_ms`: the confirmation goes
  out with the next message, so it could come before or after the app's timer, and the test refuses such a case.
- `confirm_timeout_ms`, the tolerances and the timings. `watch_s` must stay longer than every answer time.
- The values in `platform_state.json`, as long as the message stays valid for its topic and `is_e_stop` is false.

## What the test checks

For every case:

- E-STOP was pressed once: a second press starts the app's timer again, so the case cannot be judged and fails
  (run the test again);
- the `e_stop` command reached the bus between the prompt and 1 s after the click, so a missing warning cannot come
  from nothing being sent. The window starts at the prompt, not the click: the click is timed by the app's clock
  and the command by the test's, which can differ by a few ms, so a command sent right after the click can look a
  little earlier. Its delay is shown, and a few ms below 0 is not a fault (the C++ test allows 20 ms,
  `kClockDifferenceMs` in `cpp/run_test/command_timing.h`, also for a warning that looks cleared just before the
  confirmation);
- the warning is expected unless a live confirmation (`writer` not `replay`) comes before `confirm_timeout_ms`;
- if it is expected, it turns on between `confirm_timeout_ms - early_tolerance_ms` and
  `confirm_timeout_ms + late_tolerance_ms` after the click and stays on until a live confirmation (a replayed one
  must not turn it off), or to the end of `watch_s` if none comes; if a live confirmation comes, it turns off within
  `late_tolerance_ms` of it;
- if it is not expected, it does not turn on during `watch_s`.

The cases in the file therefore check: no answer (warning at 1 s), a quick answer (no warning), a late answer
(warning at 1 s, gone at 1.5 s), a replayed answer (warning at 1 s, the replay does not count) and a late replayed
answer (warning at 1 s, still on after the replay at 1.5 s).

The C++ test also checks that the app ran and that its own connection to the broker stayed up until the end.

## How to run (C++)

Build `control_station_run_test` (it builds the app too), then start it from the repository folder:

```
cmake --preset windows-msvc                                                    # Linux: linux-gcc-release
cmake --build --preset windows-release --target control_station_run_test       # Linux: linux-gcc-release
build/windows-msvc/control-station/cpp/Release/run_test.exe E-T4               # Linux: build/linux-gcc-release/control-station/cpp/run_test E-T4
```

The test always starts its own app, and the MQTT broker (`shared/bus/mosquitto.conf`) if none runs. It stops them
again at the end. No other station program may run, also not the Control Station app: the test checks their
`sys/online` flags and names the ones to close. It plays the platform itself, with `PretendPlatform`
(`cpp/fixtures/pretend_platform.h`).

The app opens maximized, in front of the terminal. Make its window smaller first, so that you see both; every press
has `press_timeout_s` (30 s). Then press E-STOP **once** each time the test asks (`>>> 2/5: press E-STOP`). The test
prints `OK, got E-STOP`, watches the warning for `watch_s` and moves on by itself. A press between two prompts is not
counted against the app: the test waits until its warning is due, resets again and then goes on.

These files are written to `control-station/out/`:

| File | What it holds |
| --- | --- |
| `e-t4-ui-log.jsonl` | The app's UI log (`ONDOS_UI_LOG`): every click and every change of a banner. |
| `test-app-output.txt`, `test-broker-output.txt` | What the programs printed. The broker's file (only when the test started it) also has every connect and disconnect. |

**Broken version (end of the demo):** in `TopBar::send_e_stop` (`cpp/app/top_bar.cpp`), write
`loop_.call_after(std::chrono::milliseconds(3000), [this] {`, build again and run the test. The warning then comes 2 s
late without an answer and with the replayed ones, and not at all with the late answer (it cancels the timer first),
so the test prints FAIL. `watch_s` is 4 s so that the warning at 3 s still falls inside the watch and the test prints
its time. Remove the change afterwards.

## How to run (Python, with the TypeScript app)

With the venv active, in `control-station/`:

```
python run_test.py E-T4
```

The test starts what it needs and is not running yet, and stops only what it started:

- the MQTT broker (`mosquitto -c shared/bus/mosquitto.conf`; on Windows also found in `C:\Program Files\mosquitto`);
- the app, with the UI log on (`ONDOS_UI_LOG` = `out/e-t4-ui-log.jsonl`). It takes 5 to 90 s to build and connect; its output goes to
  `out/test-app-output.txt`.

An app that is already running is used as it is, if it writes this test's UI log. Start it, in `control-station/`,
with:

```
$env:ONDOS_UI_LOG = "out/e-t4-ui-log.jsonl"; npm run dev      # PowerShell
ONDOS_UI_LOG=out/e-t4-ui-log.jsonl npm run dev               # Linux / WSL
```

If it does not write this log (started without the variable, or for the other test), the test fails with "the app
writes its UI log": close the app and run the test again.

GameManager, the fixture publisher and the other modules' programs must not run; the test checks their
`sys/online` flags and names any that are running.
The test plays the platform itself, with `PretendPlatform` (`../pretend_platform.py`).

Press E-STOP once each time the test asks (`>>> 2/5: press E-STOP`); keep the terminal next to the app window. The
test prints `OK, got E-STOP` and moves on by itself. A press between two prompts is not counted against the app:
the test waits until its warning is due, resets again and then goes on.

Each change of a banner adds a line to the UI log: `t_s` (wall clock), `kind` (`banner`), `banner` (e.g.
`e_stop_not_confirmed`) and `is_on`.

## Broken version of the TypeScript app (end of the demo)

In `src/renderer/topBar.ts`, set `E_STOP_CONFIRM_TIMEOUT_MS` to `3000`. Restart the app and run the test again: the
warning comes 2 s late without an answer and with the replayed ones, and not at all with the late answer (it
cancels the timer first), so the test prints FAIL. `watch_s` is 4 s so that the warning at 3 s still falls inside
the watch and the test prints its time. Set it back to `1000` afterwards.
