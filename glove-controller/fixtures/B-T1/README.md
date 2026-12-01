# B-T1 Rate and delay

Requirement: B-R1

**Method:** 60 s at 1 m; the receiver counts packets and echoes every 10th one.

**Pass if:** 50 ± 2 Hz, ≤ 2 % loss, 95th percentile of RTT/2 ≤ 30 ms.

Run: `python run_test.py B-T1` (from `glove-controller/`), or with a new capture: `python run_test.py B-T1 --input DIR`.

## Inputs

| File | What it is |
| --- | --- |
| `glove.log` | Serial output of the glove test build (`pio run -e esp32-c3-bt1 -t upload`): `tx,<seq>,<t_us>`, `txfail,<seq>,<t_us>`, `echo,<seq>,<t_us>`, `err,<word>`. |
| `receiver.log` | Serial output of the receiver board: `rx,<seq>,<t_us>,<tilt_x_deg>,<tilt_y_deg>,<is_calibrated>`, `err,<word>`. |

The files here are a **synthetic example** (60 s, 50 Hz, 0.7 % loss, delays of 3–12 ms with a few slow ones, the receiver clock wraps on the way), so the test can run without the boards. Replace them with the real capture before the demo.

## Taking the real capture

1. Put the glove and the receiver 1 m apart. Flash the glove with `esp32-c3-bt1`, the receiver with its normal firmware (`glove-controller/receiver`). `pip install pyserial` once. Keep both ports free (no monitor open).
2. From `glove-controller/`:

```
python tools/bench_session.py B-T1 --glove GLOVE_PORT --receiver RECEIVER_PORT
python run_test.py B-T1
```

The script reads both ports for 65 s and then writes `glove.log` and `receiver.log` (the lines of each board, as printed) next to `capture.log` (both together, with the time of the PC). Both ports are opened with DTR and RTS off, so the glove is not reset.

Both ports must be read **the whole time**, from one script. The B-T1 build of the glove prints a line for every packet; when nobody reads its port it waits on `Serial` and sends a packet only every 4–6 s (bench 2026-12-01, with two separate `capture_serial.py` runs: 45.5 Hz over the receiver log, 50.00 Hz over the seqs of the glove log). Do not press RST while the script runs: a seq that arrives twice fails the test (`no seq arrives twice`).

## What the instructor can edit

- Delete `rx` lines of `receiver.log` to make packets "lost" (more than 2 % of the `tx` lines: FAIL).
- Raise the `echo` times in `glove.log` by 70 000 µs or more for 6 of every 100 echoes: the 95th percentile goes above 30 ms (FAIL).
- Add a line `err,echo_queue_full` to either file: FAIL (a sample is missing).
- Cut the files to less than 58 s: FAIL.

## How the numbers are made (`tools/bt1_analysis.py`)

- **Rate:** arrivals of different seqs in `receiver.log`, divided by the time from the first to the last (receiver clock).
- **Loss:** seqs with a `tx` or `txfail` line in `glove.log` that have no `rx` line in `receiver.log`.
- **Duplicates:** a seq that has more than one `rx` line is counted; more than 0 fails the test, because it means two runs are in one capture.
- **Delay:** for every `echo`, (its `t_us` − the `tx` time of the same seq) / 2, all on the glove clock; the 95th percentile is the nearest rank.
- The clocks wrap after 71.6 minutes; times are compared as differences modulo 2³².
- Assumptions (ASSUMPTION #41) are at the top of the module and next to the constants in `run_test.py`.
