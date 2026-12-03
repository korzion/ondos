"""Stands in for the platform bridge in the E-stop test (E-T4).

PretendPlatform publishes platform/state at a fixed rate, with the is_e_stop the test sets, so the test decides
per case whether and when the E-stop is confirmed. A replayed confirmation can be sent next to the live messages
with writer = replay, to check that the app does not count it.
ASSUMPTION: E-T4 plays the platform itself instead of the fixture publisher (rule 9, recorded in #91).
"""
import threading

from shared import topics as T
from shared.bus import Bus

LIVE_WRITER, REPLAY_WRITER = "bridge", "replay"


class PretendPlatform:
    """platform/state from a valid example message, with is_e_stop changed from a test."""

    def __init__(self, host: str, port: int, msg: dict, rate_hz: float) -> None:
        self._msg = dict(msg)
        self._is_e_stop = False
        self._is_replaying_e_stop = False
        self._period_s = 1 / rate_hz
        self._bus = Bus(LIVE_WRITER, host, port)
        self._stop = threading.Event()
        self._thread = threading.Thread(target=self._publish_until_stopped, daemon=True)

    def start(self) -> None:
        self._bus.connect()
        self._thread.start()

    def confirm(self, writer: str) -> None:
        """From now on the platform (or, for writer = replay, a replay of it) says is_e_stop = true."""
        if writer == REPLAY_WRITER:
            self._is_replaying_e_stop = True
        else:
            self._is_e_stop = True

    def release(self) -> None:
        self._is_e_stop = self._is_replaying_e_stop = False

    def stop(self) -> None:
        self._stop.set()
        self._thread.join()
        self._bus.close()

    def _publish_until_stopped(self) -> None:
        while not self._stop.wait(self._period_s):
            envelope = self._bus.envelope(T.PLATFORM_STATE)
            self._bus.publish_raw(T.PLATFORM_STATE, {**envelope, **self._msg, "is_e_stop": self._is_e_stop})
            if self._is_replaying_e_stop:
                # The replayed copy reuses the live message's seq and timestamp: the app reads only writer and
                # is_e_stop. The real replay tool would not play platform/state while the bridge is online
                # (design document line 2010); the test sends both to check that only the live one counts.
                self._bus.publish_raw(T.PLATFORM_STATE,
                                      {**envelope, **self._msg, "is_e_stop": True, "writer": REPLAY_WRITER})
