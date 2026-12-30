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
- The chain is not the decision latency of PORTING.md section 15 (about 1.3 ms), which was already short and is not
  shown as an improvement. The decision is only the controller's own calculation; the chain also has the bus, the
  bridge and the serial write.
- The old installed files also hold the training packages (PyTorch) and the build tools.
- D-T4 was already stable in the old version, so it is not an improvement.
- E-T14 ran with the Twin in front and the window in full view, on the demo laptop's screen set to 60 Hz. The frame
  rate passes in every run (at least 59.8 FPS, limit 58).

## How to run

Close the station first. The scripts need `psutil` and `paho-mqtt` in the venv, and a broker of their own on port 1894:
`mosquitto -p 1894`. The commands are for PowerShell, **from the repository root**, with the venv active.

The old version needs a checkout of the tag, next to this one, with its packages installed as its README says:

```powershell
git worktree add --detach ../ondos-old v0.3-module-demo
$M = "docs/porting/measurements"
$NEW = "build/windows-msvc/bin/Release"
$OLD = (Resolve-Path ../ondos-old).Path
```

### Start-up, CPU, `frame_age_ms` and memory

`start` measures the start-up time; `load` prints CPU, memory and, for Vision, `frame_age_ms`.

```powershell
# New
python $M/measure_program.py start auto_controller 3 -- $NEW/auto_controller.exe --port 1894
python $M/measure_program.py load auto_controller 25 -- $NEW/auto_controller.exe --port 1894
python $M/measure_program.py load vision 25 -- $NEW/vision.exe --port 1894
python $M/measure_program.py load bridge 10 -- $NEW/platform_bridge.exe --port COM3 --broker-port 1894
python $M/measure_program.py load game_manager 10 -- $NEW/game_manager.exe mqtt://127.0.0.1:1894
python $M/measure_program.py load recorder 10 -- $NEW/recorder.exe mqtt://127.0.0.1:1894
python $M/measure_program.py load cs_app 10 -- $NEW/cs_app.exe mqtt://127.0.0.1:1894
```

The old programs start in the old checkout, so give this script's full path there:

```powershell
# Old
$MP = (Resolve-Path $M/measure_program.py).Path
Push-Location $OLD
$env:PYTHONPATH = $OLD
python $MP start auto_controller 3 -- python auto-controller/auto_controller_app.py --port 1894
python $MP load auto_controller 25 -- python auto-controller/auto_controller_app.py --port 1894
python $MP load vision 25 -- python -m vision --port 1894
python $MP load game_manager 10 -- node node_modules/tsx/dist/cli.mjs control-station/game-manager/main.ts mqtt://127.0.0.1:1894
python $MP load recorder 10 -- node node_modules/tsx/dist/cli.mjs control-station/recorder.ts mqtt://127.0.0.1:1894
Remove-Item Env:PYTHONPATH
Pop-Location
```

The old app always uses the station's broker. Stop the broker above, start `mosquitto -c shared/bus/mosquitto.conf`,
build the app (`npm run build` in `control-station/`) and add `--broker-port 1883`:
`python $MP --broker-port 1883 load cs_app 10 -- control-station/node_modules/electron/dist/electron.exe control-station`.
The old bridge runs in `tilting-platform/` with `python -m bridge --port COM3 --broker-port 1894`.

### Ball sample to TargetTilt at the board

```powershell
python $M/measure_chain.py $OLD old
python $M/measure_chain.py $OLD new $NEW
```

### Frame arrived to ball published

This needs the real camera and, on Windows, a temporary change that is not committed: take the arrival time after
`retrieve()` in place of after `grab()`. Then `frame_age_ms` of `load vision` is this row. Undo the change afterwards.

| Version | File | Change |
| --- | --- | --- |
| Old | `vision/frame_grabber.py` | Move `t_arrival_s = now_s()` below `self._camera.retrieve()` |
| New | `vision/cpp/src/usb_camera.cpp` | Call `capture_.retrieve()` already in `UsbCamera::grab()`, keep the frame, and give it out in `UsbCamera::retrieve()` |

If the new version has this change by then, `frame_age_ms` as logged is already this row.

### The other rows

| Row | How |
| --- | --- |
| D-T4, 10 runs | Old, in `auto-controller/` of the old checkout: `1..10 \| ForEach-Object { python run_test.py D-T4 --port 1894 }`. New: `1..10 \| ForEach-Object { build/windows-msvc/auto-controller/cpp/Release/run_test.exe D-T4 --port 1894 }`, from the repository root (`ctest` does not have this test, because it needs a broker) |
| E-T14 | As in [its README](../../../control-station/fixtures/E-T14/README.md), with the screen set to 60 Hz. Old app: `$env:ONDOS_TWIN_LOG = "out/e-t14-twin-log.jsonl"`, then `node_modules/electron/dist/electron.exe .` in `control-station/` |
| Installed files, old | Size of `.venv`, `node_modules` and `control-station/node_modules` |
| Installed files, new | Size of `build/windows-msvc/bin/Release`, only the station's programs and the DLLs |
| Languages of each shared rule | Counted by hand in `shared/` |

The size of a folder in MB: `(Get-ChildItem FOLDER -Recurse -File -Force | Measure-Object Length -Sum).Sum / 1MB`.
