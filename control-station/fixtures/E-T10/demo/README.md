# E-T10 short run for the Dec 4 demo

The same test as `fixtures/E-T10/`, with only the cases we show live (about 20 s):

1. `set_mode` refused while playing.
2. Pause and resume, with the same game_id.
3. A hand enters the playfield: playing → paused.
4. Automatic rescan with a new maze, then Resume: the game goes on with the same game_id.
5. Platform E-stop while playing (result aborted), then clear_e_stop and the release: e_stop → setup → ready.

`params.json` is a copy of the full test's. The check that every IF-07 command is in the table runs only for the
full folder, so this table can stay short.

## Run

Broker and the C++ GameManager as in `../README.md`, then from the repository root:

```
python control-station/run_test.py E-T10 --input control-station/fixtures/E-T10/demo
```

## Show a FAIL

In `transitions.json`, change the expected state of one step, for example the pause step:

```
{"command": "pause", "expect": ["paused"]}   ->   {"command": "pause", "expect": []}
```

Run again: `pause and resume, step 1` fails with `states ['paused'], expected []`. The last lines give the
path of GameManager's log (`game_manager log: ...`) and `E-T10: FAIL`. Change it back afterwards.

Run the full test (`python control-station/run_test.py E-T10`, about 2.5 min) before the demo and show its result.
