# D · Auto Controller

Team: `@korzion/auto-controller` · Design: *Ondos Module Design*, Part II-D

| | |
| --- | --- |
| Members | İbrahim, Süleyman, Talha, Enis Talha, Yağmur |
| Runs on | Runtime on the station laptop; Learning offline |
| Languages | Python 3.11 (being ported to C++; the learning step stays Python) |
| Interfaces | Owns IF-06 and IF-08. Uses IF-04, IF-02, IF-05, IF-07, IF-09. |

## Runtime (C++)

The station runs the C++ `auto_controller` binary (`shared/cpp/launcher/station.json`: `"auto_controller": {"mode": "cpp"}`). `auto_controller_app.py` and its tests stay temporarily as a fallback for `"mode": "python"` until `INT-01` and `INT-06` pass on the platform; `pid_controller.py` and the Python files under `ai/` also stay while Python training and tests still import them.

Build, run, and test from the repository root:

```
cmake --preset <preset>
cmake --build build/<preset> --target auto_controller auto_controller_run_test
build/<preset>/auto-controller/cpp/auto_controller --host 127.0.0.1 --port 1883
build/<preset>/auto-controller/cpp/auto_controller_run_test D-T3
python auto-controller/run_test.py D-T4
```

## Port to C++

- The C++ runtime (AutoControllerApp, PIDController, OutputShaper, ObservationBuilder, AIController) and the training environment go in `auto-controller/cpp/`. The learning step (BC, PPO) is there too, as `train_models` ([ai/README.md](ai/README.md), Training in C++); the Python one stays until PORTING.md, section 7, is decided again.
- Plan, owners and status: row D in [PORTING.md, section 13](../docs/porting/PORTING.md#13-modules).
- D-T4 runs unchanged against the C++ runtime. D-T1, D-T2, D-T3, D-T5, D-T6 and D-T7 import Python classes and are rewritten in C++. The runner imports `pid_controller` and `ai.recording_reader` at the top; the switch removes these imports.
- What the module keeps, ports or deletes is listed in its first port issue.

## Parts (from the design document)

- Runtime (AI and PID): AutoControllerApp, PIDController, OutputShaper — outside `ai/`
- `ai/`: everything that is only about the AI — AIController, ObservationBuilder (`ai/common/`), TrainEnv, RecordingReader, BCTrainer, PPOTrainer, Evaluator, models (`ai/models/`), `ai/requirements.txt`

Uses `shared/mazes/` (same route function as Vision) and recordings from `shared/samples/`.

The internal folder layout of this module is decided by the module team.

## When the ball rests

On the real plate a resting ball needs 2 to 3 deg before it rolls, and a part of a command is lost in the play of the plate. In AI mode the C++ Auto Controller therefore tilts the plate further while the ball rests away from its target (`RestingBallPush`): after 0.12 s the command grows by 12 deg/s in its own direction, up to `max_tilt_deg` times `tilt_scale_pct`, and the first sample of a rolling ball gets the command of the model again. The PID Controller does not need it, its integral does the same.

It is on without an option. To compare, start the C++ program by hand with `auto_controller --no-resting-ball-push`. The numbers are starting values at the top of `cpp/src/resting_ball_push.cpp`, chosen in simulation and not yet tested on the platform.

## When the ball gets stuck

On the real plate the ball can get stuck on the surface. With this option the C++ Auto Controller shakes the plate from corner to corner when the ball has not moved for 2 s and is not at its target (`StuckBallRescue`), in AI and in PID mode:

```
auto_controller --rescue-stuck-ball
```

It is off without the option, and every shake is reported on the console. The Python Auto Controller does not have it, and the launcher passes no options: to try it, set `auto_controller` to `off` in the launcher's config ([shared/cpp/launcher/README.md](../shared/cpp/launcher/README.md)) and start the C++ program by hand. The times, distances and frequencies are starting values at the top of `cpp/src/stuck_ball_rescue.cpp`. They were chosen in TrainEnv with dents added to the plate and are not yet tested on the platform.

## Watching the answers during the demo

`mosquitto_sub` is hard to follow in the demo: every ball sample gets its own command and ai/status comes 10 times a second. `tools/command_narrator.py` pairs each ball sample with its command through `ball_seq` instead and sums up the samples that were answered, or not answered, in one line, with the reason from ai/status when there is no command:

```
python auto-controller/tools/command_narrator.py           # from the repository root, venv active, broker running
python auto-controller/tools/command_narrator.py --each    # one line for every ball sample, e.g. while D-T4 runs in another terminal
```

It only listens and publishes nothing. Its unit tests: `python -m pytest auto-controller/tools -q`.

## Tests and Dec 4 demo

Every test has its inputs in `fixtures/<TEST-ID>/` (input files + a README saying what can be edited) and runs with

```
python run_test.py <TEST-ID>
```

which prints PASS or FAIL for every check. The test computes the expected result itself and never needs another module.

| Test | Requirement | Fixtures |
| --- | --- | --- |
| D-T1 AI in training environment | D-R1 | [fixtures/D-T1](fixtures/D-T1/) |
| D-T2 AI vs PID | D-R2 | [fixtures/D-T2](fixtures/D-T2/) |
| D-T3 Decision time | D-R3 | [fixtures/D-T3](fixtures/D-T3/) |
| D-T4 Only valid commands | D-R4 | [fixtures/D-T4](fixtures/D-T4/) |
| D-T5 PID output | D-R5 | [fixtures/D-T5](fixtures/D-T5/) |
| D-T6 Training rows | D-R6 | [fixtures/D-T6](fixtures/D-T6/) |
| D-T7 Signs | D-R7 | [fixtures/D-T7](fixtures/D-T7/) |

D-T3 and D-T4 need an MQTT broker; D-T3 (AI mode) and D-T7 need the AI environment (`ai/requirements.txt`).

### Demo windows

Two windows for the demo, in `tools/`. They are demo tools, not parts of D.5, and need `pip install opencv-python` (as Vision) besides the packages above. From the repository root, with the venv active:

```
python auto-controller/tools/command_view.py   # broker running; then python auto-controller/run_test.py D-T4
python auto-controller/tools/sim_view.py       # no broker; needs ai/requirements.txt
```

- `command_view.py` only listens to the bus. It draws the maze, the ball, the route and the answer of the Auto Controller (a tilt arrow, or a red cross with the reason from `ai/status`), and next to it the cases of the D-T4 input: what each case tries (from `fixtures/D-T4/README.md`), what `expected.json` expects, what came, OK or FAIL by the rule of the test. `c` clears the table; a second run clears it by itself. The PASS and FAIL lines of `run_test.py D-T4` are the test, the table only shows it.
- `sim_view.py` plays a D-T2 case (demo maze, seed 1000) with the AI and the PID Controller and shows both side by side at real speed: the ball, its trail, the tilt arrow, the time, the wall hits and whether the ball reached the exit. `n` the next seed, `r` again, `q` quit.
