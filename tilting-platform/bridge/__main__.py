import sys

import serial
import time
import argparse
import logging
from serial.tools import list_ports
from shared.bus import Bus
from shared import topics
from .platform_bridge import PlatformBridge
from .variables import SERIAL_BAUD

logging.basicConfig(level=logging.INFO)

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="Bridge between ESP32 and MQTT bus.")
    parser.add_argument("--port", type=str, required=True, help="Serial port of the ESP32, e.g. COM5 or loop:// for testing")
    parser.add_argument("--broker-host", type=str, default=topics.BROKER_HOST, help="MQTT broker address (default: %(default)s)")
    parser.add_argument("--broker-port", type=int, default=topics.BROKER_TCP_PORT, help="MQTT broker TCP port (default: %(default)s)")
    args = parser.parse_args()

    if args.port is None:
        print("No port provided.")
        sys.exit(1)

    try:
        port = serial.serial_for_url(args.port, baudrate=SERIAL_BAUD, timeout=0.1)
    except serial.SerialException:
        print(f"Cannot open {args.port}. Ports found: {[p.device for p in list_ports.comports()]}")
        sys.exit(1)

    bus = Bus("bridge", host=args.broker_host, port=args.broker_port)
    bus.connect()

    bridge = PlatformBridge(port, bus)
    bridge.start()

    try:
        while True:
            time.sleep(1)
    except KeyboardInterrupt:
        bridge.stop()
        bus.close()