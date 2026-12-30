"""Time from a published ball sample to its TargetTilt at the board: Auto Controller, bridge and serial write.

This process plays Vision, GameManager and the board (pretend_esp32 over TCP), so both ends use one clock. The bus
helper and the pretend board always come from the checkout of tag v0.3-module-demo, also for the new version, so
that both versions are measured by the same code. See README.md.

    python measure_chain.py OLD_ROOT old
    python measure_chain.py OLD_ROOT new EXE_FOLDER
"""
import contextlib
import json
import math
import os
import socket
import statistics
import subprocess
import sys
import threading
import time
from pathlib import Path

import paho.mqtt.client as mqtt
import psutil

BROKER_PORT, BOARD_PORT = "1894", 7011
BALL_RATE_HZ, GAME_STATE_PERIOD_S = 30.0, 0.1
RUN_S, WARM_UP_S = 18.0, 2.0
START_TIMEOUT_S = 30.0
ENVELOPE_FIELDS = ("seq", "timestamp_s", "version", "writer")

if not (len(sys.argv) == 3 and sys.argv[2] == "old" or len(sys.argv) == 4 and sys.argv[2] == "new"):
    sys.exit(__doc__)  # here and not in main(): the imports below need OLD_ROOT
OLD_ROOT = Path(sys.argv[1]).resolve()
if not (OLD_ROOT / "tilting-platform" / "tools" / "pretend_esp32.py").is_file():
    sys.exit(f"{OLD_ROOT} is not a checkout of tag v0.3-module-demo")
sys.path[:0] = [str(OLD_ROOT), str(OLD_ROOT / "tilting-platform" / "tools")]
import pretend_esp32  # noqa: E402
from shared.bus import Bus  # noqa: E402


class TimedPlatform(pretend_esp32.PretendPlatform):
    """The pretend board, which also notes when each TargetTilt arrives."""

    def __init__(self) -> None:
        super().__init__(is_glove_connected=False)
        self.target_times_s: list[float] = []

    def on_payload(self, payload: bytes, now_s: float) -> None:
        arrived_s = time.perf_counter()
        if pretend_esp32.unpack("serial", payload)[0] == "TargetTilt":
            self.target_times_s.append(arrived_s)
        super().on_payload(payload, now_s)


class PretendVision:
    """Sends Vision's messages without the Bus, so that its checks do not count as delay of either version.

    target_cell is None for the old version: the field came to IF-04 after the tag."""

    TOPICS_WITH_TARGET = ("vision/maze", "plan/distance_map", "plan/route")

    def __init__(self, target_cell: dict | None) -> None:
        self._target_cell = target_cell
        self._seqs: dict[str, int] = {}
        self._client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2)
        self._client.connect("127.0.0.1", int(BROKER_PORT))
        self._client.loop_start()

    def publish(self, topic: str, fields: dict) -> dict:
        seq = self._seqs.get(topic, 0)
        self._seqs[topic] = seq + 1
        target = {"target_cell": self._target_cell} if self._target_cell and topic in self.TOPICS_WITH_TARGET else {}
        message = {"timestamp_s": time.time(), "seq": seq, "version": 1, "writer": "vision", **fields, **target}
        is_state = topic in ("vision/maze", "plan/distance_map")
        self._client.publish(topic, json.dumps(message), qos=1 if is_state else 0)
        return message


def serve_board(platform: TimedPlatform) -> None:
    server = socket.create_server(("127.0.0.1", BOARD_PORT))
    board = pretend_esp32.PretendBoard(platform, 50.0, 0.0, 0.0)

    def serve() -> None:
        connection, _ = server.accept()
        connection.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        board.serve(connection)

    threading.Thread(target=serve, daemon=True).start()


