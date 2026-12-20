# Golden data of the replay comparison test

Used by `replay_comparison_test.cpp` (issue #326). The Python playback tool (`shared/tools/replay/replay.py`) made `python_replay_golden.json` once, from the files in this folder.

| File | What it is |
| --- | --- |
| `e_t8_replay.jsonl`, `e_t15_replay.jsonl` | Frozen copies of `control-station/fixtures/E-T8/replay.jsonl` and `E-T15/replay.jsonl`. A later change of the fixtures does not change them. |
| `old_recording.jsonl` | Written as a recording from before an interface change: an invalid first line without `timestamp_s`, a blank line, the variable `serial_port` that left the interface, an unknown topic, a number outside its range (`intensity_pct` 101), one line of every kind that is never replayed, and valid lines. |
| `fixture.jsonl` | A fixture with lines out of order, a line with its own `seq`, one with `writer` = `replay`, a retained topic and a `sys/online` line. |
| `python_replay_golden.json` | What the Python tool sent. |

How it was made: a Python script replaced the `Bus` and the clock of `replay.py` by a fake Bus that stores every message and by a virtual clock. It then ran `Replayer` for each case and `play_fixture` once, so no broker and no real waiting are in the numbers.

- `online`: the programs that are online from the start. `online_later`: a program that goes online `after_s` after the first line was due.
- `sent_at_s` and `timestamp_offset_s` count from the first message that was sent.
- A `vision/image` line of a fixture (a JPEG file) is not covered.

## Known differences

- **The text of a reason.** The C++ checks word it differently from `jsonschema`, so the test compares topics, line numbers and counts.
- **A damaged line.** The Python tool reads the whole file first and refuses a recording with one line that is not JSON. The C++ tool reads while it plays: it leaves the line out, counts it as invalid and plays the rest. The same holds for a line with a field other than `t_recv_s`, `topic` and `msg`, which the Python tool did not look at. Only the unit tests cover this.
- **Pause.** The Python tool looks at the pause flag every 50 ms, the C++ tool reacts at once. Only the unit tests cover it.
