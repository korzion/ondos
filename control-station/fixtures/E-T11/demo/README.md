# E-T11 short run for the Dec 4 demo

The same test as `fixtures/E-T11/`, with 6 of its games (about 30 s, including the start of GameManager):

1. Near, then on the exit: finished on the 15th frame on the exit.
2. One frame off the exit resets the count: no finish.
3. Frames on the exit before start do not count.
4. The ball stays on the exit after the finish frame: the game stays finished with result completed.
5. Frames on the exit while paused do not count.
6. Held after pause and resume: the count starts again after resume.

`params.json` is a copy of the full test's.

## Run

Broker and the C++ GameManager as in `../README.md`, then from the repository root:

```
python control-station/run_test.py E-T11 --input control-station/fixtures/E-T11/demo
```

## Show a FAIL

The test computes the finish frame from the frames, so editing the frames does not give a FAIL. Give one game an
`exit_hold_frames` above GameManager's limit of 120, for example the first one:

```
{"name": "near, then on the exit", "frames": ...}   ->   {"name": "near, then on the exit", "exit_hold_frames": 121, "frames": ...}
```

Run again: `near, then on the exit` fails with `could not start the game with exit_hold_frames 121`, because
GameManager clamps the value to 120. The last lines give the path of GameManager's log (`game_manager log: ...`) and
`E-T11: FAIL`. Change it back afterwards.

Run the full test (`python control-station/run_test.py E-T11`, about 80 s) before the demo and show its result.
