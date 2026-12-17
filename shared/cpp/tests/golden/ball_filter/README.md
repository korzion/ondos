# Golden data of the BallFilter comparison test

Used by `ball_filter_comparison_test.cpp` (issue #261). The data was made once with the old code and is kept here with the way it was made (PORTING.md, section 12: a generator that only produced data once is deleted, its data stays).

## `python_ball_filter_golden.json`

What the old Python filter (`shared.ball_filter.BallFilter`) answers, made on commit `af36e76`. One sequence per line.

| Field | What it holds |
| --- | --- |
| `sequences[].filter_noise`, `lost_timeout_ms` | The settings the filter is made with |
| `sequences[].steps[]` | In order: `update` with `t_s` and `measured_mm` (`[x, y]`, or `null` for a frame without a detection), `reset`, `set_filter_noise` and `set_lost_timeout_ms` with `value` |
| `steps[].estimate` | For an `update`, the answer of the Python filter: `[x_mm, y_mm, vx_mm_s, vy_mm_s, is_visible, is_predicted]` |

25 sequences with 961 frames:

- 23 written by hand, at 30 frames per second unless the name says otherwise: a ball never seen, at rest, in steady motion on one and on both axes; filter noise 0.05, 1 and 8; gaps of 1, 2, 4, 12 and 14 frames (predicted, held, lost, seen again); a timeout shorter than the prediction time; a timeout reached exactly at 60 frames per second; a Unix clock (1.8e9 s); the same timestamp twice; an earlier timestamp with and without a detection; the timeout raised after the loss and lowered while the ball is held; the filter noise changed while tracking; a reset while tracking; an 8 s stall; irregular frame times.
- 2 random ones (`random.Random(1)` and `random.Random(2)`, 240 frames each): a ball whose velocity changes by up to 60 mm/s per frame on each axis, measured with 0.8 mm noise; frame periods drawn from 1/30, 1/60, 0.05 and 0.02 s; with a chance of 8% a gap of 1 to 25 frames starts; the filter noise, the timeout and a reset change the filter after one third, one half and two thirds of the frames. The second one runs on a Unix clock with filter noise 0.4 and a timeout of 220 ms.

The C++ filter must give the same flags and the same numbers within 1e-9 (mm and mm/s). Python computes `dt ** 2` and `dt ** 3` with `pow`, C++ with products, so the last bits can differ; the largest difference seen is 3.6e-12, in the random sequences. The hand-written sequences match bit for bit.

Not in the golden data, on purpose: inputs that Python refuses (a non-finite number, a setting that is not positive). The unit tests check that the C++ filter refuses them and stays unchanged. Half a measurement (only x or only y) and a setting of another type cannot be written in C++.
