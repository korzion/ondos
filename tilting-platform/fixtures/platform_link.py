"""The test's side of IF-02: acts as the laptop over USB and records PlatformState.

Used by run_test.py. Do not run it together with the bridge or another serial
monitor: only one program can use the port.
"""
from __future__ import annotations

import threading
import time
from dataclasses import dataclass
from typing import Callable

from shared.protocol.framing import FrameReader, frame
from shared.protocol.packets import pack, unpack

BAUD = 921600
# Which angle the test reads: the IMU, or what the firmware commands (no MPU6050).
MEASURED = ("tilt_x_deg", "tilt_y_deg")
COMMANDED = ("applied_tilt_x_deg", "applied_tilt_y_deg")
SEND_PERIOD_S = 0.05  # below COMMAND_TIMEOUT_MS (200) and HOST_STATE_TIMEOUT_MS (300)


@dataclass
class Sample:
    time_s: float  # time.monotonic() when the packet arrived
    state: dict

    def is_level(self, level_deg: float, keys: tuple[str, str] = MEASURED) -> bool:
        return self.max_tilt_deg(keys) < level_deg

    def max_tilt_deg(self, keys: tuple[str, str] = MEASURED) -> float:
        return max(abs(self.state[keys[0]]), abs(self.state[keys[1]]))


class PlatformLink:
    """Sends HostState (and TargetTilt while a target is set) every 50 ms."""

    def __init__(self, port_name: str) -> None:
        import serial  # pyserial

        self.port = serial.Serial(port_name, BAUD, timeout=0.01, write_timeout=0.5)
        self.reader = FrameReader()
        self.lock = threading.Lock()
        self.samples: list[Sample] = []
        self.game_state = "ready"
        self.target_deg: tuple[float, float] | None = None
        self.last_target_sent_s: float | None = None
        self._stop = threading.Event()
        self._thread = threading.Thread(target=self._run, daemon=True)
        self._thread.start()

    # ------------------------------------------------------------ control
    def set_target(self, target_deg: tuple[float, float] | None) -> None:
        with self.lock:
            self.target_deg = target_deg
            self.game_state = "playing" if target_deg is not None else self.game_state

    def stop_targets(self) -> float | None:
        """Stops the TargetTilt stream; returns when the last one was sent."""
        with self.lock:
            self.target_deg = None
            return self.last_target_sent_s

    def send_command(self, command: str) -> float:
        with self.lock:
            self._send("Command", {"cmd": command})
            return time.monotonic()

    def close(self) -> None:
        self._stop.set()
        self._thread.join(1)
        self.port.close()

    # ------------------------------------------------------------ reading
    def latest(self) -> Sample | None:
        with self.lock:
            return self.samples[-1] if self.samples else None

    def samples_since(self, start_s: float) -> list[Sample]:
        with self.lock:
            return [s for s in self.samples if s.time_s >= start_s]

    def wait_for(self, condition: Callable[[dict], bool], timeout_s: float) -> Sample | None:
        """First PlatformState from now on that meets the condition, or None."""
        start_s = time.monotonic()
        while time.monotonic() - start_s < timeout_s:
            for sample in self.samples_since(start_s):
                if condition(sample.state):
                    return sample
            time.sleep(0.01)
        return None

    # ------------------------------------------------------------ thread
    def _run(self) -> None:
        last_send_s = 0.0
        while not self._stop.is_set():
            data = self.port.read(256)
            now_s = time.monotonic()
            for payload in self.reader.feed(data):
                self._handle(payload, now_s)
            if now_s - last_send_s >= SEND_PERIOD_S:
                last_send_s = now_s
                with self.lock:
                    self._send_laptop_packets(now_s)

    def _handle(self, payload: bytes, now_s: float) -> None:
        try:
            name, fields = unpack("serial", payload)
        except ValueError:
            return
        if name == "PlatformState":
            with self.lock:
                self.samples.append(Sample(now_s, fields))

    def _send_laptop_packets(self, now_s: float) -> None:
        self._send("HostState", {"state": self.game_state, "mode": "simple"})
        if self.target_deg is not None:
            x_deg, y_deg = self.target_deg
            self._send("TargetTilt", {"target_tilt_x_deg": x_deg, "target_tilt_y_deg": y_deg})
            self.last_target_sent_s = now_s

    def _send(self, name: str, fields: dict) -> None:
        self.port.write(frame(pack("serial", name, fields)))
