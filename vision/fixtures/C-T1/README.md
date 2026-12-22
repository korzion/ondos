# C-T1 Position accuracy

Requirement: C-R1

**Method:** Ball in a small ring on a sheet printed with the markers and crosshairs at 9 known positions; plate flat and on a 10° wedge.

**Pass if:** Error ≤ 3 mm at ≥ 20 Hz (edit_state = hand_present while a hand places the ball is expected).

```
python run_test.py C-T1
python run_test.py C-T1 --input <folder with your own params.json and sheet.json>
```

The clips play in real time: the default input takes under a minute (two clips of 11.7 s each, plus the time to write them).

The C++ version has the same test, with the same inputs and checks (`vision/cpp/run_test/c_t1.cpp`):

```
build/<preset>/vision/cpp/run_test C-T1
build/<preset>/vision/cpp/run_test C-T1 --input <folder with your own params.json and sheet.json>
```

Use a Release build: the test measures the speed of the processing. `ctest` runs it in the builds without sanitizers. In C++ the errors of the default input are a few hundredths of a mm larger than the ones named below (0.11 mm flat, 1.26 mm on the wedge), because the clip is written with OpenCV's own MJPEG code (`clip_format.h`) and has other noise. An unreadable arrival time in a recorded clip fails `the clip can be opened` in C++, which reads all times first.

## Inputs

`params.json`

| Field | Meaning |
| --- | --- |
| `max_error_mm` | Largest allowed position error at every known position (> 0). |
| `min_rate_hz` | Smallest allowed number of ball samples per second at every known position (> 0). |
| `ball_diameter_mm` | Diameter of the ball (> 0). It is given to `BallTracker` and to the simulation. |
| `variables` | Vision control variables to change from their defaults for this test, for example `{"ball_s_min": 150}`; `{}` uses the defaults of `vision/config/variables.json`. A name or value that Vision does not accept makes the test FAIL. `ball_diameter_mm` is not allowed here: use the field above. |
| `runs` | The runs, in order. The first run must be the flat plate (see the ASSUMPTIONs). Each run covers every position of `sheet.json` exactly once. Each run has one of the two forms below. |

A run is one clip with its known ball positions, in one of two forms:

- Simulated: `{"name": ..., "simulation": {...}}`. The test writes a clip to a temporary folder with `simulate_clips.py` and gets the placements from it.
- Recorded: `{"name": ..., "clip": "<folder>", "placements": [{"position": "centre", "first_frame": 40, "last_frame": 90}, ...]}`. `clip` is a folder with `video.avi` and `arrival_times.csv` (a name in the input folder, a path from the repository root, or an absolute path). A placement says in which frames (first and last included, counted from 0 as `frame_index` in `arrival_times.csv`) the ball rests at the sheet position of that name. Clips are large and stay out of the repository.

Fields of `simulation` (all are needed):

