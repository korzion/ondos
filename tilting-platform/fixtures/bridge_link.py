"""The test's side of the platform bridge, with the same controls as PlatformLink.

BridgeLink starts the real bridge on the board's port and acts as the programs around it: GameManager
(game/state: playing, simple), the controller (control/target_tilt every 50 ms while a target is set) and the
Control Station (cs/command). It records every platform/state, so a test can run the same steps on the serial
port and through the bridge.

Used by run_test.py. The programs it stands in for must not run during the test.
"""
from __future__ import annotations

import threading
import time
from typing import Callable

from shared import topics as T
from shared.bus import Bus

from fixtures.laptop_stand_in import CONTROLLER, BridgeProcess, LaptopStandIn
from fixtures.platform_link import SEND_PERIOD_S, Sample

CONTROL_STATION = "cs_app"
MAZE_ID = "demo"
GAME_END_WAIT_S = 0.3  # the board sees the game end before the bridge stops


class BridgeLink:
    """Sends game/state (and control/target_tilt while a target is set) every 50 ms."""

    def __init__(self, serial_port: str, host: str, port: int, test_id: str) -> None:
        self.serial_port = serial_port
        self.laptop = LaptopStandIn(host, port, 1.0 / SEND_PERIOD_S)
        self.control_station = Bus(CONTROL_STATION, host, port)
        self.bridge = BridgeProcess(serial_port, host, port, test_id)
        self.lock = threading.Lock()
        self.samples: list[Sample] = []
        self.target_deg: tuple[float, float] | None = None
        self.last_target_sent_s: float | None = None
        self._stop = threading.Event()
        self._thread = threading.Thread(target=self._send_targets, daemon=True)

    def start(self, timeout_s: float) -> None:
        """Returns when the first platform/state from the bridge has arrived."""
        self.laptop.start()
        self.control_station.connect()
        self.control_station.subscribe(T.PLATFORM_STATE, self._on_platform_state)
        self.laptop.set_game("playing", "simple", MAZE_ID)
        self.bridge.start()
        print(f"  bridge on {self.serial_port}, its log: {self.bridge.log_path}")
        deadline_s = time.monotonic() + timeout_s
        while self.latest() is None:
            if self.bridge.has_exited():
                raise AssertionError(f"the bridge stopped, see {self.bridge.log_path}")
            if time.monotonic() > deadline_s:
                raise AssertionError(f"no platform/state from the bridge on {self.serial_port}, "
                                     f"see {self.bridge.log_path}")
            time.sleep(0.01)
        self._thread.start()

    # ------------------------------------------------------------ control
    def set_target(self, target_deg: tuple[float, float] | None) -> None:
        with self.lock:
            self.target_deg = target_deg
            if target_deg is not None:
                self._send_target()  # at once, so stop_targets() always has a send time

    def stop_targets(self) -> float | None:
        """Stops the target stream; returns when the last one was sent."""
        with self.lock:
            self.target_deg = None
            return self.last_target_sent_s

    def send_command(self, command: str) -> float:
        self.control_station.publish(T.CS_COMMAND, {"cmd": command, "mode": None, "file": None, "speed": None})
        return time.monotonic()

    def close(self) -> None:
        """Also safe after a start() that failed halfway."""
        self._stop.set()
        if self._thread.is_alive():
            self._thread.join(1.0)
        self.laptop.set_game("setup", "simple", MAZE_ID)
        time.sleep(GAME_END_WAIT_S)
        self.bridge.stop()
        self.laptop.close()
        self.control_station.close()

    # ------------------------------------------------------------ reading
    def latest(self) -> Sample | None:
        with self.lock:
            return self.samples[-1] if self.samples else None

    def samples_since(self, start_s: float) -> list[Sample]:
        with self.lock:
            return [s for s in self.samples if s.time_s >= start_s]

    def wait_for(self, condition: Callable[[dict], bool], timeout_s: float) -> Sample | None:
        """First platform/state from now on that meets the condition, or None."""
        start_s = time.monotonic()
        while time.monotonic() - start_s < timeout_s:
            for sample in self.samples_since(start_s):
                if condition(sample.state):
                    return sample
            time.sleep(0.01)
        return None

    # ------------------------------------------------------------ threads
    def _send_targets(self) -> None:
        while not self._stop.wait(SEND_PERIOD_S):
            with self.lock:
                if self.target_deg is not None:
                    self._send_target()

    def _send_target(self) -> None:
        """The caller holds the lock."""
        x_deg, y_deg = self.target_deg
        self.laptop.send_target(T.CONTROL_TARGET_TILT, x_deg, y_deg, MAZE_ID, CONTROLLER)
        self.last_target_sent_s = time.monotonic()

    def _on_platform_state(self, topic: str, msg: dict, t_recv: float) -> None:
        with self.lock:
            self.samples.append(Sample(time.monotonic(), msg))
