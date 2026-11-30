from shared.bus import Bus
from .platform_bridge import PlatformBridge
import serial
import time
if __name__ == "__main__":
    bus = Bus("bridge")
    bus.connect()

    port = serial.serial_for_url("loop://", timeout=0.1)
    bridge = PlatformBridge(port, bus)
    bridge.start()

    try:
        while True:
            time.sleep(1)
    except KeyboardInterrupt:
        bridge.stop()
        bus.close()