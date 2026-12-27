# C-T6 Wall hits

Requirement: C-R6

**Method:** Recorded games; hits labelled by hand from the video.

**Pass if:** ≥ 80 % found, ≤ 1 false hit per minute.

```
python run_test.py C-T6
python run_test.py C-T6 --input <folder with your own params.json, recordings, clips and hit files>
```

The C++ version (`vision/cpp/run_test/c_t6.cpp`) tests the Vision that the station runs, with the same inputs, checks and output. It plays the clips through the C++ VisionNode; only the camera noise of the synthetic clip comes from C++'s random numbers:

```
build/<preset>/vision/cpp/run_test C-T6
build/<preset>/vision/cpp/run_test C-T6 --input <folder with your own params.json, recordings, clips and hit files>
```

Use a Release build: the clips play in real time. `ctest` runs it in the builds without sanitizers.

## Inputs

`params.json`

| Field | Meaning |
| --- | --- |
| `games` | The games to check. Each game is one of:<br>• `{"recording": ..., "hits": ...}`: an IF-09 recording (`.jsonl`) and its hits file;<br>• `{"clip": ..., "hits": ...}`: a clip folder recorded with `python -m vision --record` and its hits file, labelled by hand;<br>• `{"synthetic_clip": {...}}`: a clip that the test draws itself (see below).<br>A file or folder name is a name in this folder, or a path from the repository root such as `shared/samples/<game_id>.jsonl`. |
| `read_maze_after_frames` | Needed when there is a clip: `read_maze` is sent to Vision before this frame, while the plate is still at the start of the clip. |
| `match_window_s` | A detected hit counts as found when it is on the same wall side and at most this far in time from a labelled hit; each labelled hit takes at most one detected hit. |
| `min_found_fraction` | Share of all labelled hits that must be found (0.8 = 80 %). |
| `max_false_hits_per_min` | Detected hits that match no labelled hit, per minute of ball samples, at most. |
| `variables` | Vision control variables to change from their defaults for this run, for example `{"wall_hit_margin_mm": 3.0}`; `{}` uses the defaults of `vision/config/variables.json`. A name that is not a Vision variable, or a value Vision does not take, is an input error. |

`synthetic_clip`: `game_s` (length of the game), `still_s` (still, level plate at the start, before the game), `seed` and `noise_sigma` (camera noise of each frame, in grey levels).

Hits file (`<game>_hits.json`): `labelled_by` (who labelled it, or how it was made) and `hits`, a list of hits, each with a `wall_side` (`"n"`, `"e"`, `"s"` or `"w"`) and its time:

- for a recording, `t_s`: seconds from `start_time_s` in the header of the recording;
- for a clip, `frame`: the number of the frame in `video.avi` where the hit is seen, counted from 0. The test turns it into seconds with the clip's `arrival_times.csv`.

`maze.json`, `simulated_game.jsonl`, `simulated_game_hits.json`, `simulate_game.py`: the simulated game and the synthetic clip, used until a real game is recorded (see below).

## What the test does

- **Recording:** the test reads it in order: every `vision/maze` sets the maze, and every `vision/ball` sample goes to Vision's `EventDetector` with the variables above. The time of a detected hit is the Recorder's `t_recv_s` of its `vision/ball` line.
- **Clip:** the clip is played through the whole Vision program, as `python -m vision --clip` does: Vision calibrates by itself at start-up, the test sends `read_maze` before frame `read_maze_after_frames`, and then every frame goes through BallTracker and EventDetector. The detected hits are the `wall_hit` messages of `vision/event`; the time of a hit is the time of its frame. Vision must publish a maze, otherwise the game cannot be checked.

Then the detected hits are matched with the labelled ones; the output lists the missed and the false hits with their times, and the two checks are made over all games together. No camera, broker or other module is needed.

