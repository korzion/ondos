"""Bridge configuration file (A.8): the serial port the bridge starts on.

The port differs from laptop to laptop (COM5, /dev/ttyUSB0, ...), so it lives in config/bridge_config.json,
not in the code. --port overrides it for one run.
"""
import json
from pathlib import Path

DEFAULT_CONFIG_PATH = Path(__file__).resolve().parent / "config" / "bridge_config.json"


class ConfigError(ValueError):
    """The configuration file is missing, unreadable, or has no usable serial_port."""


def read_serial_port(config_path: Path) -> str:
    """Return serial_port from the configuration file."""
    try:
        config = json.loads(Path(config_path).read_text(encoding="utf-8"))
    except FileNotFoundError:
        raise ConfigError(f"{config_path}: file not found") from None
    except UnicodeDecodeError:
        raise ConfigError(f"{config_path}: not a UTF-8 text file") from None
    except json.JSONDecodeError as error:
        raise ConfigError(f"{config_path}: not valid JSON ({error})") from None

    serial_port = config.get("serial_port") if isinstance(config, dict) else None
    if not isinstance(serial_port, str) or not serial_port:
        raise ConfigError(f"{config_path}: serial_port must be a port name, e.g. \"COM5\" or \"/dev/ttyUSB0\"")
    return serial_port


def choose_serial_port(port_arg: str | None, config_path: Path) -> str:
    """--port wins for this run; without it, the port comes from the configuration file."""
    if port_arg is not None:
        return port_arg
    return read_serial_port(config_path)
