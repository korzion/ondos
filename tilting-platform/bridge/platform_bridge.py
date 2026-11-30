from shared.protocol.packets import pack, unpack
from shared.protocol.framing import frame, FrameReader
from shared.bus import Bus, now_s
from shared import topics
from .mqtt_handler import MQTTHandler
import threading
import serial


class PlatformBridge:
    """A.5 PlatformBridge: start(), handleSerialMessage(), handleMQTTMessage()."""

    def __init__(self, serial_port, bus: Bus):
        self.serial_port = serial_port
        self.mqtt_handler = MQTTHandler(bus, self.handle_mqtt_message)
        self.game_state = None
        self.frame_reader = FrameReader()
        self.write_lock = threading.Lock()

    def start(self) -> None:
        """Subscribe, publish both variables_specs, start the serial reader thread."""
        self.mqtt_handler.subscribe_topics()

    def stop(self) -> None: ...

    # ---- ESP32 -> bus
    def handle_serial_message(self, payload: bytes) -> None:
        """unpack('serial', payload) -> PlatformState / GloveDataFwd / GloveStatusFwd -> mqtt."""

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
            # merge into current values, send Settings, republish spec
            pass


    def passes_gate(self, topic: str, msg: dict, now_s: float) -> bool:
        """IF-02 gate: game/state < GAME_STATE_MAX_AGE_MS old, state == playing,
        mode matches the topic (ai / simple), msg maze_id == game/state maze_id."""
        return True  # TODO: implement the gate logic   

    def send_packet(self, name: str, fields: dict) -> None:
        """pack + frame + write, under a lock."""
        with self.write_lock:
            self.serial_port.write(frame(pack("serial", name, fields)))