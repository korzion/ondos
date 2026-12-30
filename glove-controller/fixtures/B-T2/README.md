# B-T2 Vibration patterns

Requirement: B-R2

**Method:** The receiver sends the Haptic patterns from haptic_cases.csv; the glove logs arrival and motor-on times.

**Pass if:** ≤ 100 ms from arrival to motor on; with is_vibration_enabled = false the motor stays off.

Run from the repository root (after building `glove-controller/cpp/`):
`build/windows-msvc/glove-controller/cpp/Release/run_test.exe B-T2` (Linux: `build/linux-gcc-release/glove-controller/cpp/run_test B-T2`),
or with a new capture: `... B-T2 --input DIR`.

## Inputs

| File | What it is |
| --- | --- |
| `haptic_cases.csv` | One Haptic per row: `pattern_id,intensity_pct,duration_ms,vibration_enabled` (0/1). |
| `capture.log` | What `bench_session B-T2` wrote: the lines of the glove and of the receiver with the time of the PC (`<t_s>`, TAB, `glove`/`receiver`/`pc`, TAB, text). |

The glove (firmware of `main`, #198 or later) prints `haptic_rx,<pattern_id>,<t_us>` when the packet arrives and
`motor_on,<pattern_id>,<t_us>` when the motor is switched on, both with its own `micros()`.

## The real capture (2026-12-01)

Glove: ESP32-C3 with the firmware of `main` after #198; receiver: the demo board (classic ESP32). Taken by Arif with
`tools/bench_session.py B-T2`.

| File | Run | `run_test.py B-T2` |
| --- | --- | --- |
| `capture.log` | run 2 | PASS 21/21, motor-on delays 0.3–1.0 ms |
| `other-runs/run1-capture.log` | run 1 | FAIL 19/21: case 3 (pattern 4) has no `haptic_rx`, the Haptic did not reach the glove |
| `other-runs/run3-capture.log` | run 3 | FAIL 19/21: the same case 3 |

So 2 of the 30 Haptics of the three runs were lost. GloveData had no loss at those times, and 60 more Haptics sent on
purpose afterwards (pattern 4 and 1 in turn, and 3 then 4 as in B-T2) all arrived. The receiver prints `ok,haptic` when
`esp_now_send` takes the packet, not when it is delivered, and the Haptic is sent only once: when it is lost, the warning
is not felt. Follow-up (after the demo): check the send status and send the Haptic once more when it failed, on the
receiver and on the platform. The test limits are not changed for this.

Run `run_test B-T2 --input DIR` on a folder with one of the other runs (renamed to `capture.log`, with
`haptic_cases.csv`) to see the FAIL.

## Taking the real capture

1. Connect the glove and the receiver board. Keep both ports free (no monitor open).
2. From the repository root (Windows Release build; on Linux use `build/linux-gcc-release/glove-controller/cpp/`):

```
build/windows-msvc/glove-controller/cpp/Release/bench_session.exe B-T2 --glove GLOVE_PORT --receiver RECEIVER_PORT
build/windows-msvc/glove-controller/cpp/Release/run_test.exe B-T2
```

For every row the script sends `vibration on|off` to the receiver, waits 0.6 s (three GameInfo, so the glove has the
setting), sends `haptic,<id>,<pct>,<ms>` and waits for the pattern to end. Both ports are opened with DTR and RTS off
(otherwise the glove resets). Keep the script running to the end; a native-USB receiver (ESP32-S3) stops when nobody
reads its port.

## What the test checks, for every case

- the glove printed exactly one `haptic_rx` of the pattern (the packet arrived);
- the motor starts only when `vibration_enabled` is 1, `intensity_pct` is above 0 and `pattern_id` is 1–4 (IF-01); then
  the time from `haptic_rx` to `motor_on` (glove clock, modulo 2^32) is at most 100 ms; otherwise there is no `motor_on`;
- there are no `err,...` lines.

The expected result is computed by the test, not read from the file. `pattern_id` 0 is the glove's own "disconnected"
pattern (the platform never sends it), so the file may not use it; a pattern that does not exist (for example 9) must
give no motor.

## What the instructor can edit

- Add, remove or change rows of `haptic_cases.csv` (a wrong value is reported with its line number).
- In `capture.log` raise a `motor_on` time by 100 000 µs: FAIL (too slow). Delete a `haptic_rx` line: FAIL (packet lost).
  Add a `motor_on` line to a case with `vibration_enabled` 0: FAIL.

## ASSUMPTIONS (#42)

- The glove gets a changed `vibration` setting with the next GameInfo (5 Hz): the script waits 0.6 s before the Haptic.
  Starting value (`VIBRATION_SETTLE_S`).
- The time between the `haptic_rx` and the `motor_on` of the same pattern in one case is the delay (the first
  `motor_on` after it).
