# C-T6 Wall hits

Requirement: C-R6

**Method:** Recorded games; hits labelled by hand from the video.

**Pass if:** ≥ 80 % found, ≤ 1 false hit per minute.

```
python run_test.py C-T6
python run_test.py C-T6 --input <folder with your own params.json, recordings and hit files>
```

## Inputs

`params.json`

| Field | Meaning |
| --- | --- |
| `games` | The games to check: each has a `recording` (IF-09 `.jsonl`) and a `hits` file. A name in this folder, or a path from the repository root such as `shared/samples/<game_id>.jsonl`. |
| `match_window_s` | A detected hit counts as found when it is on the same wall side and at most this far in time from a labelled hit; each labelled hit takes at most one detected hit. |
| `min_found_fraction` | Share of all labelled hits that must be found (0.8 = 80 %). |
| `max_false_hits_per_min` | Detected hits that match no labelled hit, per minute of ball samples, at most. |
| `variables` | Vision control variables to change from their defaults for this run, for example `{"wall_hit_margin_mm": 3.0}`; `{}` uses the defaults of `vision/config/variables.json`. |

Hits file (`<game>_hits.json`): `recording` (the file it belongs to), `labelled_by` (who labelled it, or how it was made) and `hits`, a list of `{"t_s": ..., "wall_side": "n" | "e" | "s" | "w"}`. `t_s` is the time of the hit in seconds from `start_time_s` in the header of the recording.

`maze.json`, `simulated_game.jsonl`, `simulated_game_hits.json`, `simulate_game.py`: the simulated game used until a real one is recorded (see below).

## What the test does

For each game the test reads the recording in order: every `vision/maze` sets the maze, and every `vision/ball` sample goes to Vision's `EventDetector` with the variables above. The time of a detected hit is the Recorder's `t_recv_s` of its `vision/ball` line. Then the detected hits are matched with the labelled ones; the output lists the missed and the false hits with their times, and the two checks are made over all games together. No camera, broker or other module is needed.

ASSUMPTIONs (#58):

- No game has been recorded on the real plate yet. Until then the fixture is a 60 s game made by `simulate_game.py`: the ball rolls on the demo plate (8 x 8 cells of 25 mm, only outer walls) under a tilt that changes every few seconds, bounces off the walls, is measured at 30 frames per second with 0.5 mm noise and 2 % dropped frames, and is filtered with BallTracker's BallFilter. Its hits file lists every impact faster than `wall_hit_min_speed_mm_s`, in place of hits labelled by hand. A real recording from `shared/samples/` and its hand-labelled hits file replace it in `games`, or are added next to it.
- The simulated plate has only outer walls. In a much busier simulation in the six team mazes (tilt changing every 0.5-3 s, the 14 mm ball bouncing in 25 mm corridors) EventDetector finds 79 % of the impacts faster than 30 mm/s (99 % of those faster than 50 mm/s), with about 2.5 false hits per minute; almost all misses are touches at 30-50 mm/s and most false hits are touches below 30 mm/s. So `wall_hit_min_speed_mm_s` has to be tuned with a real recording, which is what this test is for.
- Hits are labelled by the time from the start of the recording and the wall side; `match_window_s` (0.25 s) allows for labelling from a video by hand and for the filter, which sees the drop of the speed a frame or two after the bounce.

`python vision/fixtures/C-T6/simulate_game.py` (from the repository root) writes the simulated game again; the same seed gives the same files.

### What can be edited

- `params.json`: other games, a wider or narrower `match_window_s`, other limits, other Vision variables.
- The hits file: add, remove or move labelled hits; the found share and the false hits follow.

## Broken version (end of the demo)

Set `"variables": {"wall_hit_min_speed_mm_s": 100}` in `params.json`, as if only hard hits counted: the gentler labelled hits are no longer found and "labelled hits found" FAILs (16 of 40, 40 %).
