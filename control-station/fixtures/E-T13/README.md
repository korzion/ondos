# E-T13 Warnings

Requirement: E-R10

**Method:** Fixture games that cross the thresholds.

**Pass if:** Warnings within 0.5 s.

## Inputs

`games.json` has 15 games. Each game says where the ball starts and how it moves:

- `start_mm`: ball position (x, y in mm) at start; `start_distance`: distance_to_exit_cells at start.
- `steps`: in order. Each step lasts `s` seconds. With `to_mm` the ball rolls on a straight line to that point;
  without it the ball stays. `distance` (optional) is distance_to_exit_cells during the step; without it the last
  value stays, and `null` is an unknown distance. `"visible": false` hides the ball for the step (keep it below
  ball_lost_pause_s, 2 s, or the game pauses). A step `{"command": "pause"}` or `{"command": "resume"}` sends that
  command; it takes no time. Resume needs a visible ball, so keep the ball visible around it.
- In "rolls, then stops" the ball rolls fast enough (more than `not_moving_radius_mm` per frame) that each frame
  starts a new window. The last window then does not depend on which frame GameManager counts first.
- `ready_s` (optional): the ball stays at `start_mm` this long in ready, before start. It must not count
  (IF-05: warnings only in playing).

The expected warnings are not written in the file. The test computes them with its own short rules from IF-05
(section 3, reference computation):

- not_moving: the ball stays within `not_moving_radius_mm` of the position at the start of its window for
  `not_moving_time_s`. A frame outside the radius starts a new window.
- away_from_exit: distance_to_exit_cells stays larger than the best (smallest) distance of the game so far for
  `away_hold_time_s`.
- A warning is due when the time is reached and again every `warning_cooldown_s` while the hold lasts
  (ASSUMPTION (#100): IF-05 only says "repeated at most every warning_cooldown_s"). Each kind has its own cooldown.
- intensity_pct = 50 + 50 × min(1, time over the threshold / threshold time).
- No warnings in paused (IF-05), and none while the ball is hidden (IF-04: GameManager pauses the warnings while
  the ball data is missing). An unknown distance ends an away hold.
- After resume and after a hidden ball, the windows start again; the cooldown of each kind goes on
  (ASSUMPTION (#188): section 5 says "time and warnings are frozen" in paused and does not say whether a window
  goes on or starts again).

Each due warning must arrive within 0.5 s (E-R10), and no other warning may come. GameManager computes intensity_pct
when it sends a warning and the test when it arrives, so it may differ by the change in 0.1 s (e.g. ± 1.7 % for a
3 s threshold).

`params.json`:

| Key | Meaning |
| --- | --- |
| `world_rate_hz` | Rate of the ball frames, and of platform/state and glove/state from the stand-in world. |
| `settle_s` | How long the test waits after each game for late messages. |
| `state_timeout_s` | How long the test waits for each state, and for GameManager to report the variables. |
| `mode` | The mode of every game. |
| `variables` | not_moving_time_s, not_moving_radius_mm, away_hold_time_s and warning_cooldown_s, sent to GameManager on cs/variables/game before the first game. The values are the E.7 start values. |

Two small margins are our choice (ASSUMPTION (#100)); the design document gives none: a warning may come 0.05 s
before the time the test computes for a repeat (the test sees each warning a few ms after GameManager sends it), and
a threshold less than 0.15 s before the end of a hold may or may not give a warning (GameManager checks on every
message and at 10 Hz).

### What can be edited

The steps of any game, new games, `ready_s`, and the values in `params.json`. The variables must stay within
GameManager's limits (game/variables_spec), or they come back clamped and the test shows FAIL. Another folder can
be given with `--input DIR`; `demo/` is the short run for Dec 4.

## How the test runs

The test starts GameManager itself and stands in for the other programs with `GameWorld`
(`control-station/fixtures/game_world.py`), as in E-T10 and E-T11. For each game:

1. A new game in ready: E-stop, clear_e_stop, set the mode (as in E-T10).
2. Stop the world's own vision/ball stream; from here on only the test sends the ball frames, each vision/ball
   with its plan/route. Send the start frame for `ready_s` (at least one frame), then `start`.
3. Send one frame at `start_mm`, then the frames of the steps, each at its planned time (`world_rate_hz`), so a
   step lasts as long as written. The first frame makes GameManager's first still window start at `start_mm`,
   whichever message it gets first after start. A pause or resume step sends its command in between.
   Then `stop`, and keep every game/warning that arrived.
4. Check the states (playing, then paused and playing for each pause and resume, then finished), compute the due
   warnings from the times the frames and commands were sent, and compare.

The whole run takes about 2.2 min; `demo/` (2 games) about 30 s.

```
python run_test.py E-T13
python run_test.py E-T13 --input fixtures/E-T13/demo
```

A broker must run on 127.0.0.1:1883. The test starts the C++ GameManager, so build it
first: [Build the C++ part](../../README.md#build-and-test-the-c-part).

## Showing a FAIL

Editing a game does not give a FAIL by itself, because the test computes the warnings from the same steps. To show
a FAIL, break a rule in `cpp/game_manager/game_manager.cpp`, `warn_if_held`, and build again:

- `if (held_s < threshold_s)` to `if (held_s < threshold_s + 0.6)`: every warning is 0.6 s late;
- `last_s = now_s;` to `last_warning_s_.fill(now_s);`:
  one cooldown for both kinds, FAIL for "stuck away from the exit: both warnings".