def start_programs(version: str) -> list[subprocess.Popen]:
    port_uri = f"socket://127.0.0.1:{BOARD_PORT}"
    if version == "old":
        environment = dict(os.environ, PYTHONPATH=os.pathsep.join([str(OLD_ROOT), os.environ.get("PYTHONPATH", "")]))
        commands = [([sys.executable, "auto-controller/auto_controller_app.py", "--port", BROKER_PORT], OLD_ROOT),
                    ([sys.executable, "-m", "bridge", "--port", port_uri, "--broker-port", BROKER_PORT],
                     OLD_ROOT / "tilting-platform")]
    else:
        folder = Path(sys.argv[3]).resolve()
        environment = None
        commands = [([str(folder / "auto_controller"), "--port", BROKER_PORT], None),
                    ([str(folder / "platform_bridge"), "--port", port_uri, "--broker-port", BROKER_PORT], None)]
    return [subprocess.Popen(command, cwd=cwd, env=environment, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            for command, cwd in commands]


def first_messages() -> dict[str, dict]:
    """The first message of each topic in the D-T4 fixture of the tag, without the envelope fields."""
    messages: dict[str, dict] = {}
    for line in (OLD_ROOT / "auto-controller/fixtures/D-T4/input.jsonl").read_text(encoding="utf-8").splitlines():
        entry = json.loads(line)
        if isinstance(entry["msg"], dict):
            fields = {key: value for key, value in entry["msg"].items() if key not in ENVELOPE_FIELDS}
            messages.setdefault(entry["topic"], fields)
    return messages


def ball_on_a_circle(fields: dict, t_s: float) -> dict:
    angle = 1.5 * t_s
    x_mm, y_mm = -20 + 6 * math.cos(angle), -20 + 6 * math.sin(angle)
    return {**fields, "x_mm": x_mm, "y_mm": y_mm, "meas_x_mm": x_mm, "meas_y_mm": y_mm,
            "vx_mm_s": -9 * math.sin(angle), "vy_mm_s": 9 * math.cos(angle)}


def play(mode: str, game_id: str, vision: PretendVision, game: Bus, messages: dict[str, dict]) -> list[float]:
    """Publishes a game of RUN_S; returns when each ball sample after the warm-up was sent."""
    sent_s: list[float] = []
    started_s, next_ball_s, next_game_s = time.perf_counter(), 0.0, 0.0
    while (t_s := time.perf_counter() - started_s) < RUN_S:
        if t_s >= next_game_s:
            game.publish("game/state", {**messages["game/state"], "mode": mode, "game_id": game_id, "elapsed_s": t_s})
            next_game_s += GAME_STATE_PERIOD_S
        if t_s >= next_ball_s:
            if t_s > WARM_UP_S:
                sent_s.append(time.perf_counter())
            ball = vision.publish("vision/ball", ball_on_a_circle(messages["vision/ball"], t_s))
            vision.publish("plan/route", {**messages["plan/route"], "ball_seq": ball["seq"]})
            next_ball_s += 1 / BALL_RATE_HZ
        time.sleep(0.001)
    return sent_s


def report(mode: str, sent_s: list[float], targets_s: list[float]) -> None:
    delays_ms = []
    for ball_s, next_ball_s in zip(sent_s, [*sent_s[1:], math.inf]):
        answer_s = next((target_s for target_s in targets_s if ball_s <= target_s < next_ball_s), None)
        if answer_s is not None:
            delays_ms.append(1000 * (answer_s - ball_s))
    delays_ms.sort()
    if not delays_ms:
        print(f"{mode}: no TargetTilt reached the board")
        return
    print(f"{mode}: {len(delays_ms)} of {len(sent_s)} samples answered | ms: "
          f"median {statistics.median(delays_ms):.2f}, p99 {delays_ms[int(0.99 * len(delays_ms))]:.2f}, "
          f"largest {delays_ms[-1]:.2f}")


def main() -> None:
    version = sys.argv[2]
    platform = TimedPlatform()
    serve_board(platform)
    messages = first_messages()
    game = Bus("game_manager", port=int(BROKER_PORT))
    game.connect()
    vision = PretendVision(None if version == "old" else messages["vision/maze"]["exit_cell"])
    online: set[str] = set()
    for program in ("auto_controller", "bridge"):
        game.subscribe(f"sys/online/{program}", lambda topic, is_online, *_: is_online is True and online.add(topic))
    processes = start_programs(version)
    try:
        deadline_s = time.monotonic() + START_TIMEOUT_S
        while len(online) < len(processes) and time.monotonic() < deadline_s:
            time.sleep(0.1)
        for topic in ("vision/maze", "plan/distance_map"):
            vision.publish(topic, messages[topic])
        for mode, game_id in (("simple", "20261229-180000"), ("ai", "20261229-181000")):
            platform.target_times_s.clear()
            report(mode, play(mode, game_id, vision, game, messages), list(platform.target_times_s))
    finally:
        for process in processes:
            with contextlib.suppress(psutil.NoSuchProcess):  # it can have ended by itself
                parent = psutil.Process(process.pid)
                for member in [*parent.children(recursive=True), parent]:
                    member.kill()


if __name__ == "__main__":
    main()
