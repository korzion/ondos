# E-T12 Heartbeat

Requirement: E-R9

**Method:** Log game/state for 10 minutes.

**Pass if:** 10 Hz, no gap above 200 ms.

## Inputs

`params.json`:

| Key | Meaning |
| --- | --- |
| `duration_s` | How long game/state is logged (600 s = 10 minutes, E-R9). |
| `world_rate_hz` | Rate of vision/ball, platform/state and glove/state from the stand-in world. |
| `settle_s` | How long the test waits after subscribing before the log starts. |
| `state_timeout_s` | How long the test waits for ready and playing. |
| `mode` | The mode of the game. |

The pass values (10 Hz, 200 ms) come from E-R9 and are not in the file. "10 Hz" has no tolerance in the design
document; the test accepts 10 ± 0.5 Hz (ASSUMPTION (#99)).

### What can be edited

The values in `params.json`, for example a shorter `duration_s`. Another folder can be given with `--input DIR`;
`demo/` is the short run for Dec 4.

## How the test runs

The test starts GameManager itself and stands in for the other programs with `GameWorld`
(`control-station/fixtures/game_world.py`), as in E-T10, E-T11 and E-T13:

1. A new game in ready (E-stop, clear_e_stop, set the mode), then `start`. The world keeps sending the ball, the
   platform and the glove, so GameManager stays in playing under a normal load.
2. Log every game/state for `duration_s`: the time it arrived and its `timestamp_s`. The log is written to the temp
   folder (`ondos-E-T12-game_state.csv`) and its path is printed.
3. Check:
   - the game stays in playing, so every message in the log is a heartbeat;
   - the rate is 10 ± 0.5 Hz;
   - no gap above 200 ms between arrivals, counting from the start and to the end of the log, as a reader sees it;
   - no gap above 200 ms between the `timestamp_s` values, as GameManager sent them.

The whole run takes about 10.5 min.

```
python run_test.py E-T12
python run_test.py E-T12 --input fixtures/E-T12/demo
```

A broker must run on 127.0.0.1:1883. The test starts the C++ GameManager, so build it first:
[Build the C++ part](../../README.md#build-and-test-the-c-part).

Keep the laptop plugged in and awake for the 10 minutes: if Windows goes to sleep (Modern Standby), GameManager
stops sending, the log has a long gap and the game pauses, so the test shows FAIL. This is not a GameManager
fault.

## Showing a FAIL

In `cpp/game_manager/game_limits.h`, change `kHeartbeatPeriod{100}` to `kHeartbeatPeriod{250}` and build again.
GameManager then sends game/state at 4 Hz: the rate and both gap checks show FAIL. Change it back afterwards.
