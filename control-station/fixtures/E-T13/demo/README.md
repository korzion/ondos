# E-T13 short run (Dec 4 demo)

Two games from `../games.json`, about 30 s:

- "rolls, then stops": one not_moving warning 3 s after the ball stops.
- "stuck away from the exit: both warnings": not_moving and away_from_exit in the same game, each with its own
  cooldown.

```
python run_test.py E-T13 --input fixtures/E-T13/demo
```

The files have the same format as the full folder (see `../README.md`). To show a FAIL, make the change in
`../README.md`, "Showing a FAIL", and run again.
