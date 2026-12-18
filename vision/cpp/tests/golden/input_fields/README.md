# Golden data of the input checks

Used by `tests/input_fields_comparison_test.cpp` (issue #298). Made once with the old Python code and kept with the way it was made (PORTING.md, section 17, Cut list, item 2: a generator that only produced data once is deleted, its data stays).

## `python_input_fields_golden.json`

What `vision/tests/input_fields.py` gave, on the commit this file was added in.

| Part | What it holds |
| --- | --- |
| `cases` | 352 calls: each of the 31 values below as the field `v`, under each of the 11 checks (`whole_number` with minimum 1 and -5; `number` without a minimum and with 0, 0.25 and 1e-06; `numbers` with count 2 and 3; `number_range`; `whole_numbers` with count 2 from 0, and from 0 to 255), plus each check on a missing field. A case holds the returned `value` or the `error` text. |
| `reprs` | Python's `repr()` of each value. |
| `is_number` | `is_number()` of each value. |

The values: whole numbers (7, 0, -3), floats (7.0, 7.9, -0.5, 1e-05, 0.0001, 123456789012345.0, 1e+16, 2.5e-07, -0.0, 100.0), true, false, null, texts (`'7'`, one with an apostrophe, one with double quotes, one with a tab, a backslash and a line break, one with Turkish letters), lists (empty, numbers, mixed, with true, of 3, ranges in and out of order and of 0–255) and one object.

How it was made: a Python script called each function of `vision.tests.input_fields` with `{"v": value}` and the arguments above, caught `InputError` (and `KeyError` for the missing field), and wrote the results with `json.dumps(..., indent=1, ensure_ascii=False)`.

## Known differences, on purpose

- **Object keys:** `nlohmann::json` keeps the keys of an object sorted, Python keeps the file's order. For the one object value, the case also holds the repr in file order and sorted (`repr_in_file_order`, `repr_sorted`); the test expects the sorted one, and `reprs` holds the sorted repr.
- **A missing field** is a `KeyError` in Python and an `InputError` in C++, with the same text (`'missing'`). Fields that are not an object are refused the same way in C++; Python gives a `TypeError` there.
- **Whole numbers that do not fit an `int`** are refused in C++ with the usual text, by `whole_number` and `whole_numbers` alike; Python's `int` has no limit.
