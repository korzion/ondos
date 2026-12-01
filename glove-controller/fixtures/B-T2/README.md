# B-T2 Vibration patterns

Requirement: B-R2

**Method:** The receiver sends the Haptic patterns from haptic_cases.csv; the glove logs arrival and motor-on times.

**Pass if:** ≤ 100 ms from arrival to motor on; with is_vibration_enabled = false the motor stays off.

Run: `python run_test.py B-T2` (from `glove-controller/`), or with a new capture: `python run_test.py B-T2 --input DIR`.

## Inputs

| File | What it is |
| --- | --- |
| `haptic_cases.csv` | One Haptic per row: `pattern_id,intensity_pct,duration_ms,vibration_enabled` (0/1). |
| `capture.log` | What `tools/bench_session.py B-T2` wrote: the lines of the glove and of the receiver with the time of the PC (`<t_s>`, TAB, `glove`/`receiver`/`pc`, TAB, text). |

The glove (firmware env of the #198 main loop) prints `haptic_rx,<pattern_id>,<t_us>` when the packet arrives and
`motor_on,<pattern_id>,<t_us>` when the motor is switched on, both with its own `micros()`.

The files here are a **synthetic example** (10 cases, delays of 0.3–0.8 ms), so the test runs without the boards. Replace
`capture.log` with the real capture before the demo.

## Taking the real capture

1. Connect the glove and the receiver board. `pip install pyserial` once. Keep both ports free (no monitor open).
2. From `glove-controller/`:

```
python tools/bench_session.py B-T2 --glove GLOVE_PORT --receiver RECEIVER_PORT
python run_test.py B-T2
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
