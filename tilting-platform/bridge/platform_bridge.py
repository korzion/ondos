import json
import threading
import time
from pathlib import Path
import struct
import serial
import logging

from math import isfinite
from shared.protocol.packets import pack, unpack
from shared.protocol.framing import frame, FrameReader
from shared.bus import Bus, now_s, age_s
from shared import topics
from .mqtt_handler import MQTTHandler
from .variables import VARIABLES_range, PYTHON_TYPES, fits_type, SERIAL_BAUD, SERIAL_READ_TIMEOUT_S, SERIAL_WRITE_TIMEOUT_S

log = logging.getLogger("ondos.bridge")

RECONNECT_INTERVAL_S = 1.0  # A.8: after a serial connection loss, retry the port about once a second
# The USB of the ESP32 can stop sending while the port stays open and no read or write fails, so the bridge opens
# the port again after this long without a complete packet. The board sends 50 packets a second. The time is longer
# than a start of the board, because opening the port may restart it.
SILENT_PORT_TIMEOUT_S = 3.0
# The ESP32 goes back to its default settings when it restarts and doesn't report the restart,
# so Settings is sent again this often: after a restart, the wrong limits last at most this long.
SETTINGS_RESEND_INTERVAL_S = 1.0
FRAME_DELIMITER = b"\x00"   # IF-02: every frame ends with 0x00


def open_serial_port(url: str) -> serial.SerialBase:
    """Open the ESP32 port with the IF-02 settings, then write 0x00: it ends a partial frame
    the ESP32 may still hold from the last connection, so the first real frame is not rejected."""
    port = serial.serial_for_url(url, baudrate=SERIAL_BAUD, timeout=SERIAL_READ_TIMEOUT_S,
                                 write_timeout=SERIAL_WRITE_TIMEOUT_S)
    try:
        port.write(FRAME_DELIMITER)
    except (serial.SerialException, OSError):
        port.close()
        raise
    return port


