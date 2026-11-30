from serial.tools import list_ports
from shared.bus import Bus, now_s
from shared import topics
from typing import Callable
from .variables import VARIABLES_range


class MQTTHandler:
    """A.5 MQTTHandler: publishState(), subscribeTopics(), publishVariablesSpec()."""

    def __init__(self, bus: Bus, on_message: Callable[[str, dict], None]):
        self.bus = bus
        self.on_message = on_message
        self.glove_status = {"battery_pct": 0, "firmware_version": 0}

    def _deliver(self, topic, msg, t_recv_s):
        self.on_message(topic, msg)

    def subscribe_topics(self) -> None:
        """Subscribe to game/state, game/warning, ai/target_tilt, control/target_tilt,
        cs/command, cs/variables/platform, cs/variables/glove -> on_message(topic, msg)."""
        self.bus.subscribe(topics.GAME_STATE, self._deliver)
        self.bus.subscribe(topics.GAME_WARNING, self._deliver)
        self.bus.subscribe(topics.AI_TARGET_TILT, self._deliver)
        self.bus.subscribe(topics.CONTROL_TARGET_TILT, self._deliver)
        self.bus.subscribe(topics.CS_COMMAND, self._deliver)
        self.bus.subscribe(topics.cs_variables("platform"), self._deliver)
        self.bus.subscribe(topics.cs_variables("glove"), self._deliver)

    def publish_platform_state(self, fields: dict) -> None:
        """PlatformState packet fields -> platform/state (nearly 1:1)."""
        self.bus.publish(topics.PLATFORM_STATE, fields)

    def publish_glove_state(self, glove_data: dict) -> None:
        """GloveDataFwd + the latest GloveStatusFwd + is_connected -> glove/state."""
        data = {k: v for k, v in glove_data.items() if k != "seq"}
        fields = {**data, **self.glove_status, "is_connected": True}
        self.bus.publish(topics.GLOVE_STATE, fields)

    def update_glove_status(self, fields: dict) -> None:
        """Remember battery_pct and firmware_version (1 Hz) for the next glove/state."""
        self.glove_status["battery_pct"] = fields["battery_pct"]
        self.glove_status["firmware_version"] = fields["firmware_version"]

    def publish_variables_spec(self, key: str, values: dict) -> None:
        """IF-07 spec for 'platform' or 'glove', retained. On start and on every change."""
        fields = {"variables": []}
        for field, value in values.items():
            ports = [p.device for p in list_ports.comports()] if field == "serial_port" else None
            if field == "serial_port" and value not in ports:
                ports.insert(0, value)  # the current port (or loop://) must be one of the choices

            variable = {
                "name": field,
                "value": value,
                "default": value if field == "serial_port" else VARIABLES_range[field]["default"],
                "min": VARIABLES_range[field]["min"],
                "max": VARIABLES_range[field]["max"],
                "step": VARIABLES_range[field]["step"],
                "choices": ports if field == "serial_port" else VARIABLES_range[field]["choices"],
                "is_live": VARIABLES_range[field]["is_live"],
                "description": VARIABLES_range[field]["description"],
            }
            fields["variables"].append(variable)

        self.bus.publish(topics.variables_spec(key), fields)
