# Golden data of the GameManager comparison test

`ts_golden.json` holds what the TypeScript `GameManager` (`control-station/game-manager/game_manager.ts`) published
for 11 scripted scenarios.

| Key | What it holds |
| --- | --- |
| `start_time_s` | The clock at the start of every scenario (Unix seconds). |
| `defaults` | One valid message of every input (own fields only) and its writer. |
| `scenarios` | `name`; `previous_state`, the retained `game/state` of a previous run given to the constructor, or null; `steps`; `published`. |
| `steps` | One per line: `[t_ms, "tick"]`, `[t_ms, "online", is_online]` for `sys/online/vision`, or `[t_ms, input, fields]`: the defaults of `input` with `fields` on top. |
| `published` | Everything the class published, in order: `[topic, fields]` without the envelope. |

The inputs are `command` (`cs/command`), `variables` (`cs/variables/game`), `maze`, `distance_map`, `route`, `ball`,
`edit_state`, `platform` (`platform/state`) and `glove` (`glove/state`). The scenarios cover setup and ready, the start
and resume conditions, every pause rule, the finish rule, the time limit, E-stop and its clearing, maze changes and
`read_maze`, the mode button and `set_mode`, both warnings with their cooldown, the variables and a restart after a
game that was playing or finished.

## How it was made

The generator was run once and is not kept in the repository. It built the TypeScript class with a fake clock
(`start_time_s + t_ms / 1000`) and a publisher that recorded each `publish(topic, fields)`, and called its handlers
directly, without a broker. Each message got the envelope `timestamp_s` = the clock, `seq` counting from 0 in each
scenario, `version` 1 and the writer of `defaults`. Inputs and ticks came every 100 ms. Nothing in the TypeScript files
was changed.

## What is compared

`game_manager_comparison_test.cpp` builds the same messages, checks each one as the Bus does (`parse_message`), sends
it to the C++ class at the same clock and compares the whole published list:

- the number and the order of the messages and their topics;
- every field, numbers within 1e-9 (`Math.hypot` and `std::hypot` may differ in the last bit);
- `game_id` by its order of appearance (`game-1`, `game-2`, ...), not by value: it is local time, and the generator and
  the test may run in different time zones. The test still checks when a new id comes and when an old one is kept.
  `make_game_id` itself is checked in `game_id_test.cpp`.

## Left out on purpose

- Replayed inputs (`writer = replay`): the C++ Bus drops them before they reach GameManager (redundant guard).
- `set_mode` without `mode`: the Bus rejects it on receive (IF-07 checks), so it cannot reach the class.
- Command replies (`sys/reply/game_manager`): the TypeScript version has none; they are checked in
  `game_manager_test.cpp`.
- A variable whose value is not a number: the TypeScript class skipped only that value, the C++ class rejects the
  whole message, as IF-07 asks (#367). Checked in `game_manager_test.cpp`.
- A `clear_e_stop` that waits for the platform: the TypeScript class keeps it without a time limit, so releasing the
  button later is enough. The C++ class ends it with `failed` after `E_STOP_CONFIRM_TIMEOUT_MS` (1 s) and forgets
  it (#367). Checked in `game_manager_test.cpp`.
- An `e_stop` while a `clear_e_stop` waits: the TypeScript class keeps the waiting request; the C++ class ends it
  with `failed` ("replaced by a newer e_stop", #376). Checked in `game_manager_test.cpp`.
- The final full stop of each `description` in `game/variables_spec`: since #323 the descriptions come from
  `shared/interfaces/variables.json` (#266), where each ends with one; the TypeScript table had none. The test takes
  it off the C++ output before the comparison; the rest of the text must be the same.
- A plan/distance_map or plan/route for another target than vision/maze: the TypeScript class does not look at
  `target_cell`; every input here has `target_cell` = null (the exit marker). Checked in `game_manager_test.cpp`.