class PlatformBridge:
    """A.5 PlatformBridge: start(), handleSerialMessage(), handleMQTTMessage()."""

    def __init__(self, serial_port, bus: Bus, inject_path: Path | None = None):
        self.serial_port = serial_port
        self.mqtt_handler = MQTTHandler(bus, self.handle_mqtt_message)
        self.game_state = None
        self.frame_reader = FrameReader()
        # Only the reader thread reconnects the port.
        # lock order: read_lock, then e_stop_lock, then write_lock
        self.read_lock = threading.Lock()    # held while reading, so stop() never closes a port during a read
        self.e_stop_lock = threading.Lock()
        self.write_lock = threading.Lock()
        self.is_e_stop_pending = False       # an e_stop that could not be sent; goes first after reconnecting
        self.failed_port = None              # the port a read or write failed on; never used again, the reader reconnects it
        self.spec_lock = threading.Lock()    # held while a spec is built and published (publish_spec)
        self.running = False
        self.stop_event = threading.Event()  # wakes the reader and the Settings resend when the bridge stops
        self.port_lost = False
        self.last_packet_s = None            # monotonic time of the last complete packet; None until the board sent one
        self.serial_thread = None
        self.settings_thread = None
        self.inject_path = inject_path
        self.inject_cfg = self._load_inject_cfg(inject_path) if inject_path is not None else None
        self.inject_thread = None
        self.platform_variables = {}
        self.glove_variables = {}

        for key in topics.VARIABLES["platform"]:
            self.platform_variables[key] = VARIABLES_range[key]["default"]

        for key in topics.VARIABLES["glove"]:
            self.glove_variables[key] = VARIABLES_range[key]["default"]

    def start(self) -> None:
        """Subscribe, publish both variables_specs, start the serial reader and the Settings resend threads."""
        self.mqtt_handler.subscribe_topics()
        self.send_settings()
        self.publish_spec("platform")
        self.publish_spec("glove")

        self.running = True
        self.stop_event.clear()
        self.serial_thread = threading.Thread(target=self._read_loop, daemon=True)
        self.serial_thread.start()
        self.settings_thread = threading.Thread(target=self._resend_settings_loop, daemon=True)
        self.settings_thread.start()
        if self.inject_path is not None:
            self.inject_thread = threading.Thread(target=self._inject_glove_loop, daemon=True)
            self.inject_thread.start()

    def stop(self) -> None:
        self.running = False
        self.stop_event.set()
        for thread in (self.serial_thread, self.settings_thread, self.inject_thread):
            if thread is not None:
                thread.join(timeout=1.0)
        self._close_port(self.serial_port)

    def _resend_settings_loop(self) -> None:
        """Send Settings every SETTINGS_RESEND_INTERVAL_S, so an ESP32 that restarted gets its settings back."""
        while not self.stop_event.wait(SETTINGS_RESEND_INTERVAL_S):
            self.send_settings()

    def reopen_serial_port(self) -> bool:
        """Open the bridge's port again after a serial loss. Returns False if it cannot be opened.
        Called only by the reader thread. The old handle is closed first, or Windows answers
        "Access is denied" and Linux may give the board another name."""
        self._close_port(self.serial_port)

        try:
            port = open_serial_port(self.serial_port.port)
        except (serial.SerialException, OSError):
            return False  # the reader already said the port is lost

        with self.read_lock, self.e_stop_lock, self.write_lock:  # nothing is read or written while the port is swapped
            self.serial_port = port
            self.frame_reader = FrameReader()  # drop a half frame from the old port
            self._send_saved_e_stop()

        self.send_settings()
        return True

    def _close_port(self, port) -> None:
        """Close a port, never during a read."""
        with self.read_lock:
            try:
                port.close()
            except (serial.SerialException, OSError):
                pass  # a lost port may fail to close; it is replaced either way

    def _send_saved_e_stop(self) -> None:
        """A saved e_stop is the first packet after reconnecting (HostState does not replace it). The caller holds
        e_stop_lock and write_lock while it swaps the port, so no other packet can go first."""
        if not self.is_e_stop_pending:
            return
        if not self._write_packet("Command", {"cmd": "e_stop"}):
            return  # the port failed again: it stays pending and goes first after the next reconnect
        self.is_e_stop_pending = False
        log.warning("sent the saved e_stop after reconnecting")

    # ---- ESP32 -> bus
    def handle_serial_message(self, payload: bytes) -> None:
        """unpack('serial', payload) -> PlatformState / GloveDataFwd / GloveStatusFwd -> mqtt."""
        try:
            name, fields = unpack("serial", payload)
        except ValueError:
            log.warning("unknown packet type or wrong size")
            return

        if name == "PlatformState":
            self.mqtt_handler.publish_platform_state(fields)
        elif name == "GloveDataFwd":
            self.mqtt_handler.publish_glove_state(fields)
        elif name == "GloveStatusFwd":
            self.mqtt_handler.update_glove_status(fields)

    def validate_variable(self, key: str, value: object) -> object:
        """Returns the value to use, or None to drop it (IF-07).
        Numbers out of range are clamped to min / max; wrong types, NaN and infinity are dropped."""
        range_info = VARIABLES_range.get(key)
        if range_info is None: return None

        if not fits_type(value, range_info["type"]):
            return None

        if range_info["type"] in ("int", "float"):
            # only floats can be NaN or infinite; isfinite() on a very large int would raise OverflowError
            if isinstance(value, float) and not isfinite(value):
                return None
            if range_info["min"] is not None and value < range_info["min"]:
                value = range_info["min"]
            if range_info["max"] is not None and value > range_info["max"]:
                value = range_info["max"]

        try:
            return PYTHON_TYPES[range_info["type"]](value)  # Convert to the correct type (e.g., float to int if needed)
        except (OverflowError, ValueError):
            return None  # e.g. an int too large for a float when the variable has no max

    def fits_settings_packet(self, name: str, value: object) -> bool:
        """A value that can't be packed (e.g. 1e39 in a float32) would make every later Settings
        packet fail, so it is never saved."""
        fields = {**self.platform_variables, **self.glove_variables, name: value}
        try:
            pack("serial", "Settings", fields)
        except (struct.error, OverflowError):
            return False
        return True

    def send_settings(self) -> None:
        """Send Settings packet with the current platform_variables and glove_variables.
        The values are read under write_lock, so a packet built earlier (e.g. by the resend thread)
        is never written after a newer one."""
        with self.write_lock:
            fields = {**self.platform_variables, **self.glove_variables}
            self._write_packet("Settings", fields)

    def publish_spec(self, key: str) -> None:
        """Publish the variables_spec of 'platform' or 'glove' with the current values. Built and published
        under spec_lock: start() and the MQTT thread both publish, and an older spec must never come last."""
        values = self.platform_variables if key == "platform" else self.glove_variables
        with self.spec_lock:
            self.mqtt_handler.publish_variables_spec(key, values)

    # ---- bus -> ESP32
    def handle_mqtt_message(self, topic: str, msg: dict) -> None:
        """Dispatch by topic:
           game/state          -> remember it, send HostState(state, mode) if it is fresh
           ai|control/target_tilt -> if passes_gate(): send TargetTilt
           game/warning        -> send Warning, only in glove mode and with a fresh game/state
           cs/command          -> send_command(): only e_stop / clear_e_stop / calibrate_glove
           cs/variables/<key>  -> update_variables(): clamp into that key's values, send Settings if changed, republish its spec"""

        if topic == topics.GAME_STATE:
            self.game_state = msg
            # a retained game/state from an old run can say playing / glove; it must not look like a live game
            if self.is_game_state_fresh(now_s()):
                self.send_packet("HostState", {"state": msg["state"], "mode": msg["mode"]})

        elif topic in (topics.AI_TARGET_TILT, topics.CONTROL_TARGET_TILT):
            if self.passes_gate(topic, msg, now_s()):
                self.send_packet("TargetTilt", {"target_tilt_x_deg": msg["target_tilt_x_deg"], "target_tilt_y_deg": msg["target_tilt_y_deg"]})

        elif topic == topics.GAME_WARNING:
            if self.is_game_state_fresh(now_s()) and self.game_state.get("mode") == "glove":
                self.send_packet("Warning", {"kind": msg["kind"], "intensity_pct": int(round(msg["intensity_pct"]))})

        elif topic == topics.CS_COMMAND:
            self.send_command(msg["cmd"])

        elif topic == topics.cs_variables("platform"):
            self.update_variables("platform", self.platform_variables, msg)

        elif topic == topics.cs_variables("glove"):
            self.update_variables("glove", self.glove_variables, msg)

    def send_command(self, cmd: str) -> None:
        """Send e_stop / clear_e_stop / calibrate_glove. An e_stop that can't be sent is saved and
        goes first after reconnecting. A clear_e_stop is never saved and never cancels a saved e_stop."""
        if cmd not in ("e_stop", "clear_e_stop", "calibrate_glove"):
            return
        if cmd != "e_stop":
            self.send_packet("Command", {"cmd": cmd})
            return

        # e_stop_lock: the reader must not swap the port between a failed send and setting is_e_stop_pending,
        # or the new port would not get the e_stop
        with self.e_stop_lock:
            if not self.send_packet("Command", {"cmd": "e_stop"}):
                self.is_e_stop_pending = True
                log.warning("e_stop not sent, the serial port is not available; it is sent first after reconnecting")
                return
            self.is_e_stop_pending = False

    def update_variables(self, key: str, current: dict, msg: dict) -> None:
        """Apply the values from cs/variables/<key> to that key's variables only.
        Numbers out of range are clamped (IF-07); values that can't be used are dropped.
        Settings goes to the ESP32 only when a value changed, and only once.
        The spec is republished even when nothing changed: the Control Station shows a
        value only when variables_spec reports it (E.5), so it shows the clamped value,
        and a dropped value snaps back."""
        settings_changed = False
        for name in topics.VARIABLES[key]:
            if name not in msg: continue
            validated_value = self.validate_variable(name, msg[name])
            if validated_value is None or validated_value == current[name]: continue
            if not self.fits_settings_packet(name, validated_value): continue

            current[name] = validated_value
            settings_changed = True

        if settings_changed:
            self.send_settings()

        self.publish_spec(key)

    def is_game_state_fresh(self, now: float) -> bool:
        """IF-02: game/state counts only while it is less than GAME_STATE_MAX_AGE_MS old."""
        if self.game_state is None:
            return False
        return age_s(self.game_state, now) < topics.GAME_STATE_MAX_AGE_MS / 1000

    def passes_gate(self, topic: str, msg: dict, now: float) -> bool:
        """IF-02 gate: game/state < GAME_STATE_MAX_AGE_MS old, state == playing,
        mode matches the topic (ai / simple), msg maze_id == game/state maze_id."""
        # writer = replay never gets here: Bus.subscribe drops replay messages (accept_replay=False)
        if not self.is_game_state_fresh(now):
            return False

        if self.game_state.get("state") != "playing":
            return False

        expected_mode = "ai" if topic == topics.AI_TARGET_TILT else "simple"
        if self.game_state["mode"] != expected_mode:
            return False

        maze_id = self.game_state.get("maze_id")
        if maze_id is None or msg.get("maze_id") != maze_id:
            return False

        x, y = msg["target_tilt_x_deg"], msg["target_tilt_y_deg"]
        if not (isfinite(x) and isfinite(y)):
            return False

        return True

    def send_packet(self, name: str, fields: dict) -> bool:
        """pack + frame + write, under write_lock. Returns False if the packet did not reach the port."""
        with self.write_lock:
            return self._write_packet(name, fields)

    def _write_packet(self, name: str, fields: dict) -> bool:
        """pack + frame + write. The caller holds write_lock. Returns False if the packet did not reach the port."""
        data = frame(pack("serial", name, fields))
        port = self.serial_port
        if port is self.failed_port:
            return False  # waiting for the reader to reconnect this port
        try:
            port.write(data)
            return True
        except (serial.SerialException, OSError):
            # port lost, or a stuck write hit write_timeout: the reader reconnects this port
            self.failed_port = port
            log.debug("dropped %s, serial port not available", name)
            return False

    def _reconnect(self) -> None:
        """Called by the reader after a failed read or write: retries the same port until it is back or stop()."""
        if not self.port_lost:
            self.port_lost = True
            log.warning("serial port %s lost, reconnecting", self.serial_port.port)

        if self.stop_event.wait(RECONNECT_INTERVAL_S):
            return  # the bridge is stopping

        if self.reopen_serial_port():
            self.port_lost = False
            if self.last_packet_s is not None:
                self.last_packet_s = time.monotonic()  # the new port gets the full SILENT_PORT_TIMEOUT_S
            log.info("serial port %s reconnected", self.serial_port.port)

    def _is_port_silent(self) -> bool:
        """True if the board sent packets before, but none for SILENT_PORT_TIMEOUT_S. Reader thread only."""
        return self.last_packet_s is not None and time.monotonic() - self.last_packet_s >= SILENT_PORT_TIMEOUT_S

    def _read_loop(self) -> None:
        """Reconnect a failed port, otherwise read from the port, feed the frame reader and handle complete frames."""
        while self.running:
            port = self.serial_port
            if port is self.failed_port:
                # also after a failed retry: the old handle is closed then, and on Linux
                # in_waiting on a closed port raises TypeError instead of a SerialException
                self._reconnect()
                continue

            try:
                with self.read_lock:
                    data = port.read(port.in_waiting or 1)
                    frame_reader = self.frame_reader
            except (serial.SerialException, OSError):
                # OSError: on Linux, in_waiting raises it when the board is unplugged
                self.failed_port = port  # never read this handle again; the next pass reconnects it
                continue

            # FrameReader yields only complete, CRC-checked payloads
            payloads = list(frame_reader.feed(data))
            if payloads:
                self.last_packet_s = time.monotonic()
            elif self._is_port_silent():
                log.warning("no packet from the ESP32 for %.0f s, opening the port again", SILENT_PORT_TIMEOUT_S)
                self.failed_port = port
                continue

            for payload in payloads:
                try:
                    self.handle_serial_message(payload)
                except Exception:
                    log.exception("dropped a serial packet")

    @staticmethod
    def _load_inject_cfg(path: Path) -> dict:
        cfg = json.loads(Path(path).read_text(encoding="utf-8"))
        rate_hz = float(cfg["sample_rate_hz"])
        if not isfinite(rate_hz) or rate_hz <= 0.0:
            raise ValueError(f"inject sample_rate_hz must be > 0, got {rate_hz}")
        if not isinstance(cfg.get("steps"), list) or not cfg["steps"]:
            raise ValueError("inject steps must be a non-empty list")
        return cfg

    def _inject_glove_loop(self) -> None:
        """Test-only (A-T2): wait for a fresh playing/glove game/state, then stream InjectGloveData."""
        cfg = self.inject_cfg
        period_s = 1.0 / float(cfg["sample_rate_hz"])
        while not self.stop_event.is_set():
            if (
                self.is_game_state_fresh(now_s())
                and self.game_state.get("state") == "playing"
                and self.game_state.get("mode") == "glove"
            ):
                break
            self.stop_event.wait(0.02)

        seq = 0
        for step in cfg["steps"]:
            deadline = time.monotonic() + float(step["hold_s"])
            hx = float(step["hand_tilt_x_deg"])
            hy = float(step["hand_tilt_y_deg"])
            while not self.stop_event.is_set():
                self.send_packet(
                    "InjectGloveData",
                    {
                        "seq": seq & 0xFFFF,
                        "hand_tilt_x_deg": hx,
                        "hand_tilt_y_deg": hy,
                        "ax_m_s2": 0.0,
                        "ay_m_s2": 0.0,
                        "az_m_s2": 9.81,
                        "gx_deg_s": 0.0,
                        "gy_deg_s": 0.0,
                        "gz_deg_s": 0.0,
                        "is_calibrated": True,
                    },
                )
                seq += 1
                remaining = deadline - time.monotonic()
                if remaining <= 0.0:
                    break
                self.stop_event.wait(min(period_s, remaining))
