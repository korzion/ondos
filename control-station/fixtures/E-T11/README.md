# E-T11 Finish

Requirement: E-R8

**Method:** 20 fixture games with the ball near and on the exit.

**Pass if:** No early or false finish.

## Inputs

`games.json` has 24 games: the 20 the method asks for, and 4 more for the upper limit of `exit_hold_frames` and
for pause and resume. Each game is a list of camera frames, written as `[label, count]` runs:
`"on"` is a frame with the ball on the exit marker (vision/ball `is_on_exit = true`), `"near"` a frame with the
ball close to it but not on it (`is_on_exit = false`). So `[["near", 30], ["on", 15]]` is 30 frames near the exit,
then 15 on it.

- `frames`: the frames sent after start. `["pause"]` and `["resume"]` between them send that command, and the test
  waits for paused or playing before the next frame. Frames sent while paused must not count.
- `ready_frames` (optional): frames sent in ready, before start. They must not count (IF-05: counted only in
  playing).
- `exit_hold_frames` (optional): this game's value; without it the one in `params.json` is used.

The expected result is not written in the file. The test computes it with its own short formula (section 3,
reference computation): the game must finish at the first frame where `exit_hold_frames` frames in a row are
`"on"` while playing, and must not finish at all if that never happens. Pause and resume start the count again
(ASSUMPTION, written in #98: section 5 and IF-05 only say the frames are counted in playing).

`params.json`:

| Key | Meaning |
| --- | --- |
| `world_rate_hz` | Rate of the frames, and of platform/state and glove/state from the stand-in world. |
| `settle_s` | How long the test waits after the frames before the finish frame before it checks that the game is still playing. |
| `state_timeout_s` | How long the test waits for each state, and for GameManager to report a new exit_hold_frames. |
| `mode` | The mode of every game. |
| `exit_hold_frames` | Consecutive on-exit frames that finish a game (E.7, start value 15). |

`settle_s` and `state_timeout_s` are our choice; the design document gives no timing for them. `settle_s` must stay
below `ball_lost_pause_s` (2 s), or the game pauses because no frame comes.

### What can be edited

The frames of any game, new games, `ready_frames`, `exit_hold_frames` per game or in `params.json`, and the other
values in `params.json`. exit_hold_frames must stay within GameManager's limits (1 to 120); a value outside them
comes back clamped and the game shows FAIL ("could not start the game"). Another folder can be given with
`--input DIR`.

## How the test runs

The test starts GameManager itself and stands in for the other programs with `GameWorld`
(`control-station/fixtures/game_world.py`), as in E-T10. For each game:

1. A new game in ready: E-stop, clear_e_stop, set the mode (as in E-T10).
2. Set exit_hold_frames on `cs/variables/game` and wait until `game/variables_spec` shows it. It is a "next"
   variable (E.7), so it is set before start.
3. Stop the world's own vision/ball stream; from here on only the test sends frames (each vision/ball with its
   plan/route). Send `ready_frames`, then `start`.
4. Send every frame (and pause or resume) before the expected finish frame, wait `settle_s`, and check that the
   game is still playing (or paused, if the last command was pause).
5. If the game should finish: send the finish frame and check finished with result completed. Then send the
   frames after it, wait `settle_s`, and check that the game is still finished with result completed. A pause or
   resume after the finish frame is not sent.

The whole run takes about 80 s, including the start of GameManager through tsx (Windows laptop). For the Dec 4
demo there is a short run of 6 games in `demo/` (about 30 s, see `demo/README.md`).

```
python run_test.py E-T11
```

A broker must run on 127.0.0.1:1883. Node and the Control Station packages (`npm install`) are needed, because
the test starts GameManager through tsx.

## Showing a FAIL

Editing the frames does not give a FAIL by itself, because the test computes the expected finish from the same
frames. To show a FAIL, break the GameManager rule in `game-manager/game_manager.ts`, `count_exit_frame`:

- `>=` to `>`: the game finishes one frame late (or not at all), FAIL for every game that should finish;
- `this.exit_frames + 1 : 0` to `this.exit_frames + 1 : this.exit_frames`: a near frame no longer resets the
  count, FAIL for the games with short visits (e.g. "one frame off resets the count");
- `if (this.state === "playing")` in `on_ball` to `if (this.state !== "finished")`: frames in ready and paused
  count, FAIL for the games with `ready_frames` and "frames on the exit while paused do not count".

An input FAIL: an `exit_hold_frames` above 120 comes back clamped, and that game shows FAIL.
