from math import isfinite

from shared.protocol.packets import pack, unpack
from shared.protocol.framing import frame, FrameReader
from shared.bus import Bus, now_s
from shared import topics
from .mqtt_handler import MQTTHandler
import threading
import serial

VARIABLES_range = {
#    Variable	Default	Hard limit in firmware
    "max_tilt_deg":	            { "type": float, "min": 0.0, "max": 15.0, "default": 12.0},
    "max_tilt_speed_deg_s":	    {"type": float, "min": 0.0, "max": 120.0, "default": 60.0},
    "glove_gain":	            {"type": float, "min": 0, "max": None, "default": 1.0},
    "glove_deadzone_deg":	    {"type": float, "min": 0, "max": None, "default": 1.5},
    "is_vibration_enabled":	    {"type": bool, "min": None, "max": None, "default": True},
    "vibration_intensity_pct":	{"type": int, "min": 0, "max": 100, "default": 100},
    "filter_strength":	        {"type": float, "min": None, "max": None, "default": 1.0}, # TODO: Ask the team if this is the correct default value for filter_strength
    "serial_port":	            {"type": str, "min": None, "max": None, "default": None},
}

def fits_type(value, wanted) -> bool:
    if isinstance(value, bool):           # bool first: True is also an int in Python
        return wanted is bool
    if wanted is float:
        return isinstance(value, (int, float))
    if wanted is int:
        return isinstance(value, int) or (isinstance(value, float) and value.is_integer())
    return isinstance(value, wanted)

class PlatformBridge:
    """A.5 PlatformBridge: start(), handleSerialMessage(), handleMQTTMessage()."""

    def __init__(self, serial_port, bus: Bus):
        self.serial_port = serial_port
        self.mqtt_handler = MQTTHandler(bus, self.handle_mqtt_message)
        self.game_state = None
        self.frame_reader = FrameReader()
        self.write_lock = threading.Lock()
        self.platform_variables = {}
        self.glove_variables = {}

        for key in topics.VARIABLES["platform"]:
            self.platform_variables[key] = VARIABLES_range[key]["default"]

        for key in topics.VARIABLES["glove"]:
            self.glove_variables[key] = VARIABLES_range[key]["default"]

    def start(self) -> None:
        """Subscribe, publish both variables_specs, start the serial reader thread."""
        self.mqtt_handler.subscribe_topics()
        self.send_settings()

    def stop(self) -> None: ...

    # ---- ESP32 -> bus
    def handle_serial_message(self, payload: bytes) -> None:
        """unpack('serial', payload) -> PlatformState / GloveDataFwd / GloveStatusFwd -> mqtt."""

    def validate_variable(self, key: str, value: object) -> object:
        """Check that the values are within the allowed ranges for 'platform' or 'glove'."""
        range_info = VARIABLES_range.get(key)
        if range_info is None: return None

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
           cs/variables/*      -> merge into current values, send Settings, republish spec"""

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

        elif topic in (topics.cs_variables("platform"), topics.cs_variables("glove")):
            for key in topics.VARIABLES["platform"]:
                if key not in msg: continue
                validated_value = self.validate_variable(key, msg[key])
                if validated_value is not None:
                    self.platform_variables[key] = validated_value

            for key in topics.VARIABLES["glove"]:
                if key not in msg: continue
                validated_value = self.validate_variable(key, msg[key])
                if validated_value is not None:
                    self.glove_variables[key] = validated_value

            self.send_settings()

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
            self.serial_port.write(frame(pack("serial", name, fields)))