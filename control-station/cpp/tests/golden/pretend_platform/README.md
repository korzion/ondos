# Golden data of the PretendPlatform comparison test

`python_golden.json` holds what the real Python `PretendPlatform` (`control-station/fixtures/pretend_platform.py`)
publishes for one scripted run.

| Key | What it holds |
| --- | --- |
| `rate_hz` | The publish rate (50 Hz). |
| `msg` | The `platform/state` given to the class, with a non-default value in every field and `is_e_stop` = true, which the class must ignore. |
| `steps` | What happens, in order: `action` is `none`, `confirm` (with `writer`, `bridge` or `replay`) or `release`, then `ticks` messages are published. |
| `messages` | Everything Python published on `platform/state`, in order, with the envelope. A replayed copy follows its live message. |

## How it was made

The generator was run once and is not kept in the repository. It built the real Python class, did not start it and
did not connect a broker. It recorded what the class's `Bus` handed to `publish_raw` (after the validation of the
message against its schema) and ran the publish loop in the main thread, with the stop event replaced by a small
object that sleeps one period, performs the next step and ends the loop after the last tick. Nothing in the Python
files was changed.

## What is compared

`pretend_platform_comparison_test.cpp` runs the same steps against the C++ class and compares the whole list:

- the number and the order of the messages;
- every field except `timestamp_s` exactly: topic fields, `seq`, `version` and `writer`;
- for `timestamp_s`: a message has the same value as the one before it exactly when the Python message had (the
  replayed copy of a live message).

The values of `timestamp_s` are not compared: Python used the laptop clock, the C++ test uses a virtual clock.
