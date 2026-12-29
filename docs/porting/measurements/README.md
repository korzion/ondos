# Measurements: old and new version

PORTING.md, section 15. The old version is tag `v0.3-module-demo` (Python and TypeScript, #276). The new version is
measured again with the same scripts on the final state (#341); its numbers here are a first look from the same day.

**Laptop:** the demo laptop (Ryzen AI 9 HX 370, Windows 11, 240 Hz screen). **Camera:** the c922 above the real plate,
640 x 480 at 30 fps. **Date:** 29 Dec 2026. New version: main `294c2e1` with #470 and #471.

## Results

| Measurement | Old | New, first look |
| --- | --- | --- |
| Auto Controller start-up (median of 3) | 6.4 s (first start 9.3 s) | 0.09 s |
| Ball sample to TargetTilt at the board, PID: median / p99 | 5.2 / 9.6 ms | 1.5 / 4.2 ms |
| Ball sample to TargetTilt at the board, AI: median / p99 | 6.9 / 11.0 ms | 1.5 / 3.6 ms |
| Vision CPU, % of one core | 142–163 | 115–123 |
| Vision `frame_age_ms` as logged: median / p95 | 30 / 46 ms | 40 / 56 ms |
| Vision, frame arrived to ball published: median / p95 | 8.2 / 10.0 ms | 6.6 / 8.6 ms |
| Memory (working set): Vision | 90 MB | 52 MB |
| Memory: Auto Controller | 306 MB | 8 MB |
| Memory: bridge | 36 MB | 8 MB |
| Memory: GameManager | 170 MB | 8 MB |
| Memory: Recorder | 142 MB | 8 MB |
| Memory: Control Station app, idle | 529 MB | 131 MB |
| Installed files | about 1.5 GB (`.venv` 939 MB, `node_modules` 596 MB) | 27 MB (programs and DLLs) |
| D-T4, 10 runs | 10 of 10 pass | #341 |
| Languages each shared rule is written in | 2 (Python, TypeScript) | #341 |
| E-T14 on a 60 Hz screen: message to screen, p99 (limit 20 ms) | 22.2 and 20.2 ms, fails | 32.9 ms, fails; with #473 18.3 and 17.6 ms, passes |

## How to read them

- **`frame_age_ms` as logged is too high on Windows, in both versions.** With DirectShow, OpenCV's `grab()` returns at
  once and `retrieve()` waits for the frame. Vision takes the arrival time between the two, so the wait for the next
  frame (up to 32 ms) is counted as age. The row "frame arrived to ball published" takes the time after `retrieve()`,
  with a temporary change in both versions. The new version looks slower in the log only because its camera thread
  always waits a whole frame period.
- The chain (Auto Controller, bridge, serial write) is measured with the pretend board over TCP and a made-up ball, so
  the USB cable and the servos are not in it. Frame arrival to serial write is about the sum of the two parts.
- The old installed files also hold the training packages (PyTorch) and the build tools.
- D-T4 was already stable in the old version, so it is not an improvement.
- E-T14 ran with the Twin in front and the window in full view, on the demo laptop's screen set to 60 Hz. The frame
  rate passes in every run (at least 59.8 FPS, limit 58).

## How to run

Needs the station closed, `psutil` in the venv, and a broker of its own on port 1894 (`mosquitto -p 1894`). For the old
version, make a checkout of the tag: `git worktree add --detach ../ondos-old v0.3-module-demo`.

```
python measure_program.py start auto_controller 3 -- ../../../build/windows-msvc/bin/Release/auto_controller.exe --port 1894
python measure_program.py load vision 25 -- ../../../build/windows-msvc/bin/Release/vision.exe --port 1894
python measure_chain.py ../ondos-old old
python measure_chain.py ../ondos-old new ../../../build/windows-msvc/bin/Release
```

Start the old programs from the root of the tag's checkout, with `PYTHONPATH` set to that folder:
`python auto-controller/auto_controller_app.py --port 1894` and `python -m vision --port 1894`.
