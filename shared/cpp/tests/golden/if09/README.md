# Golden data of the IF-09 comparison test

Used by `recording_comparison_test.cpp` (issue #262). The data was made once with the old code and is kept here with the way it was made (PORTING.md, section 12: a generator that only produced data once is deleted, its data stays).

## `python_reader_golden.json`

What the old Python code decides about the same inputs. Made with `shared.tools.replay.replay.read_jsonl`, `load_fixture` and `shared.interfaces.validate_file`, on the commit this file was added in.

| Part | What it holds |
| --- | --- |
| `recording_cases` | 33 small recordings, written out in `text`. A recording is accepted when line 1 passes `recording_header` and every other line passes `recording_line` (what the D RecordingReader checks, without skipping bad lines). `accepted` says what Python decided; for accepted ones also `header` and `lines` (`[t_recv_s, topic]`). |
| `fixture_cases` | 17 small fixture files, with `load_fixture` as the reference (`fixture_line` schema, known topic). Accepted ones list `[t_s, topic]` in the order `load_fixture` returns them (sorted by `t_s`, equal times keep the file order). |
| `recording_files` | The recordings of the repository (E-T8, E-T15, D-T6, and `recorder_ts_output.jsonl` below): header and `[t_recv_s, topic]` per line. |
| `fixture_files` | Fixture files of the repository (E-T2, E-T3, E-T7, E-T8, D-T4, C `demo`): `[t_s, topic]` per line, sorted. |

The C++ reader must accept and refuse the same inputs and return the same header, times, topics and order. Error texts are not compared: they are different libraries. The unit tests check that a text names the file and the line.

## `recorder_ts_output.jsonl`

A recording that the real TypeScript Recorder (`control-station/recorder.ts`, class `Recorder`) wrote. The Recorder was driven without a broker: `on_message` was called with the lines of `control-station/fixtures/E-T15/replay.jsonl`, after a `sys/online/vision` message and a `game/state` in `ready` (copied from the `playing` message of that file), and ended with `game/state` `finished`. So the file holds the header, a retained snapshot, and bool and object messages. `start_time_s` and `git_commit` are the values of that run.

The C++ writer gets the header and the lines of this file and must write the same JSON, line by line, with the fields in the same order.

Not the same, on purpose: the keys inside `msg` come out in alphabetical order (nlohmann's `json` sorts them); TypeScript keeps the order it got. Readers do not depend on key order.

Known differences, not in the golden cases: on a few inputs that no writer of ours produces, the C++ reader and the Python code decide differently. The C++ reader accepts a UTF-8 BOM at the start of the file, which Python refuses. It refuses `NaN` and `Infinity`, a line separated only by `\r`, and a `game_id` that ends in a newline (Python's `$` matches before a final newline), which Python accepts. Except for the BOM, the C++ answer is the stricter one; none of this is a bug.
