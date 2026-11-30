# Receiver test board

An ESP32 that stands in for the platform on Dec 4 (design document B.5 / B.9, issue #40). It talks to the glove over
ESP-NOW (IF-01) and to the test scripts over USB serial (115200 baud, one text line per line).

It needs `Echo` in `shared/firmware/include/ondos_packets.h` (IF-01, `msg_type` 12) and the two MAC addresses in
`shared/firmware/include/ondos_pairing.h` (`GLOVE_MAC`: only packets from it are used).

## Build and flash

```
cd glove-controller/receiver
pio run -t upload
pio device monitor        # 115200 baud
```

PlatformIO finds the port by itself when only one board is connected. With the glove connected too, give the port:
`--port COM5` on Windows, `--port /dev/ttyUSB0` on Linux, `--port /dev/cu.usbserial-XXXX` on macOS
(`pio device list` shows them).

The board is a classic ESP32 dev board (`esp32dev`, USB-UART bridge). On start it prints its own MAC address:

```
ready,20:50:0D:2A:11:1C
```

## What it does

- Sends `GameInfo` to the glove at 5 Hz (mode glove, state playing, vibration on at 100 %).
- Prints every `GloveData` (arrival time = `micros()` in the receive callback).
- Sends `Echo { seq }` for every `GloveData` whose `seq` is a multiple of 10, from inside the receive callback
  (so the round-trip time of B-T1 does not contain the serial printing).
- Runs the serial commands below.

## Serial commands

Words are separated by a space or a comma (`gameinfo off` = `gameinfo,off`). Lowercase only. Empty lines and lines that
start with `#` are skipped.

| Command | Does | Test |
| --- | --- | --- |
| `gameinfo on` / `gameinfo off` | starts / stops sending `GameInfo` (the receiver keeps listening) | B-T3 |
| `vibration on [<intensity_pct>]` / `vibration off` | `is_vibration_enabled` (and `vibration_intensity_pct`, 0-100; without a value it keeps the last one, 100 at start) in `GameInfo` | B-T2 |
| `calibrate` | `calibrate_request` = 1 in `GameInfo` for 1 s (5 packets), then 0 | B-T4 |
| `haptic,<pattern_id>,<intensity_pct>,<duration_ms>` | sends one `Haptic` packet (pattern 0-255, intensity 0-100, duration 0-65535) | B-T2 |

## Serial lines (receiver to the script)

`t_us` is `micros()` of the receiver (wraps after about 71.6 min; use differences modulo 2^32).

| Line | Meaning |
| --- | --- |
| `rx,<seq>,<t_us>,<tilt_x_deg>,<tilt_y_deg>,<is_calibrated>` | a `GloveData` arrived (the B-T1 script reads the first three fields; the tilt columns are for the demo; `is_calibrated` 0/1 is for B-T4) |
| `ok,<command>,<t_us>` | the command was done: `gameinfo_on`, `gameinfo_off`, `vibration_on`, `vibration_off`, `calibrate`, `haptic` |
| `err,<word>` | not understood: `<word>` is the first word of the line; also `line_too_long`, `haptic_send`, `rx_queue_full` (the printing is too slow, some `rx` lines are missing), `echo_send` (an `Echo` could not be sent, so B-T1 has fewer delay samples), `esp_now_init` |
| `ready,<mac>` | the board is up |

## ASSUMPTIONS (not in the design document)

- Echo is sent for the `GloveData` whose `seq` is a multiple of 10, not for every 10th packet received (#41).
- Echo is sent inside the ESP-NOW receive callback (#41).
- The first three fields of the `rx` line are the ones the B-T1 script reads; more columns may follow (#41).
- The receiver plays the platform in glove mode, state playing (#40).
- `calibrate_request` stays 1 for 1 s (5 `GameInfo`) (#40, B-T4).
- A space and a comma are both separators, `vibration` takes an optional intensity, and every command gets an
  `ok,...` or `err,...` line (#40).

## Tests

The logic without Arduino code (command parser, line reader, 5 Hz timer, echo rule, `GameInfo`, log lines) has host
tests; run from the repository root:

```
g++ -std=gnu++17 -Wall -Wextra -Werror -Ishared/firmware/include glove-controller/receiver/src/CommandParser.cpp glove-controller/receiver/src/GameInfoSource.cpp glove-controller/receiver/src/LogFormat.cpp glove-controller/receiver/src/SerialLineReader.cpp glove-controller/receiver/test/test_receiver_logic.cpp -o /tmp/test_receiver && /tmp/test_receiver
```
