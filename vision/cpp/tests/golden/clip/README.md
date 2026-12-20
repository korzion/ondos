# Golden data of the clip files

Used by `tests/clip_comparison_test.cpp` (issue #299). Made once with the Python `ClipWriter` (`vision/clip_writer.py`) and `write_clip` (`vision/tests/clip_helpers.py`), and kept with the way it was made (PORTING.md, section 17, Cut list, item 2: a generator that only produced data once is deleted, its data stays).

## Files

| File | Made by Python with |
| --- | --- |
| `python_clip/video.avi`, `python_clip/arrival_times.csv` | `ClipWriter(dir, 30.0)`, 6 frames of 64 × 48 px written at 1700000000.0 s and then the gaps 0.010, 0.020, 0.010, 0.030, 0.010 s (those of `vision/tests/test_clip_playback.py`). Python's OpenCV writes the MJPG video through FFmpeg; the C++ OpenCV reads it with its own AVI reader, as it will read the clips recorded with `python -m vision --record`. |
| `python_frame_<n>.png` | The frames that `cv2.VideoCapture` read back from that video (what Python's `ClipReader` gives). |
| `rounding_arrival_times.csv` | `ClipWriter(dir, 30.0)` with 10 frames at the times listed in `clip_comparison_test.cpp` (6-decimal rounding). |
| `write_clip_30hz_arrival_times.csv`, `write_clip_29.97hz_arrival_times.csv` | `write_clip(dir, 7 frames, fps_hz)` without arrival times: every 1 / fps_hz from 0. |
| `python_jittered_arrival_times.json` | `jittered_arrival_times_s(frame_count, fps_hz, jitter_ms, random.Random(seed))` for 7 cases: seed 0 (60 frames, 30 Hz, 2 ms, as C-T5), seed 61 (300 frames, 30 Hz, 2 ms, as C-T9), seed 7 (50 frames, 60 Hz, 20 ms) and seed 5 (40 frames, 30 Hz, 50 ms), where the jitter is larger than a frame gap and the order must be kept, seed 3 (10 frames, 29.97 Hz, no jitter), seed 4294967295 (the largest seed, 5 frames) and seed 11 (1 frame). Written with `json.dumps(..., indent=1)`; the test compares the times exactly. |

Frame `n` of the clip is a smooth gradient that never wraps past 255, with the same formula in the test (`test_frame`): blue `2x + 10n`, green `3y + 10n`, red `x + y + 20n`.

The arrival-times files end every row with CRLF, as Python's `csv` module writes them; `.gitattributes` keeps them unconverted on checkout.

How it was made: a Python script (OpenCV 4.14.0 from pip, the version of `vcpkg.json`) wrote the clip and the arrival-times files with the classes above and the frames with `cv2.imwrite`.

## Tolerance

The arrival-times files, the times read back and the jittered times must match exactly. The frames are JPEG-compressed: FFmpeg's decoder in Python and libjpeg in the C++ OpenCV round differently. Decoding the same JPEG data of this clip with libjpeg (`cv2.imdecode`) gave at most 5 and on average about 1.0 grey level of difference from `python_frame_<n>.png`; the test allows at most 8 and on average 2.
