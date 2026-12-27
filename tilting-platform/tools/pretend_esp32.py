"""Pretend ESP32: stands in for the platform board so the bridge and the A tests can be written without it.

DEV TOOL, not a fixture: a test that passes against it proves the test script works, not the firmware.
The real A-T3 / A-T4 results come from a run on the board (README in this folder).

It listens on a TCP port instead of a serial port. The bridge connects to it with a socket:// URL:

    python tools/pretend_esp32.py                       # terminal 1, from tilting-platform/
    platform_bridge --port socket://127.0.0.1:7000      # terminal 2, the built C++ bridge (README of the module)

Over that link it speaks IF-02 like the board: COBS + CRC-16 frames, the packets of shared/protocol.
It follows the firmware's rules in a simplified form (firmware/src/SafetyManager.cpp and PlatformController.cpp):
  - follows TargetTilt only in ai / simple mode, while playing, with HostState younger than 300 ms
    and a finite target younger than 200 ms (command timeout); otherwise it holds level (source = none)
  - clamps the target to max_tilt_deg and moves at most max_tilt_speed_deg_s (both from Settings)
  - e_stop levels at once and holds until clear_e_stop
  - sends no glove packets, like the firmware today (GloveHandler is not wired yet); with --glove it sends
    GloveDataFwd and GloveStatusFwd for a made-up hand tilt (a slow circle) and follows it in glove mode
    after glove_deadzone_deg and glove_gain
Not modelled: the IMU (measured tilt = applied tilt), IMU calibration, faults, the mode button, the E-stop
button, Warning patterns and the glove without the laptop.
"""
import argparse
import logging
import math
import socket
import sys
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))  # repo root, for `import shared`

from shared.protocol.framing import FrameReader, frame  # noqa: E402
from shared.protocol.packets import pack, unpack  # noqa: E402

log = logging.getLogger("pretend_esp32")

# Firmware values (shared/firmware/include/ondos_packets.h, firmware/src/PlatformController.h)
COMMAND_TIMEOUT_S = 0.200
HOST_STATE_TIMEOUT_S = 0.300
HW_MAX_TILT_DEG = 15.0
HW_MAX_TILT_SPEED_DEG_S = 120.0
MIN_TILT_SPEED_DEG_S = 20.0
MAX_DT_S = 0.200       # PlatformController::MAX_DT_MS: a longer step counts as DEFAULT_DT_S
DEFAULT_DT_S = 0.020

GLOVE_STATUS_PERIOD_S = 1.0   # GloveStatusFwd is 1 Hz (IF-02)
HAND_CIRCLE_DEG = 6.0         # made-up hand tilt: a circle of this radius ...
HAND_CIRCLE_PERIOD_S = 4.0    # ... once every this many seconds
GLOVE_RSSI_DBM = -55
GLOVE_BATTERY_PCT = 87
GLOVE_FIRMWARE_VERSION = 1


