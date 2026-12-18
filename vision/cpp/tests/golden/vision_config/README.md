# Golden data of load_vision_config

Used by `tests/vision_config_comparison_test.cpp` (issue #300). Made once with the Python `load_vision_config` (`vision/vision_config.py`) and kept with the way it was made (PORTING.md, section 17, Cut list, item 2: a generator that only produced data once is deleted, its data stays).

`python_config_golden.json` has 121 cases, one on each line. 100 of them are refused by Python. Each case gives the input in one of three ways:

- `file`: a whole configuration file;
- `text`: the text of a file that is not a JSON object;
- `missing`: no file at all.

It also has:

- `error_names`: what the error must name (a field, `unique`, `not valid JSON`, ...), written by the generator;
- `python`: what Python loaded (`config`) or the text of its `ConfigError` (`error`, with the file path shown as `<file>`).

The cases are:

- the real plate (`vision/config/vision_config.json`) and the synthetic plate (`vision/tests/synthetic_plate_config.json`) as they were on 18 Dec 2026, with their `$comment`;
- changes of the real plate:
  - each field missing;
  - an unknown field;
  - `$comment` inside the grid and a marker;
  - every number field zero, negative, whole, tiny, and of each wrong type (text, `true`, `null`, list, object);
  - every whole-number field as 2.5 and as 2.0;
  - the marker list too short, too long, not a list, with a marker that is not an object, with duplicate IDs, other IDs, a missing ID or an extra field;
  - every grid field wrong;
  - two wrong fields, where the first is named;
- a file that is not JSON, an empty file, a top-level list, and a missing file.

How it was made: a Python script (Python 3.11, from the repository root) wrote each case to a temporary file, called `load_vision_config` on it and wrote the cases with `json.dumps`.

## What is compared

- **A loaded case:** every value must be equal, with no tolerance (both read the same decimal text into a double).
- **A refused case:** both must refuse it, and both error texts must contain `error_names`. The texts are not compared word for word: Python writes values with `repr` (`-1.0`, `'12'`, `None`) and C++ as JSON (`-1`, `"12"`, `null`).

## Known difference

A file with `NaN` or `Infinity` is not compared. Python's `json` reads them, and `load_vision_config` then accepts `NaN` as a positive number. nlohmann/json refuses the file as not valid JSON, which is the better answer.
