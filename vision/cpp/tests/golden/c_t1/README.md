# Golden data of the C-T1 generators

Used by `tests/c_t1_generators_comparison_test.cpp` (issue #307). Made once with `vision/fixtures/C-T1/make_sheet.py` and `simulate_clips.py` and kept with the way it was made (PORTING.md, section 17, Cut list, item 2: a generator that only produced data once is deleted, its data stays).

The printed sheet itself is `vision/fixtures/C-T1/sheet_a4.png` (written by `make_sheet.py` at 300 dpi): the test draws it in C++ and compares the pixels and the pHYs chunk.

## Files

| File | Made by Python with |
| --- | --- |
| `sheet-4px.png` | `sheet_image(sheet.json, 4 px/mm)`: the texture of the simulated clips |
| `edited_sheet.json`, `edited-sheet-2.5px.png` | an edited sheet (250 × 200 mm page, `DICT_5X5_100`, markers 10–13, three positions with other names and sizes) and `sheet_image` of it at 2.5 px/mm |
| `flat-background.png`, `wedge-background.png`, `off-axis-background.png` | `background_frame` of the two runs of `params.json` and of an off-axis run (camera at (15, -10) mm, tilt -3.5° / 6°, 70° field of view, 800 × 600, 25 fps, 0.5 s per position, no gap, placement error 1.5 mm, seed 7) |
| `flat-ball-centre.png`, `wedge-ball-back-left.png`, `off-axis-ball-front-right.png` | the frame of that run at the first frame of that position: the background with `draw_ball`, through `add_noise` with sigma 0 |
| `bad-*.json` | sheets that `load_sheet` refuses |
| `python_c_t1_golden.json` | the numbers, see below |

`python_c_t1_golden.json` has:
- `sheets`: for each sheet image, the sheet, the scale and `board_to_pixel` of three board points;
- `phys` and `tiny_png`: `with_resolution` of a tiny PNG at 300, 150 and 72.5 dpi;
- `simulations`: for each run its fields, `tilt_matrix`, `focal_length_px`, `project_point` of three points, `placements`, and which frames are saved;
- `ball_colour_bgr`;
- `simulation_errors`: `check_simulation` on ten broken runs, with the type (`KeyError` or `ValueError`) and text of the error;
- `sheet_errors`: the text of the `ValueError` of `load_sheet` for each `bad-*.json` (the path as `<PATH>`).

How it was made: a Python script (OpenCV 4.14.0 from pip, the version of `vcpkg.json`) called the functions above, wrote the images with `cv2.imwrite` and the numbers with `json.dumps(..., indent=1)`. The frames were drawn without noise: the noise of the C++ clips is Python's `random.Random(seed).gauss`, not numpy's, and differs on purpose.

## Tolerance

Both sides draw with the same OpenCV functions on the same numbers; numpy and OpenCV multiply the 3 × 3 matrices in their own order, so the numbers may differ in the last bits (the test allows 1e-9) and an anti-aliased edge may end one level apart (images: 1 level in at most 0.1 % of the values). Locally the images were the same pixel for pixel, and `vision_make_sheet` wrote `sheet_a4.png` byte for byte.
