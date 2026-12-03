"""Sends the commands of the Dec 4 demo to Vision at their times, so that nobody has to type them in time.

    python -m vision.tools.demo_commands [--read-maze-after S] [--host HOST] [--port PORT]   # from the repository root

Start it in its own terminal, before Vision or right after it. It waits until Vision is online (sys/online/vision)
and then plays three fixture files with `shared.tools.replay`, each at its time after that moment:

    1 s   vision/fixtures/real-plate/variables.jsonl      the control variables of the printed plate
    3 s   vision/fixtures/demo/calibrate_camera.jsonl     step 1 of the demo
    S s   vision/fixtures/demo/read_maze.jsonl            step 2 of the demo (default 5 s)

The overlay shows the walls, the distance map and the route only after a read_maze that gave a maze. read_maze needs
the plate still and level and the ball off the exit marker: with a recorded clip, choose --read-maze-after for a
moment of the clip where that holds.

ASSUMPTION: not in the design document. In the demo of C.9 no Control Station runs, so the commands come from the
fixture files (#230); this tool only sends them at their times.
"""
from __future__ import annotations

import argparse
import sys
import threading
import time
from collections.abc import Callable
from pathlib import Path

import paho.mqtt.client as mqtt

from shared import topics as T
from shared.tools.replay.replay import play_fixture

FIXTURES_DIR = Path(__file__).resolve().parents[1] / "fixtures"
PLATE_VARIABLES_FILE = FIXTURES_DIR / "real-plate" / "variables.jsonl"
CALIBRATE_CAMERA_FILE = FIXTURES_DIR / "demo" / "calibrate_camera.jsonl"
READ_MAZE_FILE = FIXTURES_DIR / "demo" / "read_maze.jsonl"
PLATE_VARIABLES_AFTER_S = 1.0
CALIBRATE_CAMERA_AFTER_S = 3.0
DEFAULT_READ_MAZE_AFTER_S = 5.0
VISION_PROGRAM = "vision"  # sys/online/vision (IF-03)
ONLINE_PAYLOAD = b"true"

Schedule = list[tuple[float, Path]]  # (seconds after Vision came online, fixture file), in time order


def command_schedule(read_maze_after_s: float) -> Schedule:
    """The files of the demo with their times. read_maze comes last: it needs the calibration before it."""
    if read_maze_after_s <= CALIBRATE_CAMERA_AFTER_S:
        raise ValueError(f"read_maze must come after calibrate_camera, later than {CALIBRATE_CAMERA_AFTER_S:g} s")
    return [(PLATE_VARIABLES_AFTER_S, PLATE_VARIABLES_FILE), (CALIBRATE_CAMERA_AFTER_S, CALIBRATE_CAMERA_FILE),
            (read_maze_after_s, READ_MAZE_FILE)]


def run_schedule(schedule: Schedule, send: Callable[[Path], None], clock: Callable[[], float] = time.monotonic,
                 sleep: Callable[[float], None] = time.sleep) -> None:
    """Call send(file) for each file at its time after now; a slow send does not move the files after it."""
    started_s = clock()
    for after_s, path in schedule:
        sleep(max(0.0, started_s + after_s - clock()))
        send(path)


def wait_until_vision_is_online(host: str, port: int) -> None:
    """Returns when sys/online/vision is true. Raises OSError when there is no broker."""
    is_online = threading.Event()

    def on_message(client, userdata, message: mqtt.MQTTMessage) -> None:
        if message.payload == ONLINE_PAYLOAD:
            is_online.set()

    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2)
    client.on_connect = lambda connected, *_: connected.subscribe(T.sys_online(VISION_PROGRAM), qos=1)
    client.on_message = on_message
    client.connect(host, port)
    client.loop_start()
    try:
        is_online.wait()
    finally:
        client.loop_stop()
        client.disconnect()


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(prog="python -m vision.tools.demo_commands",
                                     description="Send the commands of the Vision demo at their times.")
    parser.add_argument("--read-maze-after", type=float, default=DEFAULT_READ_MAZE_AFTER_S,
                        help="seconds after Vision came online at which read_maze is sent")
    parser.add_argument("--host", default=T.BROKER_HOST, help="MQTT broker host")
    parser.add_argument("--port", type=int, default=T.BROKER_TCP_PORT, help="MQTT broker port")
    args = parser.parse_args(argv)
    try:
        schedule = command_schedule(args.read_maze_after)
        print("waiting for Vision (sys/online/vision)", flush=True)
        wait_until_vision_is_online(args.host, args.port)
        print("Vision is online", flush=True)
        run_schedule(schedule, lambda path: _send(path, args.host, args.port))
    except (ValueError, OSError) as error:
        print(error, file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        return 1
    return 0


def _send(path: Path, host: str, port: int) -> None:
    play_fixture(path, host, port)
    print(f"sent {path.parent.name}/{path.name}", flush=True)


if __name__ == "__main__":
    sys.exit(main())
