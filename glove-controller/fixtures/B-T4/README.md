# B-T4 Calibration and signs

Requirement: B-R3

**Method:** calibrate_request raised (long press, calibrate_glove, or the receiver board on Dec 4) with the hand in a position; tilt forward, back, left and right; calibrate again in another position.

**Pass if:** The held position reads 0 ± 1°; each tilt changes the right axis with the right sign; after the second calibration the new position reads 0 ± 1°.

Run from the repository root (after building `glove-controller/cpp/`):
`build/windows-msvc/glove-controller/cpp/Release/run_test.exe B-T4` (Linux: `build/linux-gcc-release/glove-controller/cpp/run_test B-T4`),
or with a new capture: `... B-T4 --input DIR`.

## Inputs

| File | What it is |
| --- | --- |
| `capture.log` | What `bench_session B-T4` wrote: the receiver lines (`rx,<seq>,<t_us>,<tilt_x_deg>,<tilt_y_deg>,<is_calibrated>`, `ok,calibrate,...`) and the glove lines (`motor_on,4,<t_us>`) with the time of the PC (`<t_s>`, TAB, `glove`/`receiver`/`pc`, TAB, text), and the markers of the script (`pc phase,<name>` ... `pc phase_end`). |

## The real capture (2026-12-01)

Glove: ESP32-C3 with the firmware of `main` after #198; receiver: the demo board (classic ESP32). Taken by Arif with
`tools/bench_session.py B-T4`.

| File | Run | `run_test.py B-T4` |
| --- | --- | --- |
| `capture.log` | run 2 | PASS 23/23: `hold_a` (+0.43°, +0.07°), `hold_b` (+0.38°, +0.25°) |
| `other-runs/run1-capture.log` | run 1 | FAIL 22/23: `hold_b` y +1.15°. Position B was very steep (x −23°, y +27°) and the glove most likely moved (USB cable) after the calibration. |

**Needs the firmware of `main` (#198 or later) on the glove:** `motor_on,4` (the Calibrated pattern after a calibration) comes with the main loop of #198.

## Taking the real capture

1. Connect the glove and the receiver board. Keep both ports free (no monitor open).
2. From the repository root (Windows Release build; on Linux use `build/linux-gcc-release/glove-controller/cpp/`):

```
build/windows-msvc/glove-controller/cpp/Release/bench_session.exe B-T4 --glove GLOVE_PORT --receiver RECEIVER_PORT
build/windows-msvc/glove-controller/cpp/Release/run_test.exe B-T4
```

The script asks for each position and waits for Enter:

0. The script sends `vibration on` first, so the glove can play the Calibrated pattern.
1. **Position A:** rest the glove still on a fixed surface (a hand cannot hold 1°). Enter sends `calibrate`; after 2.5 s it measures 3 s (`hold_a`).
2. **Right, left, forward, back:** tilt the glove and hold it, press Enter, it measures 2 s each (`right`, `left`, `forward`, `back`).
3. **Position B:** put the glove in another position (at least 5° from A), keep it still, press Enter; it measures 2 s (`position_b`), sends `calibrate` again, waits 2.5 s and measures 3 s (`hold_b`).

## What the test checks

- `hold_a` and `hold_b`: the mean of `tilt_x_deg` and `tilt_y_deg` is within **0 ± 1°**, and `is_calibrated` is 1 on every line;
- `right`: x goes positive by at least **10°** and y changes less; `left`: x negative; `forward`: y positive; `back`: y negative (D4: tilt > 0 rolls the ball to + on that axis);
- `position_b` reads at least **5°** away from the first zero (so the second calibration really is in another position);
- the glove printed `motor_on,4` (the Calibrated pattern) after each of the two `calibrate` commands, before the next position starts: the glove already calibrates in `setup()`, so a failed remote calibration would still read 0 in `hold_a`; the pattern shows that the new calibration happened;
- the receiver acknowledged `calibrate` twice; every phase has at least 20 GloveData samples; no `err,...` lines.

## What the instructor can edit

- In `capture.log` change the `rx` tilt values of a phase (for example the sign of x in `right`): FAIL on that phase.
- Delete the `phase,<name>` ... `phase_end` markers of a phase: FAIL (no samples).

## ASSUMPTIONS (#44)

- **Signs:** they come from the design document: the Board frame ("+x to the right edge as seen by the player, +y to the far edge") and "hand_tilt_x_deg > 0 → the ball should roll to +x" (same for y). So "right" is the right side of the hand down (x > 0), "left" the left side down (x < 0), "forward" the fingers down (y > 0), "back" the fingers up (y < 0). The bench shows only how the IMU is mounted on the glove (#198); it is not the source of the expected signs.
- **Surface instead of the hand:** the method says "with the hand in a position", but the script asks for the glove on a fixed surface, because a hand cannot be held within 1° for 3 s. The tilts are made with the glove in the hand.
- The size of a tilt (at least 10° on its axis, and the other axis changes less) and of "another position" (at least 5° away from A) are **starting values**; B-T4 gives no sizes.
- The held position is checked by the mean of the window (a window of at least 20 samples), not by every sample: a still glove on a surface reads steadily, a hand does not hold 1°.
- The receiver's `calibrate` command stands in for the platform: it raises `calibrate_request` for 1 s (5 GameInfo), so the script waits 2.5 s before it measures.
