# B-T3 Disconnect

Requirement: B-R4

**Method:** The receiver stops sending GameInfo but keeps listening.

**Pass if:** Within 1 s the glove plays the "disconnected" pattern; GloveData keeps arriving.

Run from the repository root (after building `glove-controller/cpp/`):
`build/windows-msvc/glove-controller/cpp/Release/run_test.exe B-T3` (Linux: `build/linux-gcc-release/glove-controller/cpp/run_test B-T3`),
or with a new capture: `... B-T3 --input DIR`.

## Inputs

| File | What it is |
| --- | --- |
| `capture.log` | What `bench_session B-T3` wrote: the lines of the glove and of the receiver with the time of the PC (`<t_s>`, TAB, `glove`/`receiver`/`pc`, TAB, text). |

**Needs the firmware of `main` (#198 or later) on the glove:** the "disconnected" pattern and the `motor_on` line come with the main loop of #198.

The glove prints `motor_on,0,<t_us>` when it plays its own "disconnected" pattern (pattern id 0). The receiver prints
`rx,...` for every GloveData and `ok,gameinfo_off,...` when it has stopped GameInfo.

## The real capture (2026-12-01)

Glove: ESP32-C3 with the firmware of `main` after #198; receiver: the demo board (classic ESP32). Taken by Arif with
`tools/bench_session.py B-T3`. `run_test.py B-T3`: PASS 7/7, the disconnected pattern 0.875 s after `gameinfo off`, the
longest gap between `rx` lines 62 ms.

## Taking the real capture

1. Connect the glove and the receiver board. Keep both ports free (no monitor open).
2. From the repository root (Windows Release build; on Linux use `build/linux-gcc-release/glove-controller/cpp/`):

```
build/windows-msvc/glove-controller/cpp/Release/bench_session.exe B-T3 --glove GLOVE_PORT --receiver RECEIVER_PORT
build/windows-msvc/glove-controller/cpp/Release/run_test.exe B-T3
```

The script sends `gameinfo on`, waits 3 s (the glove is connected and quiet), sends `gameinfo off`, waits 3 s, and sends
`gameinfo on` again. Both ports are opened with DTR and RTS off.

## What the test checks

- the script sent `gameinfo off` and the receiver confirmed it (`ok,gameinfo_off`);
- the glove did not play the pattern in the 1.5 s before `gameinfo off` (GameInfo was still flowing);
- the first `motor_on,0` after `gameinfo off` comes within **1.02 s**;
- `rx` lines keep arriving: at least 1 s after the pattern, and no gap longer than **300 ms** from `gameinfo off` to the
  end (the platform counts the glove as lost after 300 ms without GloveData, `GLOVE_DATA_LOSS_MS`);
- there are no `err,...` lines.

## What the instructor can edit

- In `capture.log` move the `motor_on,0` line 0.2 s later: FAIL (too slow). Delete it: FAIL (no pattern).
- Delete the `rx` lines between two times 0.4 s apart: FAIL (gap).

## ASSUMPTIONS (#43)

- The time starts when the script writes `gameinfo off` (a few ms before the receiver really stops). The glove plays the
  pattern 1 s after the LAST GameInfo, which is at most 200 ms before `gameinfo off`, so the time from `gameinfo off` is
  at most 1.0 s. The limit is 1.0 s + 0.02 s for the time the PC needs to see a line. The 1 s in the firmware (B.8) is
  not changed.
- The "disconnected" pattern is the glove's own `motor_on,0` line (IF-01 has no wire id for it).
- GloveData "keeps arriving" means: no gap above `GLOVE_DATA_LOSS_MS` (300 ms) and rx lines still coming 1 s after the
  pattern.
