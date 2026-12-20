# Golden data of the GameWorld comparison test

`python_golden.json` holds what the real Python `GameWorld` (`control-station/fixtures/game_world.py`) publishes
for one scripted run.

| Key | What it holds |
| --- | --- |
| `rate_hz` | The frame rate (25 Hz). |
| `examples` | The topic's own fields given to the class for each world topic: the first example of the topic in `shared/interfaces/examples/messages.json`, without the envelope (as `run_test.py` gives them). |
| `steps` | What happens, in order, half a period before a tick: `action` is `none`, `change` (with `changes`), `reset`, `scan` (`publish_scan`) or `ball_frame` (with `frame`, the keyword arguments of `publish_ball_frame`); then `ticks` frames are published. |
| `messages` | Everything Python published, in order, as `topic` and `message` (envelope included). |

The steps use every rule of the class at least once: a hidden ball, a route that is not valid, a new and the same
`maze_id`, an edit state change, a stopped edit state stream, the platform E-stop and fault, a stopped platform, a
lost glove, test frames with and without position and distance, a scan and a reset. The two runs of 30 ticks let
the 1 Hz edit state come.

The rate is 25 Hz and not the 30 Hz of the E tests: the C++ timer counts whole milliseconds, so 30 Hz runs at
33 ms there, and the 1 Hz edit state would come one frame later than in Python. 40 ms is exact in both.

## How it was made

The generator was run once and is not kept in the repository. It built the real Python class, did not start it and
did not connect a broker. It recorded what the class's two `Bus` objects handed to `publish_raw` (after the
validation of the message against its schema), called `publish_scan()` as `start()` does, and ran the class's own
publish loop in the main thread, with the stop event replaced by a small object that moves a virtual monotonic
clock (exact fractions) and performs the next step half a period before a tick. Nothing in the Python files was
changed.

## What is compared

`game_world_comparison_test.cpp` runs the same steps against the C++ class and compares the whole list: the number
and the order of the messages and every field except `timestamp_s` (topic fields, `seq`, `version` and `writer`).
`sys/online/vision` and `sys/online/bridge` are left out: the Python recorder did not see them.

The values of `timestamp_s` are not compared: the Python run had a clock of its own, the C++ test uses the virtual
clock of the fakes.
