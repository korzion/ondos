import sys

import serial
import time
import argparse
import logging
from pathlib import Path
from serial.tools import list_ports
from shared.bus import Bus
from shared import topics
from .bridge_config import DEFAULT_CONFIG_PATH, ConfigError, choose_serial_port
from .platform_bridge import PlatformBridge, open_serial_port

logging.basicConfig(level=logging.INFO)

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="Bridge between ESP32 and MQTT bus.")
    parser.add_argument("--port", type=str, help="Serial port of the ESP32 for this run, e.g. COM5 or loop:// for testing "
                                                 "(default: serial_port from the configuration file)")
    parser.add_argument("--config", type=Path, default=DEFAULT_CONFIG_PATH, help="Bridge configuration file (default: %(default)s)")
    parser.add_argument("--broker-host", type=str, default=topics.BROKER_HOST, help="MQTT broker address (default: %(default)s)")
    parser.add_argument("--broker-port", type=int, default=topics.BROKER_TCP_PORT, help="MQTT broker TCP port (default: %(default)s)")
    parser.add_argument("--inject", type=Path, default=None, help="Test-only: path to A-T2 glove_data.json to inject as InjectGloveData over serial")
    args = parser.parse_args()

    try:
        port_name = choose_serial_port(args.port, args.config)
    except ConfigError as error:
        print(f"Cannot read the serial port: {error}")
        sys.exit(1)

    try:
        port = open_serial_port(port_name)
    except (serial.SerialException, OSError):
        print(f"Cannot open {port_name}. Ports found: {[p.device for p in list_ports.comports()]}")
        sys.exit(1)

    bus = Bus("bridge", host=args.broker_host, port=args.broker_port)
    try:
        bus.connect()
    except OSError:  # ConnectionError (no answer in time) and ConnectionRefusedError are both OSError
        print(f"No MQTT broker at {args.broker_host}:{args.broker_port}. "
              f"Start it from the repository root with: mosquitto -c shared/bus/mosquitto.conf")
        port.close()
        sys.exit(1)

    bridge = PlatformBridge(port, bus, inject_path=args.inject)
    bridge.start()

    try:
        while True:
            time.sleep(1)
    except KeyboardInterrupt:
        bridge.stop()
        bus.close()
