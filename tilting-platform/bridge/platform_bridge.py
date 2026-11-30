from shared.protocol.packets import pack, unpack
from shared.protocol.framing import frame, FrameReader
from shared.bus import now_s
from shared import topics
from .mqtt_handler import MQTTHandler
import threading
import serial


class PlatformBridge:
    """A.5 PlatformBridge: start(), handleSerialMessage(), handleMQTTMessage()."""

    def __init__(self, serial_port, mqtt: MQTTHandler): ...
        # serial_port is passed in, so tests can hand it a fake (loop://)

    def start(self) -> None:
        """Subscribe, publish both variables_specs, start the serial reader thread."""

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

    def passes_gate(self, topic: str, msg: dict, now_s: float) -> bool:
        """IF-02 gate: game/state < GAME_STATE_MAX_AGE_MS old, state == playing,
        mode matches the topic (ai / simple), msg maze_id == game/state maze_id."""

    def send_packet(self, name: str, fields: dict) -> None:
        """pack + frame + write, under a lock."""