| Field | Meaning |
| --- | --- |
| `tilt_x_deg` | Tilt of the plate about the x axis. Positive lifts the far (+y) edge. |
| `tilt_y_deg` | Tilt of the plate about the y axis. Positive lifts the left (-x) edge. |
| `camera_height_mm` | Height of the camera above the flat plate. |
| `camera_x_mm`, `camera_y_mm` | Place of the camera in the board frame; 0, 0 is above the page centre. |
| `horizontal_fov_deg` | Horizontal field of view of the camera (0 to 180, not included). |
| `frame_width_px`, `frame_height_px` | Frame size. |
| `fps_hz` | Frames per second of the clip. |
| `seconds_per_position` | How long the ball rests at each position. |
| `seconds_between_positions` | How long the ball is absent between two positions (a hand carries it). |
| `placement_error_mm` | The ball is put this far from the cross in +x. 0 is exact. |
| `noise_sigma` | Noise on every pixel value. |
| `seed` | Seed of the noise, 0 … 4294967295; the same seed gives the same clip (in C++ on any machine: Python's `random.gauss` on `random.Random(seed)`). |

`sheet.json`: the printed sheet.

| Field | Meaning |
| --- | --- |
| `page_width_mm`, `page_height_mm` | Page size (A4: 210 x 297). |
| `marker_dictionary`, `marker_size_mm` | ArUco dictionary and side of the 4 markers. |
| `markers` | The 4 markers: `id`, `centre_x_mm`, `centre_y_mm`. |
| `crosshair_arm_mm`, `ring_diameter_mm` | Drawing only: arm of the crosshairs and the ring around them. |
| `positions` | The known ball positions: `name`, `x_mm`, `y_mm`. At least 9, each name once. These are the expected values of the test. |

The board frame has its origin at the page centre, +x to the right and +y to the far edge. The test builds the plate of Vision's `BoardCalibrator` from the page size and the markers of `sheet.json`; `vision/config/vision_config.json` is not changed.

The markers and the positions give both the drawing and the expected value. A simulated run is drawn from them, so changing them in a simulation does not make the test FAIL: the drawing changes too. For a recorded clip, `sheet.json` must describe the sheet that was printed.

- `make_sheet.py` draws the sheet: `python vision/fixtures/C-T1/make_sheet.py` (from the repository root) writes `sheet_a4.png` again. The C++ version writes the same file: `build/<preset>/vision/cpp/vision_make_sheet [--sheet PATH] [--out PATH] [--dpi N]` (`vision/cpp/tests/c_t1_sheet.cpp`).
- `sheet_a4.png`: the sheet to print on A4 at 100 % scale (300 dpi, with a 100 mm line to check the scale).
- `simulate_clips.py` writes the simulated clips to a folder: `python vision/fixtures/C-T1/simulate_clips.py OUT_DIR` (from the repository root) gives `run_1`, `run_2`, ... and prints the frames of every position, ready for `placements`. Its C++ version (`vision/cpp/tests/c_t1_simulation.cpp`) draws the same frames for the C++ test; its noise is Python's `random.Random(seed).gauss`, not numpy's, so it is the same on Windows and Linux.

## What the test does

The test reads `params.json` and `sheet.json`. It applies `variables` and reads every value back, so a variable that Vision ignores makes it FAIL. One `BoardCalibrator` and one `BallTracker` serve all runs. For each run it gets the clip and the placements, plays the clip in real time and gives every frame to `BoardCalibrator` and then to `BallTracker`. Before the first frame of the first run it runs `calibrate_camera`. For every frame it records the time of the sample, the markers seen and the ball state. Then it makes four checks per run (the first one only for the first run). If the run cannot be read, opened or played, it makes one failed check instead (`the run can be read`, `the clip can be opened`, `the clip can be played`); an unreadable arrival time such as `nan` is a FAIL of the last kind, not a crash.

- `calibrate_camera on the first frame`: the 4 markers are seen on the first frame.
- `the 4 markers are seen while the ball rests`: all 4 markers are seen in every frame of every placement.
- `position error at the 9 positions`: at every position, the largest distance between the reported ball position (`x_mm`, `y_mm`, as published on `vision/ball`) and the known position of `sheet.json`, over the samples with the ball visible and not predicted, is at most `max_error_mm`. A position where the ball was never seen FAILs (`not seen`).
- `ball samples per second`: at every position, the number of samples with the ball visible and not predicted, minus one, divided by the time from the first to the last frame of the placement, is at least `min_rate_hz`. Frames in which the ball is lost count in the time, so they lower the rate.

The expected position is the known position of the sheet; the test computes the error and the rate itself. The simulated camera is a small pinhole model that does not use `BoardCalibrator` or `BallTracker`, so the code is not graded with itself. No camera, broker or other module is needed.

ASSUMPTIONs (#53):

- The design document does not say how a clip is given or how the known positions are told. A run is a clip folder and a list of placements (frame ranges). While no clip is recorded, a run is simulated. C-R1 asks for the position "live and in recorded video": the live measurement is made by recording the camera and giving the clip to the test; the test does not open the camera itself.
- The position compared is the filtered `x_mm`, `y_mm` that Vision publishes on `vision/ball`; the error of a position is the largest error of its samples.
- The rate is measured from the moments at which the test takes the samples, from the first to the last frame of a placement. The clip plays in real time, so the rate drops when the processing is slower than the frames, and lost frames lower it.
- `calibrate_camera` runs on the first frame of the first run, so the first run must be the flat plate. A simulated first run with a tilt FAILs; for a recorded clip the test cannot tell.
- `edit_state` is not looked at: a hand placing the ball makes it `hand_present`, which C-T1 expects. Only the frames in which the ball rests count.
- The test does not start `VisionNode` or a broker. It gives the frames to `BoardCalibrator` and `BallTracker` in the order of `VisionNode._process_frame`.
- The sheet is A4 and carries its own marker layout: the edge of the plate has no place for markers here, and the starting values of `vision/config/vision_config.json` (300 mm layout) do not fit on A4.
- The 9 positions are a 3 x 3 grid with 50 mm spacing around the page centre (+-50 mm).

**Limit of the simulation:** no clip has been recorded on the real plate and camera yet. The simulation tests only the geometry and the code path; it has no lens distortion, no uneven light and no motion blur, and the ball is a disc of one colour. The simulated plate tilts about the page centre; a real wedge lifts one edge, so the plate also moves. When a real clip is added to `runs`, or takes the place of the simulation, the test stays the same.

**Known limit:** the parallax correction of `BallTracker` assumes that the plate is flat and the camera is above the plate centre (`ball_tracker.py`, ASSUMPTION #47). On the wedge an error of about the ball radius times tan(tilt) remains: for the 12.7 mm ball at 10 degrees that is about 1.1 mm. With the default input the largest error is 0.06 mm on the flat plate and 1.20 mm on the wedge, both under the 3 mm limit.

`BoardCalibrator` takes the camera height from a nominal 60 degree field of view (`NOMINAL_HORIZONTAL_FOV_DEG`), and the default simulation uses the same 60 degrees. With another lens the correction is slightly off: at 50 degrees the largest error is 0.37 mm flat and 1.43 mm on the wedge, at 90 degrees 0.60 mm and 1.78 mm. With the camera 30 mm and 20 mm off the page centre it is 0.83 mm and 1.89 mm. All of these are under 3 mm (12.7 mm ball, camera at 300 mm).

### Measuring on the real plate

Run the commands from the repository root.

1. Print `sheet_a4.png` on A4 at 100 % scale and check the 100 mm line with a ruler.
2. Put the sheet on the plate, with the camera above the centre of the sheet.
3. Start the broker (`mosquitto -c shared/bus/mosquitto.conf`) and record with `python -m vision --record <DIR>`: first the empty sheet (the first frame is for calibration), then the ball in its ring on the 9 crosses in turn. Record the wedge as a separate clip. `python -m vision` is not calibrated with the markers of this sheet (it uses its own configuration), but the recording does not depend on that.
4. Write the frames in which the ball rests at each cross (`frame_index` in `arrival_times.csv`) into `placements`: one placement for each position, all 9 of them.
5. Add the runs to `runs`, with the flat one first. Share the videos on Drive; they stay out of the repository.

### What can be edited

- `params.json`: the limits, the Vision variables, the `simulation` fields (tilt, camera height and place, noise, times), or your own clips.
- `sheet.json`: the positions (the expected value and the drawing change together).

**To see a FAIL:** copy `params.json` and `sheet.json` to a new folder (the test always loads its scripts from the repository), set `"placement_error_mm": 5.0` in the second run of `params.json` (the ball is put 5 mm away from every cross), and run with `--input <copy>`: "10 degree wedge: position error at the 9 positions" FAILs with a worst error of 5.19 mm. Or set `"tilt_x_deg": 30.0` in the second run: the same check FAILs at 3.96 mm.
