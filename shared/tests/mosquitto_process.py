"""Start and stop a real Mosquitto for tests (used by test_bus_replay.py and test_station_broker.py)."""
import shutil
import socket
import subprocess
import sys
import time
from pathlib import Path
from typing import Callable

import pytest

START_TIMEOUT_S = 5.0
POLL_PERIOD_S = 0.05


def free_ports(count: int) -> list[int]:
    """Free TCP ports; all sockets stay open until every port is chosen, so the ports differ."""
    sockets = [socket.socket() for _ in range(count)]
    try:
        for s in sockets:
            s.bind(("127.0.0.1", 0))
        return [s.getsockname()[1] for s in sockets]
    finally:
        for s in sockets:
            s.close()


def free_port() -> int:
    return free_ports(1)[0]


def mosquitto_executable(work_dir: Path) -> str:
    """Path of the mosquitto program. On Linux it is a copy in work_dir: Ubuntu's AppArmor profile is attached to
    /usr/sbin/mosquitto and lets that program read configuration files only from /etc/mosquitto."""
    installed = shutil.which("mosquitto")
    if not sys.platform.startswith("linux"):
        return installed
    copy = work_dir / "mosquitto"
    shutil.copy2(installed, copy)
    return str(copy)


def start_mosquitto(args: list[str], port: int, cwd: Path | None = None,
                    executable: str = "mosquitto") -> subprocess.Popen:
    """Start mosquitto and return when `port` accepts connections."""
    p = subprocess.Popen([executable, *args], cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    end = time.monotonic() + START_TIMEOUT_S
    while time.monotonic() < end:
        try:
            socket.create_connection(("127.0.0.1", port), timeout=0.1).close()
            return p
        except OSError:
            if p.poll() is not None:
                pytest.fail("mosquitto did not start:\n" + p.stdout.read().decode(errors="replace"))
            time.sleep(POLL_PERIOD_S)
    p.kill()
    pytest.fail(f"mosquitto did not open its port in {START_TIMEOUT_S:g} s")


def stop_mosquitto(p: subprocess.Popen) -> None:
    p.terminate()
    p.wait()


def wait_until(condition: Callable[[], bool], timeout_s: float = 10.0) -> bool:
    end = time.monotonic() + timeout_s
    while time.monotonic() < end:
        if condition():
            return True
        time.sleep(POLL_PERIOD_S)
    return condition()
