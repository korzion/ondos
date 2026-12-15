"""The station broker (shared/bus/station.conf + station.acl) against a real Mosquitto: only the writer of a topic
may publish it (skipped when mosquitto is not installed).

Mosquitto refuses a publish without telling a client on MQTT 3.1.1, so every check looks at what a subscriber
received, never at what the publisher saw. A subscriber that has received a marker message has also received
everything published before it, so the tests need no sleep as proof."""
import shutil
import socket
import threading
from pathlib import Path

import paho.mqtt.client as mqtt
import pytest

from shared import topics as T
from shared.bus import Bus
from shared.tests.mosquitto_process import (free_ports, mosquitto_executable, start_mosquitto, stop_mosquitto,
                                            wait_until)

REPO_ROOT = Path(__file__).resolve().parents[2]
STATION_CONF = REPO_ROOT / "shared" / "bus" / "station.conf"
DEVELOPER_CONF = REPO_ROOT / "shared" / "bus" / "mosquitto.conf"
ACL_SETTING = "acl_file shared/bus/station.acl"
LAUNCHER = "launcher"
ANONYMOUS = "anonymous"  # the payload that stands for a client without a username
MARKER = "marker"
NETWORK_TIMEOUT_S = 5.0

GAME_STATE_FIELDS = {"state": "playing", "mode": "ai", "game_id": "20261204-140500", "maze_id": "demo",
                     "elapsed_s": 1.0, "cell": None, "distance_to_exit_cells": None, "progress_pct": 0.0,
                     "result": "none"}
BALL_FIELDS = {"x_mm": 1.0, "y_mm": 2.0, "vx_mm_s": 0.0, "vy_mm_s": 0.0, "is_visible": True, "is_predicted": False,
               "is_on_exit": False, "frame_age_ms": 20.0, "meas_x_mm": 1.0, "meas_y_mm": 2.0}


# ------------------------------------------------------------------ the broker
def settings(conf: Path) -> list[str]:
    lines = (line.strip() for line in conf.read_text(encoding="utf-8").splitlines())
    return [line for line in lines if line and not line.startswith("#")]


def with_free_ports(conf_text: str, tcp_port: int, ws_port: int) -> str:
    """The real station.conf, with only the two listener ports replaced. The replacement must happen: a config
    that kept 1883 would touch the broker of the user's station."""
    for real_port, free_port in ((T.BROKER_TCP_PORT, tcp_port), (T.BROKER_WS_PORT, ws_port)):
        listener = f"listener {real_port} "
        assert conf_text.count(listener) == 1, f"station.conf has no single '{listener}' line"
        conf_text = conf_text.replace(listener, f"listener {free_port} ")
    return conf_text


@pytest.fixture()
def station(tmp_path):
    """TCP port of a broker started with the real station.conf."""
    if shutil.which("mosquitto") is None:
        pytest.skip("needs mosquitto")
    tcp_port, ws_port = free_ports(2)
    conf = tmp_path / "station.conf"
    conf.write_text(with_free_ports(STATION_CONF.read_text(encoding="utf-8"), tcp_port, ws_port), encoding="utf-8")
    # Working directory = repository root, so that the real acl_file path is found.
    broker = start_mosquitto(["-c", str(conf)], tcp_port, cwd=REPO_ROOT, executable=mosquitto_executable(tmp_path))
    yield tcp_port
    stop_mosquitto(broker)


# ------------------------------------------------------------------ plain MQTT clients
def connect_client(port: int, username: str | None) -> mqtt.Client:
    connected = threading.Event()
    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2)
    client.on_connect = lambda *args: connected.set()
    if username is not None:
        client.username_pw_set(username)
    client.connect("127.0.0.1", port)
    client.loop_start()
    assert connected.wait(NETWORK_TIMEOUT_S), f"{username or ANONYMOUS} could not connect"
    return client


def disconnect_client(client: mqtt.Client) -> None:
    client.disconnect()
    client.loop_stop()


def publish_and_wait(client: mqtt.Client, topic: str, payload: str | bytes, retain: bool = False) -> None:
    """Returns when the broker has answered. It answers a refused publish too."""
    client.publish(topic, payload, qos=1, retain=retain).wait_for_publish(NETWORK_TIMEOUT_S)


class Observer:
    """A client without a username, subscribed to everything; keeps (topic, payload) of what it receives."""

    def __init__(self, port: int) -> None:
        self.received: list[tuple[str, str]] = []
        subscribed = threading.Event()
        self._client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2)
        self._client.on_message = lambda client, userdata, m: self.received.append((m.topic, m.payload.decode()))
        self._client.on_subscribe = lambda *args: subscribed.set()
        self._client.connect("127.0.0.1", port)
        self._client.loop_start()
        self._client.subscribe("#", qos=1)
        assert subscribed.wait(NETWORK_TIMEOUT_S)

    def has_received(self, topic: str, payload: str) -> bool:
        return (topic, payload) in self.received

    def close(self) -> None:
        disconnect_client(self._client)