class PretendPlatform:
    """The board's state and rules. No I/O and no clock of its own: time is passed in, so it can be unit tested."""

    def __init__(self, is_glove_connected: bool = False) -> None:
        self.is_glove_connected = is_glove_connected
        # Settings defaults = PlatformSettings in the firmware
        self.max_tilt_deg = 12.0
        self.max_tilt_speed_deg_s = 60.0
        self.glove_gain = 1.0
        self.glove_deadzone_deg = 1.5

        self.host_state = None          # (state, mode) from the last HostState
        self.last_host_state_s = None
        self.target = (0.0, 0.0)
        self.last_target_s = None       # None = no target to follow (also after any safe state)
        self.is_e_stop = False
        self.applied = (0.0, 0.0)
        self.source = "none"
        self.last_step_s = None

        self.received = {}              # packet name -> count, for the log
        self.rejected_targets = 0

    # ---- bridge -> ESP32
    def on_payload(self, payload: bytes, now_s: float) -> None:
        try:
            name, fields = unpack("serial", payload)
        except ValueError as e:
            log.warning("dropped a packet: %s", e)
            return
        self.received[name] = self.received.get(name, 0) + 1
        log.debug("got %s %s", name, fields)

        if name == "HostState":
            self.host_state = (fields["state"], fields["mode"])
            self.last_host_state_s = now_s
        elif name == "TargetTilt":
            x, y = fields["target_tilt_x_deg"], fields["target_tilt_y_deg"]
            if not (math.isfinite(x) and math.isfinite(y)):
                self.rejected_targets += 1  # does not restart the command timeout (SafetyManager::onTargetTilt)
                return
            self.target = (x, y)
            self.last_target_s = now_s
        elif name == "Settings":
            self.apply_settings(fields)
        elif name == "Command":
            if fields["cmd"] == "e_stop":
                self.is_e_stop = True
            elif fields["cmd"] == "clear_e_stop":
                self.is_e_stop = False
            log.info("command %s", fields["cmd"])
        elif name == "Warning":
            log.info("warning %s %d%%", fields["kind"], fields["intensity_pct"])

    def apply_settings(self, s: dict) -> None:
        """PlatformController::onSettings: ignore a non-finite or negative value, keep the hardware limits."""
        before = (self.max_tilt_deg, self.max_tilt_speed_deg_s)  # the bridge resends Settings every second
        if math.isfinite(s["max_tilt_deg"]) and s["max_tilt_deg"] >= 0:
            self.max_tilt_deg = min(s["max_tilt_deg"], HW_MAX_TILT_DEG)
        if math.isfinite(s["max_tilt_speed_deg_s"]) and s["max_tilt_speed_deg_s"] > 0:
            self.max_tilt_speed_deg_s = min(HW_MAX_TILT_SPEED_DEG_S, max(MIN_TILT_SPEED_DEG_S, s["max_tilt_speed_deg_s"]))
        if math.isfinite(s["glove_gain"]) and s["glove_gain"] >= 0:
            self.glove_gain = s["glove_gain"]
        if math.isfinite(s["glove_deadzone_deg"]) and s["glove_deadzone_deg"] >= 0:
            self.glove_deadzone_deg = s["glove_deadzone_deg"]
        if (self.max_tilt_deg, self.max_tilt_speed_deg_s) != before or self.received["Settings"] == 1:
            log.info("settings max_tilt_deg=%.1f max_tilt_speed_deg_s=%.0f", self.max_tilt_deg, self.max_tilt_speed_deg_s)

    # ---- one control step
    def is_laptop_connected(self, now_s: float) -> bool:
        return self.last_host_state_s is not None and now_s - self.last_host_state_s < HOST_STATE_TIMEOUT_S

    def decide_source(self, now_s: float) -> str:
        """SafetyManager::decide, without faults, the button and the glove without the laptop."""
        if self.is_e_stop or not self.is_laptop_connected(now_s):
            return "none"
        state, mode = self.host_state
        if state != "playing":
            return "none"
        if mode == "glove":
            return "glove" if self.is_glove_connected else "none"
        if self.last_target_s is None or now_s - self.last_target_s >= COMMAND_TIMEOUT_S:
            return "none"
        return mode  # "ai" or "simple"

    def step(self, now_s: float) -> None:
        """PlatformController::update: pick the desired tilt, clamp it, limit the speed."""
        dt_s = 0.0 if self.last_step_s is None else now_s - self.last_step_s
        if dt_s > MAX_DT_S:
            dt_s = DEFAULT_DT_S
        self.last_step_s = now_s

        source = self.decide_source(now_s)
        if source != self.source:
            log.info("source %s -> %s", self.source, source)
        self.source = source
        if source == "none":
            self.last_target_s = None  # a target from before the safe state is not followed after it

        if self.is_e_stop:
            self.applied = (0.0, 0.0)  # levels at once (mustLevelAtOnce)
            return

        if source == "glove":
            hx, hy = self.hand_tilt(now_s)
            desired = (self.deadzone_and_gain(hx), self.deadzone_and_gain(hy))
        elif source in ("ai", "simple"):
            desired = self.target
        else:
            desired = (0.0, 0.0)

        max_step = self.max_tilt_speed_deg_s * dt_s
        self.applied = tuple(
            self.slew(current, self.clamp(want), max_step) for current, want in zip(self.applied, desired)
        )

    def clamp(self, deg: float) -> float:
        return max(-self.max_tilt_deg, min(self.max_tilt_deg, deg))

    @staticmethod
    def slew(current: float, target: float, max_step: float) -> float:
        return current + max(-max_step, min(max_step, target - current))

    def deadzone_and_gain(self, raw_deg: float) -> float:
        if abs(raw_deg) <= self.glove_deadzone_deg:
            return 0.0
        shifted = raw_deg - self.glove_deadzone_deg if raw_deg > 0 else raw_deg + self.glove_deadzone_deg
        return shifted * self.glove_gain

    @staticmethod
    def hand_tilt(now_s: float) -> tuple[float, float]:
        angle = 2 * math.pi * now_s / HAND_CIRCLE_PERIOD_S
        return HAND_CIRCLE_DEG * math.cos(angle), HAND_CIRCLE_DEG * math.sin(angle)

    # ---- ESP32 -> bridge
    def platform_state(self, now_s: float) -> dict:
        mode = self.host_state[1] if self.is_laptop_connected(now_s) else "glove"
        return {
            "tilt_x_deg": self.applied[0], "tilt_y_deg": self.applied[1],  # no IMU: measured = applied
            "applied_tilt_x_deg": self.applied[0], "applied_tilt_y_deg": self.applied[1],
            "source": self.source, "mode": mode, "mode_button_presses": 0,
            "is_e_stop": self.is_e_stop, "is_laptop_connected": self.is_laptop_connected(now_s),
            "is_glove_connected": self.is_glove_connected, "fault": "none",
        }

    def glove_data(self, seq: int, now_s: float) -> dict:
        hx, hy = self.hand_tilt(now_s)
        return {
            "seq": seq % 65536, "hand_tilt_x_deg": hx, "hand_tilt_y_deg": hy,
            "ax_m_s2": 0.0, "ay_m_s2": 0.0, "az_m_s2": 9.81, "gx_deg_s": 0.0, "gy_deg_s": 0.0, "gz_deg_s": 0.0,
            "is_calibrated": True, "rssi_dbm": GLOVE_RSSI_DBM,
        }

    @staticmethod
    def glove_status() -> dict:
        return {"battery_pct": GLOVE_BATTERY_PCT, "firmware_version": GLOVE_FIRMWARE_VERSION}


