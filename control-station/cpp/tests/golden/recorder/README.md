# Golden data of the Recorder comparison test

Used by `recorder_comparison_test.cpp` (issue #325). The golden file itself is
`shared/cpp/tests/golden/if09/recorder_ts_output.jsonl`, made for the IF-09 writer (#262); its README
(`shared/cpp/tests/golden/if09/README.md`) says how: the real TypeScript Recorder (`control-station/recorder.ts`) was
driven without a broker with these messages, in this order:

1. `sys/online/vision` = true (a retained message that comes before the game),
2. `game/state` in `ready` (the `playing` message of the replay file with the state changed),
3. the lines of `control-station/fixtures/E-T15/replay.jsonl`,
4. `game/state` in `finished`.

The Recorder writes every message it receives, so apart from the retained snapshot the golden file holds exactly
those inputs. The test reads them from the golden file. It does not read `E-T15/replay.jsonl`: that file has changed
since (`target_cell` was added to its topics), and the golden file must stay what the TypeScript Recorder wrote.

The C++ test gives these messages to the C++ Recorder, with the clock set to the header's `start_time_s` and the
header's `git_commit`, and compares the file it writes with the golden file line by line.

**JSON-equal, not byte-equal.** TypeScript keeps the key order it received inside `msg`; the C++ line has them in
alphabetical order, and a whole number such as `1764849600` is written `1764849600.0`. Every reader of IF-09 takes
both. Writing the payload bytes as received would need the raw payload from the Bus (a change in `shared/`); it was
left out on purpose (#325).
