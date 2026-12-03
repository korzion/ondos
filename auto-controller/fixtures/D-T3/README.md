# D-T3 Decision time

Requirement: D-R3

**Method:** Time from the later of ball and route to publish, 10 000 samples.

**Pass if:** 99th percentile < 5 ms.

```
mosquitto -c shared/bus/mosquitto.conf
python run_test.py D-T3
python run_test.py D-T3 --input <folder with your own params.json and maze file>
```

The AI mode needs the AI environment (`ai/requirements.txt`: PyTorch, Stable-Baselines3) and an MQTT broker.

## What is measured

The test runs the AutoControllerApp in its own process with the real Bus, and plays Vision, the platform bridge and GameManager on the broker: a game in progress (`game/state` playing, fresh `platform/state`, `vision/maze`, `plan/distance_map`, `max_tilt_deg`) and then one `vision/ball` and its `plan/route` after the other.

- **Arrival:** the time the app's Bus takes when the MQTT message comes in (`t_recv_s`, before JSON parsing and the schema check), for the later of the ball and the route with the same `ball_seq`.
- **Published:** the time the app's publish of the command (`ai/target_tilt` or `control/target_tilt`) returns.
- The decision time is the difference, in ms. The Bus work on the way in, the AI or PID decision, OutputShaper and the publish are in it; the time the message spends in the broker is not (D-R3 counts from the arrival).
- The next pair is sent only after the command of the last one, so a queue never adds to the time.

For every mode the test checks that every command came on the topic of that mode and that the 99th percentile is below `p99_limit_ms`. A sample without a command (none within 0.5 s) counts as slower than any limit. The test prints how many samples were answered, the median, the 99th percentile, the largest measured time, and which model the AI used.

## Inputs

`params.json`

| Field | Meaning |
| --- | --- |
| `samples_per_mode` | Samples that are counted, per mode (D-T3: 10 000) |
| `modes` | `ai` (AI Controller, `ai/target_tilt`) and/or `simple` (PID Controller, `control/target_tilt`) |
| `p99_limit_ms` | Pass limit of the 99th percentile (D-R3: 5 ms) |
| `warmup_samples` | Samples sent first and not counted: loading and the first calls of the model |
| `max_tilt_deg` | `max_tilt_deg` in `platform/variables_spec` |
| `model_version` | AI model in `ai/models/`; `null`: the newest one, or an untrained model of the same network when there is none |
| `maze_file` | Maze file (`maze_file.schema.json`): a name in this folder, or a path from the repository root such as `shared/mazes/demo.json` |
| `ball_speed_mm_s` | Speed of the ball along the shortest way from the start cell to the exit (it starts again at the end) |
| `seed` | Seed of the camera noise on the measured centre |

`maze.json`: an 8 x 8 maze of 25 mm cells, 2 mm walls and a 12.7 mm ball, the size of the real plate, with the exit in the near right cell.

**To see a FAIL:** copy this folder, set `p99_limit_ms` to `0.05`, and run with `--input <copy>`.

## Starting decisions (ASSUMPTION, listed in #71)

- The inference time of the AI depends on the size of its network, not on its weights. Until trained models are in `ai/models/`, an untrained PPO model of the same network is used; the output names it.
- Vision sends the ball first, but D-R3 counts from the later of the two: every second sample sends the route first.
- The first `warmup_samples` are not counted.
- The 99th percentile is the nearest rank (no interpolation), so it is a time that was really measured.
- D-R3 does not say what a sample without a command counts as. Such a sample counts as slower than any limit: more than 1 % of them fail the p99, and a rare one does not. For example, when the computer pauses the process for about 100 ms, `platform/state` gets older than 100 ms and the app rightly sends nothing (`stale_platform`).

## Run time

About 2 ms per sample when the broker sends each message at once, so about a minute for both modes.

On Linux (also WSL) a broker without `set_tcp_nodelay true` holds `plan/route` back for about 40 ms (Nagle's algorithm with the app's delayed ACK), so the test takes about 15 minutes. The decision time is not changed by this, because it is counted from the arrival. Native Windows does not show it. The broker setting is being added to `shared/bus/mosquitto.conf` (see #71).

The test's stand-ins (vision, bridge, game_manager) send every message at once (TCP_NODELAY on their sockets). Otherwise on Linux `platform/state` can arrive after the pair it was sent for, and the app refuses the pair as `stale_platform`. This is temporary, until the shared Bus does it for every program.