class PretendBoard:
    """Serves one bridge connection at a time: reads its frames, sends state at rate_hz like the firmware's loop."""

    def __init__(self, platform: PretendPlatform, rate_hz: float, gap_every_s: float, gap_ms: float) -> None:
        self.platform = platform
        self.period_s = 1.0 / rate_hz
        self.gap_every_s = gap_every_s
        self.gap_s = gap_ms / 1000
        self.lock = threading.Lock()  # the reader thread and the sender share the platform

    def serve(self, conn: socket.socket) -> None:
        stop = threading.Event()
        reader = threading.Thread(target=self._read, args=(conn, stop), daemon=True)
        reader.start()
        try:
            self._send(conn, stop)
        finally:
            stop.set()
            conn.close()

    def _read(self, conn: socket.socket, stop: threading.Event) -> None:
        frames = FrameReader()
        while not stop.is_set():
            try:
                data = conn.recv(4096)
            except OSError:
                break
            if not data:
                break
            with self.lock:
                for payload in frames.feed(data):
                    self.platform.on_payload(payload, time.monotonic())
            if frames.broken_frames:
                log.warning("broken frames so far: %d", frames.broken_frames)
        stop.set()

    def _send(self, conn: socket.socket, stop: threading.Event) -> None:
        seq = 0
        next_s = time.monotonic()
        next_status_s = next_s
        next_gap_s = next_s + self.gap_every_s if self.gap_every_s > 0 else math.inf
        while not stop.is_set():
            now_s = time.monotonic()
            if now_s < next_s:
                time.sleep(next_s - now_s)
                continue
            next_s += self.period_s
            if now_s - next_s >= self.period_s:  # fell behind: start again from now (main.cpp sendPlatformState)
                next_s = now_s
            if now_s >= next_gap_s:  # --gap-every-s: go quiet once, to check that a test sees the gap
                log.info("gap of %.0f ms", self.gap_s * 1000)
                next_gap_s = now_s + self.gap_every_s
                next_s = now_s + self.gap_s
                continue

            with self.lock:
                self.platform.step(now_s)
                out = [pack("serial", "PlatformState", self.platform.platform_state(now_s))]
                if self.platform.is_glove_connected:
                    out.append(pack("serial", "GloveDataFwd", self.platform.glove_data(seq, now_s)))
                    seq += 1
                    if now_s >= next_status_s:
                        out.append(pack("serial", "GloveStatusFwd", self.platform.glove_status()))
                        next_status_s = now_s + GLOVE_STATUS_PERIOD_S
            try:
                conn.sendall(b"".join(frame(p) for p in out))
            except OSError:
                return


def main() -> None:
    parser = argparse.ArgumentParser(description="Pretend platform ESP32 over TCP, for the bridge's socket:// port.")
    parser.add_argument("--port", type=int, default=7000, help="TCP port to listen on (default: %(default)s)")
    parser.add_argument("--rate-hz", type=float, default=50.0, help="PlatformState / GloveDataFwd rate (default: %(default)s)")
    parser.add_argument("--glove", action="store_true",
                        help="send glove packets for a made-up hand; without it none, like the firmware today")
    parser.add_argument("--gap-every-s", type=float, default=0.0, help="send nothing for --gap-ms once every this many seconds (0 = never)")
    parser.add_argument("--gap-ms", type=float, default=100.0, help="length of each gap (default: %(default)s)")
    parser.add_argument("-v", "--verbose", action="store_true", help="log every packet from the bridge")
    args = parser.parse_args()

    logging.basicConfig(level=logging.DEBUG if args.verbose else logging.INFO, format="%(asctime)s %(message)s")
    board = PretendBoard(PretendPlatform(is_glove_connected=args.glove), args.rate_hz, args.gap_every_s, args.gap_ms)

    with socket.create_server(("127.0.0.1", args.port)) as server:
        log.info("pretend ESP32 on socket://127.0.0.1:%d  (Ctrl+C to stop)", args.port)
        server.settimeout(0.5)  # wake up now and then, so Ctrl+C works on Windows while nobody is connected
        while True:
            try:
                conn, _ = server.accept()
            except TimeoutError:
                continue
            conn.settimeout(None)
            conn.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            log.info("bridge connected")
            board.serve(conn)
            log.info("bridge disconnected, waiting for the next one")


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
