"""Measures one Ondos program from the outside: start-up time, CPU, memory and Vision's frame age.

The same script measures the old and the new version, because it only sees the process and the bus. See README.md.

    python measure_program.py start auto_controller 5 -- COMMAND...    # 5 starts, time until sys/online is true
    python measure_program.py load vision 25 -- COMMAND...             # 25 s of CPU, memory and frame age
"""
import json
import statistics
import subprocess
import sys
import threading
import time

import paho.mqtt.client as mqtt
import psutil

BROKER_HOST, BROKER_PORT = "127.0.0.1", 1894  # its own broker, so that a running station is not disturbed
ONLINE_TIMEOUT_S = 60.0
WARM_UP_S = 10.0
MIB = 2**20


class Watcher:
    """Listens for the program's sys/online and, while is_recording, for vision/ball."""

    def __init__(self, program: str) -> None:
        self.online = threading.Event()
        self.is_recording = False
        self.frame_ages_ms: list[float] = []
        self._online_topic = f"sys/online/{program}"
        self._client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2)
        self._client.on_message = self._on_message
        self._client.connect(BROKER_HOST, BROKER_PORT)
        self._client.subscribe([(self._online_topic, 1), ("vision/ball", 0)])
        self._client.loop_start()

    def _on_message(self, _client, _userdata, message) -> None:
        if message.retain:  # left by an earlier run
            return
        payload = json.loads(message.payload)
        if message.topic == self._online_topic and payload is True:
            self.online.set()
        elif message.topic == "vision/ball" and self.is_recording:
            self.frame_ages_ms.append(payload["frame_age_ms"])


def process_tree(process: subprocess.Popen) -> list[psutil.Process]:
    parent = psutil.Process(process.pid)  # a venv python.exe and npx start a second process
    return [parent, *parent.children(recursive=True)]


def stop(process: subprocess.Popen) -> None:
    for member in reversed(process_tree(process)):
        member.kill()
    process.wait()
    time.sleep(1.0)


def start(watcher: Watcher, command: list[str]) -> tuple[subprocess.Popen, float]:
    watcher.online.clear()
    started_s = time.perf_counter()
    process = subprocess.Popen(command, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if not watcher.online.wait(ONLINE_TIMEOUT_S):
        stop(process)
        sys.exit(f"not online within {ONLINE_TIMEOUT_S:g} s")
    return process, time.perf_counter() - started_s


def cpu_s(members: list[psutil.Process]) -> float:
    return sum(sum(member.cpu_times()[:2]) for member in members)


def measure_start(watcher: Watcher, runs: int, command: list[str]) -> None:
    times_s = []
    for _ in range(runs):
        process, start_s = start(watcher, command)
        times_s.append(start_s)
        stop(process)
    print("start-up s:", [round(value, 2) for value in times_s], "median", round(statistics.median(times_s), 2))


def measure_load(watcher: Watcher, duration_s: float, command: list[str]) -> None:
    process, _ = start(watcher, command)
    time.sleep(WARM_UP_S)
    watcher.is_recording = True
    members = process_tree(process)
    cpu_before_s, started_s, working_sets = cpu_s(members), time.perf_counter(), []
    while time.perf_counter() - started_s < duration_s:
        time.sleep(1.0)
        working_sets.append(sum(member.memory_info().rss for member in members))
    elapsed_s = time.perf_counter() - started_s
    cpu_pct = 100 * (cpu_s(members) - cpu_before_s) / elapsed_s
    stop(process)
    print(f"CPU {cpu_pct:.1f} % of one core | working set {statistics.median(working_sets) / MIB:.0f} MiB")
    if watcher.frame_ages_ms:
        ages_ms = sorted(watcher.frame_ages_ms)
        print(f"vision/ball {len(ages_ms) / elapsed_s:.1f}/s | frame_age_ms median {statistics.median(ages_ms):.1f}, "
              f"p95 {ages_ms[int(0.95 * len(ages_ms))]:.1f}, largest {ages_ms[-1]:.1f}")


def main() -> None:
    if len(sys.argv) < 6 or sys.argv[1] not in ("start", "load") or sys.argv[4] != "--":
        sys.exit(__doc__)
    kind, program, amount, command = sys.argv[1], sys.argv[2], float(sys.argv[3]), sys.argv[5:]
    watcher = Watcher(program)
    if kind == "start":
        measure_start(watcher, int(amount), command)
    else:
        measure_load(watcher, amount, command)


if __name__ == "__main__":
    main()
