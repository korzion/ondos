# E-T12 short run for the Dec 4 demo

The same test as `fixtures/E-T12/`, but game/state is logged for 20 s instead of 10 minutes (about 40 s in all,
including the start of GameManager). Only `duration_s` differs from the full test's `params.json`.

## Run

Broker and the C++ GameManager as in `../README.md`, then from the repository root:

```
python control-station/run_test.py E-T12 --input control-station/fixtures/E-T12/demo
```

The output gives the rate, the largest gaps and the path of the logged timestamps (`game/state log: ...`).

## Show a FAIL

In `control-station/cpp/game_manager/game_limits.h`, change `kHeartbeatPeriod{100}` to
`kHeartbeatPeriod{250}`, build and run again: the rate shows about 4 Hz, the gaps about 250 ms, and the last lines
give `E-T12: FAIL`. Change it back afterwards.

Run the full test (`python control-station/run_test.py E-T12`, about 10.5 min) before the demo and show its result.
Keep the laptop plugged in and awake for it (see `../README.md`).
