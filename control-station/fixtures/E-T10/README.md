# E-T10 Game states

Requirement: E-R7

**Method:** Fixture sends every command in every state, including pause, rescan and resume.

**Pass if:** Transitions match section 5.

## Inputs

`transitions.json` is the expected behaviour, written by hand from section 5 (5.2 transitions, 5.3 rules, 5.5 maze
change). The test does not read GameManager's code to decide what is right.

- `commands`: for each of the six states, every `cs/command` (IF-07) and the states game/state goes through after it.
  `[]` means the state stays. An object adds checks on the game/state after the command: `result`, `mode`, and
  `game_id` (`"same"` or `"new"`). Commands that other programs act on (calibrate, replay) change nothing here.
  The test first checks that every state lists every value of the `command` enum in
  `shared/interfaces/schemas/common.schema.json`, so a command added later cannot be left out. This check runs
  only for this folder; a shorter `--input` folder such as `demo/` (the Dec 4 short run, see `demo/README.md`)
  may list only some commands.
- `events`: cases that come from what Vision and the platform report, not from a command: a hand in the playfield,
  an occluded view, vision/edit_state that stops coming, the automatic rescan with a new maze, the manual read_maze
  path, no path after a rescan, ball (not visible, or no vision/ball at all), glove and platform data lost, a
  platform fault and a platform E-stop. Each case starts in a state (`from`) and has steps: a `command`, or a
  `world` change (the fields of `HEALTHY_WORLD` in `../game_world.py`), each with its `expect` as above and an
  optional `wait_s`.

`params.json`:

| Key | Meaning |
| --- | --- |
| `world_rate_hz` | Rate of vision/ball, plan/route, platform/state and glove/state from the stand-in world. |
| `settle_s` | How long the test watches game/state after each step. A step with `[]` passes only if nothing changes in this time. |
| `state_timeout_s` | How long the test waits for each state on the way to a case's start state. |
| `mode` | The mode every case starts in. Glove mode also checks the glove rules. |
| `set_mode_to` | The mode `set_mode` asks for. |
| `set_target_to` | The cell `set_target` asks for. Vision acts on it, not GameManager, so the state must not change. |
| `replay_file`, `replay_speed` | Fields of the `replay` command (GameManager ignores it). |
| `replay_seek_to_s` | The position of the `replay_seek` command (GameManager ignores it). |
| `paths` | How the test reaches each start state from ready: `[command, state reached]` pairs. |

`settle_s`, `state_timeout_s` and the `wait_s` of the events are our choice; the design document gives no timing
for these transitions. The lost-data cases wait longer than the defaults of `ball_lost_pause_s` (2 s),
`glove_lost_pause_s` (1 s), the 200 ms platform/state limit and the 2 s age limit of vision/edit_state (5.3).

### What can be edited

Any expected state, result, mode or game_id in `transitions.json` (the test then shows FAIL for that entry), the
steps of an event or new events, and the values in `params.json`. Another folder can be given with `--input DIR`.

## How the test runs

The test starts GameManager itself (the C++ `game_manager` program) and stands in for
the other programs:

- `GameWorld` (`control-station/fixtures/game_world.py`) publishes as Vision and the bridge: the demo maze and its distance
  map, ball and route, edit state, platform and glove state, from the valid examples in
  `shared/interfaces/examples/messages.json`, and sys/online/vision = true.
- A `cs_app` client sends the commands and reads game/state.

Before each case the world is set back to healthy and the game is brought to its start state: E-stop, clear_e_stop
(e_stop → setup → ready), set the mode, then the path from `params.json`. A new game_id needs a new second (IF-05:
`YYYYMMDD-HHMMSS`), so before a step that expects one the test waits 1 s.

## How to run

1. Build GameManager: [Build the C++ part](../../README.md#build-and-test-the-c-part).
2. Start a local broker: `mosquitto -c shared/bus/mosquitto.conf`.
   On Windows, if `mosquitto` is not on the PATH:
   `& "C:\Program Files\mosquitto\mosquitto.exe" -c shared/bus/mosquitto.conf`
3. No GameManager, fixture publisher or real module may run: they would write the same topics.
4. `python control-station/run_test.py E-T10` (about 2.5 minutes).

At the end the test clears the retained game/state, vision/maze, plan/distance_map and vision/edit_state it left
on the broker. On a failure it saves GameManager's log in the temp folder and prints its path
(`game_manager log: ...`).
