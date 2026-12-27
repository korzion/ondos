# A-T4 State publishing

Requirement: A-R4

**Method:** Monitor platform/state and glove/state MQTT messages.

**Pass if:** Both topics have the IF-02 fields, ≥ 48 Hz, no gap above 60 ms.

## Inputs

`params.json`:

| Key | Meaning |
| --- | --- |
| `serial_port` | Where the test starts the bridge: the board's port (`COM5`, `/dev/ttyUSB0`) or `socket://127.0.0.1:7000` for `tools/pretend_esp32.py`. |
| `bridge_start_timeout_s` | How long the test waits for the first platform/state. |
| `warmup_s` | Wait after the first platform/state before the test starts watching (the bridge is still starting). |
| `monitor_s` | How long the test watches both topics. |
| `min_rate_hz` | Lowest rate that passes (A-R4: 48 Hz). |
| `max_gap_ms` | Longest gap between two messages that passes (A-R4: 60 ms). |

### What can be edited

All the values in `params.json`, for example `serial_port` for the board or a longer `monitor_s`. `min_rate_hz` and
`max_gap_ms` are the A-R4 limits: changing them changes what the test checks, not the requirement. Another folder
can be given with `--input DIR`.

## How the test runs

The test starts the real bridge itself on `serial_port` and only listens: it publishes nothing, so it needs no
GameManager or controller and cannot change what it measures.

1. Checks that no other bridge is running (no platform/state on the bus), subscribes to both topics and starts the
   bridge. Its log goes to the temp folder (`ondos-A-T4-bridge.log`) and its path is printed.
2. Waits for the first platform/state, then `warmup_s`.
3. Records every platform/state and glove/state for `monitor_s`, with the time each one arrived.
4. For each topic:
   - **IF-02 fields:** every message passes the topic's schema in `shared/interfaces/schemas/` (envelope included)
     and its `writer` is `bridge`. The schema is the list of IF-02 fields, so the test keeps no copy of it.
   - **Rate:** messages / `monitor_s` ≥ `min_rate_hz`. It counts over the whole window, so a topic that stops
     early is slow too.
   - **Gaps:** no gap above `max_gap_ms` between two arrivals, counting from the start of the window and up to its
     end (a topic that stops is one long gap).
5. Stops the bridge.

Times are when the messages reach the test, since A-R4 is about what the laptop receives. When the gap check
fails, its line also says where the gap came from:

- a gap as large in the bridge's `timestamp_s`: the bridge published nothing (the board sent nothing, or the
  bridge was stuck);
- `seq` numbers missing: the bridge published, and the messages were lost between it and the test.

```
python run_test.py A-T4
```

The test is also there in C++ (`cpp/run_test/a_t4.cpp`, #293), with the same checks and output. From the repository
root, after the build:

```
build/windows-msvc/tilting-platform/cpp/Release/run_test.exe A-T4
```

On Linux: `build/linux-gcc-release/tilting-platform/cpp/run_test A-T4`. It always starts the `platform_bridge` of its
own build, so `ONDOS_BRIDGE_CMD` and `ONDOS_CPP_FOLDER` do not change it.

The run takes about 15 s. A broker must run on 127.0.0.1:1883 and no other bridge may run. On the board, the glove
must be on and paired, or glove/state fails.

### Without the board

```
python tools/pretend_esp32.py --glove   # one terminal: the pretend board on port 7000, with glove packets
python run_test.py A-T4                 # another terminal
```

This shows that the test works; it does not test the firmware (see `tools/README.md`). For the result on the board,
set `serial_port` to the board's port. Without `--glove` the pretend board sends no glove packets, like the
firmware today, and glove/state fails.

### glove/state on the board

The bridge publishes glove/state only for the GloveDataFwd packets the board forwards. The firmware does not
forward them yet (`TODO(GloveHandler)` in `firmware/src/main.cpp`), so on the board glove/state fails with
`no glove/state at all` until GloveHandler is wired. That FAIL is the real result, not a fault of the test.

### What is not in this test

- **Values:** the test checks that the fields are there with the right types, not that the tilts are right
  (A-T1, A-T2) or that `source` follows the commands (A-T3).
- **The serial link:** it measures the bus. A gap on the serial side shows up here as a gap in `timestamp_s`.

## Showing a FAIL

Run the pretend board with one of these, then the test:

| Pretend board | Fails |
| --- | --- |
| `python tools/pretend_esp32.py --glove --rate-hz 40` | rate of both topics (40 Hz) |
| `python tools/pretend_esp32.py --glove --gap-every-s 5 --gap-ms 80` | gaps of both topics (about 100 ms); the rate still passes |
| `python tools/pretend_esp32.py` (no `--glove`) | all three glove/state checks; platform/state passes |
