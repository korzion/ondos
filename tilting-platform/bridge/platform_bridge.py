import threading
import serial
import logging

from serial.tools import list_ports
from math import isfinite
from shared.protocol.packets import pack, unpack
from shared.protocol.framing import frame, FrameReader
from shared.bus import Bus, now_s
from shared import topics
from .mqtt_handler import MQTTHandler
from .variables import VARIABLES_range, fits_type, SERIAL_BAUD

log = logging.getLogger("ondos.bridge")

RECONNECT_INTERVAL_S = 1.0  # A.8: after a serial connection loss, retry the port about once a second

class PlatformBridge:
    """A.5 PlatformBridge: start(), handleSerialMessage(), handleMQTTMessage()."""

    def __init__(self, serial_port, bus: Bus):
        self.serial_port = serial_port
        self.mqtt_handler = MQTTHandler(bus, self.handle_mqtt_message)
        self.game_state = None
        self.frame_reader = FrameReader()
        self.write_lock = threading.Lock()
        self.running = False
        self.stop_event = threading.Event()  # wakes the reader from a reconnect wait when the bridge stops
        self.port_lost = False
        self.serial_thread = None
        self.platform_variables = {}
        self.glove_variables = {}

        for key in topics.VARIABLES["platform"]:
            self.platform_variables[key] = VARIABLES_range[key]["default"]

        for key in topics.VARIABLES["glove"]:
            self.glove_variables[key] = VARIABLES_range[key]["default"]

        self.platform_variables["serial_port"] = serial_port.port

    def start(self) -> None:
        """Subscribe, publish both variables_specs, start the serial reader thread."""
        self.mqtt_handler.subscribe_topics()
        self.send_settings()
        self.mqtt_handler.publish_variables_spec("platform", self.platform_variables)
        self.mqtt_handler.publish_variables_spec("glove", self.glove_variables)

        self.running = True
        self.stop_event.clear()
        self.serial_thread = threading.Thread(target=self._read_loop, daemon=True)
        self.serial_thread.start()

    def stop(self) -> None:
        self.running = False
        self.stop_event.set()
        if self.serial_thread is not None:
            self.serial_thread.join(timeout=1.0)
        self.serial_port.close()

    def reopen_serial_port(self, new_port: str) -> bool:
        """Switch to another serial port while running. Returns False and keeps the old port if the new one cannot be opened."""
        try:
            port = serial.serial_for_url(new_port, baudrate=SERIAL_BAUD, timeout=0.1)  # open first: on failure the old port stays
        except serial.SerialException:
            if not self.port_lost:  # while reconnecting, the reader already said the port is lost
                log.warning("cannot open serial port %s, staying on %s", new_port, self.serial_port.port)
            return False

        with self.write_lock:  # no packet is written while the port is swapped
            old_port = self.serial_port
            self.serial_port = port
            self.frame_reader = FrameReader()  # drop a half frame from the old port

        try:
            old_port.close()  # the reader's next read moves to the new port by itself
        except serial.SerialException:
            pass  # a lost port may fail to close; it is replaced either way
        if old_port.port != new_port:
            log.info("serial port switched from %s to %s", old_port.port, new_port)
        self.send_settings()  # the ESP32 on the new port gets the current values
        return True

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
        """Check that the values are within the allowed ranges for 'platform' or 'glove'."""
        range_info = VARIABLES_range.get(key)
        if range_info is None: return None

        if key == "serial_port":
            available_ports = [p.device for p in list_ports.comports()]
            if isinstance(value, str) and value in available_ports:
                return value
            else:
                return None

        if not fits_type(value, range_info["type"]):
            return None

        if range_info["type"] in (int, float):
            if not isfinite(value):
                return None
            if range_info["min"] is not None and value < range_info["min"]:
                return None
            if range_info["max"] is not None and value > range_info["max"]:
                return None

        return range_info["type"](value)  # Convert to the correct type (e.g., float to int if needed)

    def send_settings(self) -> None:
        """Send Settings packet with the current platform_variables and glove_variables."""
        fields = {**self.platform_variables, **self.glove_variables}
        self.send_packet("Settings", fields)


    # ---- bus -> ESP32
    def handle_mqtt_message(self, topic: str, msg: dict) -> None:
        """Dispatch by topic:
           game/state          -> remember it, send HostState(state, mode)
           ai|control/target_tilt -> if passes_gate(): send TargetTilt
           game/warning        -> send Warning, only in glove mode
           cs/command          -> send Command, only for e_stop / clear_e_stop / calibrate_glove
           cs/variables/<key>  -> update_variables(): merge into that key's values, send Settings if changed, republish its spec"""

        if topic == topics.GAME_STATE:
            self.game_state = msg
            self.send_packet("HostState", {"state": msg["state"], "mode": msg["mode"]})

        elif topic in (topics.AI_TARGET_TILT, topics.CONTROL_TARGET_TILT):
            if self.passes_gate(topic, msg, now_s()):
                self.send_packet("TargetTilt", {"target_tilt_x_deg": msg["target_tilt_x_deg"], "target_tilt_y_deg": msg["target_tilt_y_deg"]})

        elif topic == topics.GAME_WARNING:
            if self.game_state:
                if self.game_state.get("mode") == "glove":
                    self.send_packet("Warning", {"kind": msg["kind"], "intensity_pct": int(round(msg["intensity_pct"]))})

        elif topic == topics.CS_COMMAND:
            if msg["cmd"] in ("e_stop", "clear_e_stop", "calibrate_glove"):
                self.send_packet("Command", {"cmd": msg["cmd"]})

        elif topic == topics.cs_variables("platform"):
            self.update_variables("platform", self.platform_variables, msg)

        elif topic == topics.cs_variables("glove"):
            self.update_variables("glove", self.glove_variables, msg)

    def update_variables(self, key: str, current: dict, msg: dict) -> None:
        """Apply the valid values from cs/variables/<key> to that key's variables only.
        Settings goes to the ESP32 only when a value changed, and only once.
        The spec is republished even when nothing changed: the Control Station shows a
        value only when variables_spec reports it (E.5), so a rejected value snaps back."""
        settings_changed = False
        for name in topics.VARIABLES[key]:
            if name == "serial_port" or name not in msg: continue
            validated_value = self.validate_variable(name, msg[name])
            if validated_value is None or validated_value == current[name]: continue

            current[name] = validated_value
            settings_changed = True

        # after the values: a port switch sends Settings with the new values to the new port
        port_switched = key == "platform" and "serial_port" in msg and self.switch_serial_port(msg["serial_port"])

        if settings_changed and not port_switched:
            self.send_settings()

        self.mqtt_handler.publish_variables_spec(key, current)

    def switch_serial_port(self, requested: object) -> bool:
        """serial_port is not sent to the ESP32: it is the port the bridge itself uses.
        Returns True only if the bridge moved to another port."""
        new_port = self.validate_variable("serial_port", requested)
        if new_port is None or new_port == self.platform_variables["serial_port"]:
            return False
        if not self.reopen_serial_port(new_port):
            return False

        self.platform_variables["serial_port"] = new_port
        return True

    def passes_gate(self, topic: str, msg: dict, now: float) -> bool:
        """IF-02 gate: game/state < GAME_STATE_MAX_AGE_MS old, state == playing,
        mode matches the topic (ai / simple), msg maze_id == game/state maze_id."""
        # writer = replay never gets here: Bus.subscribe drops replay messages (accept_replay=False)
        if self.game_state is None:
            return False

        if now - self.game_state.get("timestamp_s", 0) >= topics.GAME_STATE_MAX_AGE_MS / 1000:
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

    def send_packet(self, name: str, fields: dict) -> None:
        """pack + frame + write, under a lock."""
        with self.write_lock:
            try:
                self.serial_port.write(frame(pack("serial", name, fields)))
            except serial.SerialException:
                # port lost: nobody to send to; the reader reconnects and the ESP32 gets a fresh HostState after
                log.debug("dropped %s, serial port not available", name)

    def _reconnect(self) -> None:
        """Called by the reader after a failed read: retries the same port until it is back or the bridge stops."""
        failed_port = self.serial_port
        if not self.port_lost:
            self.port_lost = True
            log.warning("serial port %s lost, reconnecting", failed_port.port)

        if self.stop_event.wait(RECONNECT_INTERVAL_S):
            return  # the bridge is stopping

        if self.serial_port is not failed_port:  # serial_port was changed to another port meanwhile
            self.port_lost = False
            return

        if self.reopen_serial_port(self.platform_variables["serial_port"]):
            self.port_lost = False
            log.info("serial port %s reconnected", self.platform_variables["serial_port"])

    def _read_loop(self) -> None:
        """Read from the serial port, feed the frame reader, and handle complete frames."""
        while self.running:
            try:
                data = self.serial_port.read(self.serial_port.in_waiting or 1)
            except serial.SerialException:
                self._reconnect()
                continue

            # FrameReader yields only complete, CRC-checked payloads
            for payload in self.frame_reader.feed(data):
                try:
                    self.handle_serial_message(payload)
                except Exception as e:
                    log.exception(f"dropped a serial packet")
