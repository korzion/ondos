# E-T13 short run (Dec 4 demo)

Two games from `../games.json`, about 30 s:

- "rolls, then stops": one not_moving warning 3 s after the ball stops.
- "stuck away from the exit: both warnings": not_moving and away_from_exit in the same game, each with its own
  cooldown.

`params.json` is a copy of the full test's.

## Run

Broker and the C++ GameManager as in `../README.md`, then from the repository root:

```
python control-station/run_test.py E-T13 --input control-station/fixtures/E-T13/demo
```

## Show a FAIL

The test computes the warnings from the games and the variables, so editing a game does not give a FAIL. Give a
variable a value outside GameManager's limits, for example in `params.json`:

```
"not_moving_time_s": 3   ->   "not_moving_time_s": 40
```

Run again: `GameManager takes the warning variables` fails, because GameManager clamps the value to 30 and
reports it back. The last lines give the path of GameManager's log (`game_manager log: ...`) and `E-T13: FAIL`.
Change it back afterwards.

A FAIL in GameManager itself is in `../README.md`, "Showing a FAIL".

Run the full test (`python control-station/run_test.py E-T13`, about 1.5 min) before the demo and show its result.
