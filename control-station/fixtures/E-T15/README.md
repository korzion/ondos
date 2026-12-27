# E-T15 Safe replay

Requirement: E-R11

**Method:** Replay a game with a maze change while the platform bridge and GameManager run.

**Pass if:** No TargetTilt, HostState or Warning from replayed messages; GameManager's state and the live recording do not change.

## What the test checks

ASSUMPTION (rule 7, recorded in #102): the real platform bridge is not started. It belongs to A, and a module test
never needs another module. The test checks E's side: what reaches the bridge's input topics. The bridge turns
game/state into HostState, game/warning into Warning and ai|control/target_tilt into TargetTilt (IF-02), and it
drops every message with writer = replay (A-R3, tested in A-T3). So E-R11 holds for E when every replayed message
on these topics says writer = replay and nobody turns a replayed message into a live one. The bridge and E together
are INT-05.

The test starts GameManager and Recorder and stands in for the other programs. `GameWorld`
(`../game_world.py`) publishes as Vision and the bridge, and a `cs_app` client sends the commands. Then:

1. GameManager plays the `demo` maze in `simple` mode.
2. **Phase 1 (live game):** `replay.jsonl` is played with the shared replay tool. It skips every topic whose real
   writer is online (design document, playback tool), so only the two `control/target_tilt` and two `ai/target_tilt`
   lines go out. Their `maze_id` is `demo`, so in simple mode the bridge's gate would pass the control one if it took it.
3. GameWorld goes offline (sys/online/vision = false, platform/state stops), and GameManager pauses.
4. **Phase 2 (Vision and platform offline):** `replay.jsonl` is played again. Now the Vision lines (the maze change
   to `e-t15-b`, ball, route, edit state) and the platform and glove lines go out too.

After each phase the test checks:

- The replay tool published exactly the lines whose writer was offline. The test computes this count from the
  file and from the programs it runs.
- Every replayed message on game/state, game/warning, ai/target_tilt and control/target_tilt says writer = replay,
  and no other program wrote on these topics.
- GameManager's game/state did not change: state, mode, game_id, maze_id, result, cell and distance_to_exit_cells.
  A replayed maze, ball, route, edit state or E-stop that GameManager took would change one of them.

At the end it checks the live recording. There is only a file for the live game, with no writer = replay row and no
row of the replayed maze `e-t15-b`.

## Inputs

### `replay.jsonl`

A recorded game (IF-09): a header line, then one message per line. JSONL has no comments, so each line is
described here. Every line must stay valid for its schema. The replay tool checks the header, and
`shared/interfaces` checks the messages. `t` is the time from the first line, in seconds.

| Line | t | Topic | What it is | What can be changed |
| --- | --- | --- | --- | --- |
| 1 | – | header | The recorded game: `game_id` `20261204-120000`, `maze_id` `demo`, `mode` `simple`. | `game_id` (format `YYYYMMDD-HHMMSS`) must not be today's live game. `mode`: `glove`, `ai` or `simple`. |
| 2–4 | 0.0 | vision/maze, plan/distance_map, vision/edit_state | Maze A (`demo`), its distance map, playfield `clear`. | `maze_id` of all three together. `state`: `clear`, `hand_present`, `occluded`, `rescanning`. |
| 5 | 0.1 | game/state | The recorded state `playing`. The replay tool never plays game/state. | Any valid state; it has no effect, which is what is tested. |
| 6–7 | 0.2 | vision/ball, plan/route | A ball sample at (−20, 20), the centre of cell (1,0), and its route, 2 cells from the exit. | Position, `ball_cell`, `distance_to_exit_cells`, `target_points_mm`. A leak shows as a changed `cell` in game/state, so keep `ball_cell` different from the live (0,0). |
| 8 | 0.2 | control/target_tilt | Simple-mode command 7.5° / −7.5° for maze `demo`. | Angles. `maze_id` = the live maze makes the bridge's gate pass it if it were taken. |
| 9 | 0.2 | ai/target_tilt | AI command −7.5° / 7.5° for maze `demo`. | As line 8. |
| 10 | 0.2 | platform/state | Platform sample, `mode` `simple`, no E-stop. | `fault`: `none` or a fault name. `is_e_stop`: `true` would put GameManager in e_stop if taken. |
| 11 | 0.2 | glove/state | Glove sample. | Any valid values. |
| 12 | 0.3 | game/warning | `not_moving` warning. Skipped while GameManager runs, so it never reaches the bus. | `kind`: `not_moving` or `away_from_exit`; `intensity_pct` 0–100. |
| 13 | 0.5 | vision/edit_state | Hand in the playfield (`hand_present`): the maze change starts. | `state` as above. |
| 14 | 0.6 | game/state | The recorded state `paused`. Never played. | As line 5. |
| 15–17 | 1.0 | vision/maze, plan/distance_map, vision/edit_state | Maze B (`e-t15-b`): start (1,1), exit (1,0), playfield `clear`. | `maze_id` must differ from the live `demo`; the recording check looks for it. |
| 18–19 | 1.2 | vision/ball, plan/route | Ball in maze B, cell (1,1), 1 cell from the exit. | As lines 6–7. |
| 20–21 | 1.2 | control/target_tilt, ai/target_tilt | Commands for maze B. | Angles. |
| 22 | 1.3 | platform/state | Platform reports E-stop (`is_e_stop` `true`). | `false` makes this line a plain sample. |
| 23 | 1.4 | game/warning | `away_from_exit` warning. | As line 12. |

Lines can be added or removed; the expected counts follow the file. The test does not check that a ball, its
route and the distance map agree, but keep them consistent. The values here are what the shared route planner
(`shared/mazes`, `build_distance_map` and `plan_route`) gives for each maze and ball position.

### `params.json`

| Key | Meaning |
| --- | --- |
| `world_rate_hz` | Rate of the stand-in Vision and bridge streams (vision/ball, plan/route, platform/state, glove/state). |
| `settle_s` | Wait after each step, so the last messages and the game/state after them arrive. |
| `state_timeout_s` | How long the test waits for ready, playing and paused. |
| `mode` | The live game's mode: `simple` (the control/target_tilt lines match it), `ai` (the ai/target_tilt lines match) or `glove` (game/warning would go to the glove). |
| `replay_speed` | Speed of the replay tool: 0.5, 1 or 2 (IF-07). |

The waits are our choice; the design document gives none for this test.

## How to run

1. In the repository root, once: `npm ci` (tsx and mqtt for Recorder). Build GameManager:
   [Build the C++ part](../../README.md#build-and-test-the-c-part).
2. Start a local broker: `mosquitto -c shared/bus/mosquitto.conf`.
   On Windows, if `mosquitto` is not on the PATH:
   `& "C:\Program Files\mosquitto\mosquitto.exe" -c shared/bus/mosquitto.conf`
3. No GameManager, fixture publisher, replay or real module may run: they would write the same topics.
4. `python control-station/run_test.py E-T15` (about 35 seconds).

At the end the test clears the retained game/state and maze data it left on the broker. On a failure it saves
GameManager's and Recorder's logs in the temp folder and prints their paths.