# ------------------------------------------------------------------ what the topic table says
def concrete_topics() -> list[str]:
    names = []
    for entry in T.TOPIC_TABLE:
        name = entry["name"]
        if "{key}" in name:
            names += [name.replace("{key}", key) for key in T.CONFIG_KEY_VALUES]
        elif "{program}" in name:
            names += [name.replace("{program}", program) for program in T.WRITER_VALUES]
        else:
            names.append(name)
    return names


def may_publish(user: str | None, topic: str) -> bool:
    info = T.topic_info(topic)
    if user is None:
        return False
    if user == LAUNCHER:
        return info["retained"]
    if user == "replay":
        return info["writer"] == "replay" or not topic.startswith("sys/online/")
    return info["writer"] == user


def with_marker(port: int, observer: Observer) -> None:
    """Returns when the observer has received everything published before this call."""
    writer = connect_client(port, "game_manager")
    publish_and_wait(writer, T.GAME_WARNING, MARKER)
    disconnect_client(writer)
    assert wait_until(lambda: observer.has_received(T.GAME_WARNING, MARKER))


# ------------------------------------------------------------------ tests
def test_station_conf_is_mosquitto_conf_plus_the_acl():
    assert [line for line in settings(STATION_CONF) if line != ACL_SETTING] == settings(DEVELOPER_CONF)
    assert ACL_SETTING in settings(STATION_CONF)


def test_every_user_may_publish_exactly_its_topics(station):
    observer = Observer(station)
    users = [*T.WRITER_VALUES, LAUNCHER, None]
    for user in users:
        client = connect_client(station, user)
        for topic in concrete_topics():
            publish_and_wait(client, topic, user or ANONYMOUS)
        disconnect_client(client)
    with_marker(station, observer)
    observer.close()
    arrived = {(payload, topic) for topic, payload in observer.received if payload != MARKER}
    expected = {(user or ANONYMOUS, topic) for user in users for topic in concrete_topics() if may_publish(user, topic)}
    assert arrived - expected == set(), "published although refused"
    assert expected - arrived == set(), "refused although allowed"


def test_bus_of_the_writer_gets_through_and_another_is_refused(station):
    observer = Observer(station)
    with Bus("vision", port=station) as vision:
        vision.publish(T.GAME_STATE, GAME_STATE_FIELDS)  # refused: vision is not its writer
        vision.publish(T.VISION_BALL, BALL_FIELDS)       # its own topic, last: it is the marker too
        assert wait_until(lambda: any(topic == T.VISION_BALL for topic, _ in observer.received))
    with Bus("game_manager", port=station) as game_manager:
        game_manager.publish(T.GAME_STATE, GAME_STATE_FIELDS)
        assert wait_until(lambda: any(topic == T.GAME_STATE for topic, _ in observer.received))
    observer.close()
    game_states = [payload for topic, payload in observer.received if topic == T.GAME_STATE]
    assert len(game_states) == 1 and '"writer":"game_manager"' in game_states[0]


def test_last_will_is_allowed_for_the_program(station):
    observer = Observer(station)
    bus = Bus("vision", port=station)
    bus.connect()
    assert wait_until(lambda: observer.has_received(T.sys_online("vision"), "true"))
    # The connection ends without a DISCONNECT, so the broker sends the Last Will. shutdown() sends the FIN at once and
    # wakes the loop thread of paho, which waits in select(); close() from this thread would not.
    bus._client.socket().shutdown(socket.SHUT_RDWR)
    assert wait_until(lambda: observer.has_received(T.sys_online("vision"), "false"))
    bus.close()
    observer.close()


def test_launcher_clears_a_retained_topic(station):
    vision = connect_client(station, "vision")
    publish_and_wait(vision, T.VISION_STATUS, "old status", retain=True)
    disconnect_client(vision)
    late_observer = Observer(station)
    with_marker(station, late_observer)
    assert late_observer.has_received(T.VISION_STATUS, "old status")
    late_observer.close()

    launcher = connect_client(station, LAUNCHER)
    publish_and_wait(launcher, T.VISION_STATUS, b"", retain=True)
    disconnect_client(launcher)
    new_observer = Observer(station)
    with_marker(station, new_observer)
    new_observer.close()
    assert not any(topic == T.VISION_STATUS for topic, _ in new_observer.received)