ASSUMPTIONs (#58):

- No game has been recorded on the real plate yet. Until then the fixture is a 60 s game made by `simulate_game.py`: the ball rolls on the demo plate (8 x 8 cells of 25 mm, only outer walls) under a tilt that changes every few seconds, bounces off the walls, is measured at 30 frames per second with 0.5 mm noise and 2 % dropped frames, and is filtered with BallTracker's BallFilter. Its hits file lists every impact of at least 30 mm/s (`LABEL_MIN_HIT_SPEED_MM_S` in `simulate_game.py`, the starting value of `wall_hit_min_speed_mm_s`, written there so that the expected hits do not follow a change of Vision's default), in place of hits labelled by hand.
- The simulated plate has only outer walls. In a much busier simulation in the six team mazes (tilt changing every 0.5-3 s, the 14 mm ball bouncing in 25 mm corridors) EventDetector finds 79 % of the impacts faster than 30 mm/s (99 % of those faster than 50 mm/s), with about 2.5 false hits per minute; almost all misses are touches at 30-50 mm/s and most false hits are touches below 30 mm/s. So `wall_hit_min_speed_mm_s` has to be tuned with a real recording, which is what this test is for.
- Hits are labelled by their time and the wall side; `match_window_s` (0.25 s) allows for labelling from a video by hand and for the filter, which sees the drop of the speed a frame or two after the bounce.

ASSUMPTIONs (#242):

- A clip has no commands in it. As in C-T3, the test sends `read_maze` after the first frames, so a recorded clip must start with the plate still and level for about 1 s, with the ball away from the exit marker.
- Until a game is recorded with the camera, the synthetic clip is the simulated game drawn as camera frames: the plate of `maze.json` with its markers, the ball (with the diameter of `maze.json`) where the camera sees it (its centre is half a diameter above the plate), and camera noise. The plate is still for `still_s`, then the game starts. Its hits are the impacts of the simulation. The clip is written to a temporary folder at each run; it is not in the repository. The few hits it misses are touches only just faster than 30 mm/s, which the filtered speed sees below 30 mm/s. The synthetic clip is drawn on, and played with, the plate of `vision/tests/synthetic_plate_config.json` (markers outside the maze, the exit in a corner cell); a recorded clip is played with the real plate of `vision/config/vision_config.json`.
- A hand-labelled hit: the ball reaches a wall and bounces back or stops at once. A ball rolling slowly along a wall, or resting against it, is no hit. The speed cannot be measured from the video, so very gentle touches are left out.

How the recording was made (its one-time writer, `main()` of `simulate_game.py`, was deleted with the C++ port, #307; the files stay): `random.Random(58)` drives the game of `_game_frames` for 60 s at 30 frames per second (10 physics steps per frame; a tilt of up to ±3° per axis, held 1.5-4 s; restitution 0.5; a ball slower than 10 mm/s towards a wall stops there). After the physics of each frame the same generator decides whether the ball is detected (`random() >= 0.02`) and draws the measured centre (`gauss(0, 0.5 mm)` for x, then y). The measurement goes through `BallFilter` with Vision's default `filter_noise` and `lost_timeout_ms`; `vision/ball` is published 20 ms after the frame and logged by the Recorder 2 ms later, with positions and speeds rounded to 3 decimals and `frame_age_ms` 20. The header has `game_id` `2026-11-30_10-00-00`, `start_time_s` 1796025600 and `mode` `glove`; the first line is the `vision/maze` of `maze.json` (`source` `file`). The hits file lists every impact of at least 30 mm/s.

The game and the synthetic clip also exist in C++ (`vision/cpp/tests/c_t6_simulation.cpp`): with Python's random numbers (`PythonRandom`) they give the same game and the same hits; only the camera noise of the clip differs.

### A recorded game

1. Record with the camera, from the repository root: `python -m vision --record <folder>`. Start with the plate still and level for about 1 s, then play by tilting the plate by hand for 1-2 minutes. A maze with inner walls is best, with hard hits, gentle touches and rolling along walls.
2. `video.avi` is not committed (`.gitignore`): share the clip folder on the team Drive, and copy it into this folder (or your `--input` folder) to run the test.
3. Watch `video.avi` frame by frame and write the hits file with the frame number and the wall side of each hit.
4. Add `{"clip": "<folder>", "hits": "<folder>_hits.json"}` to `games`.

### What can be edited

- `params.json`: other games, a wider or narrower `match_window_s`, other limits, other Vision variables, another seed or length of the synthetic clip.
- The hits file: add, remove or move labelled hits; the found share and the false hits follow.

## Broken version (end of the demo)

Set `"variables": {"wall_hit_min_speed_mm_s": 100}` in `params.json`, as if only hard hits counted: the gentler labelled hits are no longer found and "labelled hits found" FAILs (about 45 % of the 62 hits; the clip plays in real time, so the count can differ by one or two).
