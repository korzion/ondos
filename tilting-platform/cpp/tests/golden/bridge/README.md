# Golden data of the platform bridge comparison test

`python_bridge_golden.json` holds named scenarios (a start, game states, commands, variable changes, serial packets,
a lost port, waits) and what the real Python bridge (`tilting-platform/bridge/platform_bridge.py`) did with every step.
It is read by `tests/comparison/comparison_test.cpp` (issue #290).

| Part | What it holds |
| --- | --- |
| `scenarios[].name` | The name of the scenario, from the function `scenario_<name>` of `make_golden.py`. |
| `scenarios[].steps[].in` | One input: `start`, `bus` (a message with its topic, writer and age), `serial` (bytes from the board as hex), `port_lost`, `port_can_open` or `wait`. |
| `scenarios[].steps[].out` | What the bridge did because of that step: `serial` (the bytes written to the port, as hex) and `bus` (the messages published, as topic and fields without the envelope). |

The Python bridge runs with a fake port, a fake bus and a fixed clock, so the file is the same on every run.

## How to write it again

After a wanted change of the Python bridge, from the repository root:

```
python tilting-platform/cpp/tests/comparison/make_golden.py
```

The generator stays in the repository, next to the test, because the Python bridge is still in use and may change.

## What is not compared

- An `e_stop` written to an open port that then fails without a report: Python trusts the write, C++ sends it again.
  The scenarios that lose a port after an `e_stop` have a `PlatformState` with `is_e_stop` = true at least 250 ms after it.
- `"step": null` in a variable of `variables_spec`: Python writes it for a switch, C++ leaves `step` out (both are
  allowed, IF-07). The null steps are removed from the file.
- The envelope of the messages (`timestamp_s`, `seq`, `version`, `writer`) and the replies on `sys/reply/bridge`, which
  the Python bridge does not send.
