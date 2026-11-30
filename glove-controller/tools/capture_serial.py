"""Writes the lines of a serial port to a file, with a time limit, for the B-T1 logs.

    python capture_serial.py PORT OUT_FILE [--seconds 70] [--baud 115200]

Run it twice, in two terminals: once for the receiver and once for the glove (see fixtures/B-T1/README.md).
Needs pyserial: pip install pyserial

The port is opened with DTR and RTS off, so the capture does not reset the glove (native USB ESP32-C3). Keep the log of
the receiver open all the time while a native-USB receiver (ESP32-S3) is used: when nobody reads its port, it stops.
"""
from __future__ import annotations

import argparse
import sys
import time
from pathlib import Path

DEFAULT_BAUD_RATE = 115200  # the same as SERIAL_BAUD_RATE of both firmwares
DEFAULT_SECONDS = 70.0  # 60 s of the test plus time to start and stop
READ_TIMEOUT_S = 0.2  # how often the time limit is looked at while the port is quiet


def capture(port: str, out_file: Path, seconds: float, baud: int) -> int:
    """Copies the lines of the port to out_file until `seconds` have passed (or Ctrl+C); returns the line count."""
    import serial  # imported here so that the analysis and its tests do not need pyserial

    line_count = 0
    deadline_s = time.monotonic() + seconds
    # DTR and RTS are set low BEFORE the port is opened: serial.Serial(port, baud) opens it with both on, and the
    # native USB of the ESP32-C3/S3 treats that as a reset (or holds the board in reset).
    device = serial.Serial()
    device.port, device.baudrate, device.timeout = port, baud, READ_TIMEOUT_S
    device.dtr = False
    device.rts = False
    device.open()
    with device, open(out_file, "w", encoding="utf-8") as out:
        try:
            while time.monotonic() < deadline_s:
                raw = device.readline()
                if not raw.endswith(b"\n"):
                    continue  # nothing yet, or a line that is not finished when the time is over
                out.write(raw.decode("utf-8", errors="replace").rstrip("\r\n") + "\n")
                out.flush()
                line_count += 1
        except KeyboardInterrupt:
            pass
    return line_count


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Write the lines of a serial port to a file.")
    parser.add_argument("port", help="e.g. /dev/cu.usbmodem1101, /dev/ttyACM0 or COM5")
    parser.add_argument("out_file", type=Path)
    parser.add_argument("--seconds", type=float, default=DEFAULT_SECONDS)
    parser.add_argument("--baud", type=int, default=DEFAULT_BAUD_RATE)
    args = parser.parse_args(argv)
    line_count = capture(args.port, args.out_file, args.seconds, args.baud)
    print(f"{line_count} lines written to {args.out_file}")
    return 0 if line_count > 0 else 1


if __name__ == "__main__":
    sys.exit(main())
