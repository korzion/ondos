from shared.bus import Bus, now_s
from shared import topics
from typing import Callable

class MQTTHandler:
    """A.5 MQTTHandler: publishState(), subscribeTopics(), publishVariablesSpec()."""

    def __init__(self, bus: Bus, on_message: Callable[[str, dict], None]): ...

    def subscribe_topics(self) -> None:
        """Subscribe to game/state, game/warning, ai/target_tilt, control/target_tilt,
        cs/command, cs/variables/platform, cs/variables/glove -> on_message(topic, msg)."""

    def publish_platform_state(self, fields: dict) -> None:
        """PlatformState packet fields -> platform/state (nearly 1:1)."""

    def publish_glove_state(self, glove_data: dict) -> None:
        """GloveDataFwd + the latest GloveStatusFwd + is_connected -> glove/state."""

    def update_glove_status(self, fields: dict) -> None:
        """Remember battery_pct and firmware_version (1 Hz) for the next glove/state."""

    def publish_variables_spec(self, key: str, values: dict) -> None:
        """IF-07 spec for 'platform' or 'glove', retained. On start and on every change."""