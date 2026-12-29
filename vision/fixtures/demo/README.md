# Dec 4 demo commands

In the Vision demo (C.9) only Vision and a local broker run, so no Control Station sends `cs/command`. These two files stand in for it (#230):

| File | Command | Demo step |
| --- | --- | --- |
| `calibrate_camera.jsonl` | `calibrate_camera` | 1. Calibration: the markers and the reprojection error on the live image |
| `read_maze.jsonl` | `read_maze` | 2. Maze reading: walls, exit, distance map and route on the live image; again after a wall is moved, if needed |

Step 4 (maze change) needs no command: the hand pauses Vision and the plate is scanned again by itself. The path with detection off (Pause, Read maze) is shown by `python run_test.py C-T8` (its `detection: false` scenario).

## Running

From the repository root, each in its own terminal:

```
mosquitto -c shared/bus/mosquitto.conf   # the team broker (TCP 1883)
python -m vision --show                  # camera; --clip DIR for the backup clip
mosquitto_sub -h 127.0.0.1 -t vision/ball -t vision/maze -t vision/edit_state -t 'plan/#' -v   # optional

python -m shared.tools.replay fixture vision/fixtures/demo/calibrate_camera.jsonl
python -m shared.tools.replay fixture vision/fixtures/demo/read_maze.jsonl
```

- On the printed plate two control variables have to be set first, and with a recorded clip the commands must come at the right moments of the clip: see "Running on the printed plate" and "The demo with a recorded clip" in `vision/README.md` (`python -m vision.tools.demo_commands` sends the files by itself, `--side-by-side` shows the camera frame next to the overlay).
- The replay tool adds the envelope (`timestamp_s`, `seq`, `version`) and sends as `cs_app`, the writer of `cs/command`, so Vision takes the command as live. With `mosquitto_pub` the envelope would have to be typed by hand, and the bus drops a wrong message without a word.
- Without a fresh `game/state` (GameManager is off), Vision accepts both commands (`command_rules.py`).
- `read_maze` scans only with the plate level (tilt below 2.5°): a tilted plate gives `vision/edit_state` with reason `plate_not_level`.
- Vision calibrates once by itself on the first frame with all 4 markers, and reads the maze by itself once the plate has been still for `edit_clear_time_s`. The commands repeat both on demand.

`file`, `mode` and `speed` are null: `cs.command.schema.json` requires them, and they are used only by `set_mode` and `replay`. The files are checked by `python -m pytest vision/tests/test_demo_commands.py`.
