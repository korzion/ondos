"""Opens a serial port for the bench tools of the glove (capture_serial.py, bench_session.py)."""
from __future__ import annotations

DEFAULT_BAUD_RATE = 115200  # the same as SERIAL_BAUD_RATE of both firmwares
READ_TIMEOUT_S = 0.2  # how often a reader looks at its time limit while the port is quiet


def open_port(port: str, baud: int = DEFAULT_BAUD_RATE):
    """An open serial.Serial with DTR and RTS off.

    They are set low BEFORE the port is opened: serial.Serial(port, baud) opens it with both on, and the native USB of
    the ESP32-C3 / ESP32-S3 treats that as a reset (or holds the board in reset)."""
    import serial  # imported here so that the analysis and its tests do not need pyserial

    device = serial.Serial()
    device.port, device.baudrate, device.timeout = port, baud, READ_TIMEOUT_S
    device.dtr = False
    device.rts = False
    device.open()
    return device
