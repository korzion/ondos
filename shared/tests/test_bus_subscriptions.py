"""Bus helper: a message that matches two subscriptions of one client reaches each callback once (#357).

Against a real Mosquitto on a port of its own (skipped when mosquitto is not installed). Mosquitto sends one copy
of a message per matching subscription; the Bus gives each copy only to the callbacks of its own pattern (MQTT 5
subscription identifiers).
"""
import json
import shutil
import time
from pathlib import Path

import paho.mqtt.client as mqtt
import pytest
from paho.mqtt.packettypes import PacketTypes
from paho.mqtt.properties import Properties

from shared import topics as T
from shared.bus import Bus
from shared.tests.mosquitto_process import free_port, start_mosquitto, stop_mosquitto, wait_until

needs_mosquitto = pytest.mark.skipif(shutil.which("mosquitto") is None, reason="needs mosquitto")
EXAMPLES = Path(__file__).resolve().parents[1] / "interfaces" / "examples" / "messages.json"
SETTLE_S = 0.3  # time for a second copy to arrive, if the broker sent one
JPEG = b"\xff\xd8\xff\xe0 not a real image \xff\xd9"


def example(topic: str) -> dict:
    for e in json.loads(EXAMPLES.read_text(encoding="utf-8"))["examples"]:
        if e["topic"] == topic:
            return e["msg"]
    raise KeyError(topic)


@pytest.fixture()
def broker():
    port = free_port()
    p = start_mosquitto(["-p", str(port)], port)
    yield port
    stop_mosquitto(p)


@pytest.fixture()
def vision(broker):
    b = Bus("vision", port=broker)
    b.connect()
    yield b
    b.close()


def observer(port: int, patterns: list[str]) -> tuple[Bus, dict[str, list]]:
    """A cs_app bus with one callback per pattern; got[pattern] lists (topic, msg) in arrival order."""
    b = Bus("cs_app", port=port)
    got: dict[str, list] = {p: [] for p in patterns}
    for p in patterns:
        b.subscribe(p, lambda t, m, r, p=p: got[p].append((t, m)))
    b.connect()
    return b, got


def wait_subscribed(vision: Bus, got: list) -> None:
    """Publish vision/ball until a callback whose pattern matches it gets a new one. The broker handles the SUBSCRIBEs
    in order, so once the last pattern is active, every earlier one is too."""
    before = len(of_topic(got, T.VISION_BALL))

    def arrived() -> bool:
        vision.publish(T.VISION_BALL, {k: v for k, v in example(T.VISION_BALL).items()
                                       if k not in ("timestamp_s", "seq", "version", "writer")})
        return wait_until(lambda: len(of_topic(got, T.VISION_BALL)) > before, timeout_s=0.2)
    assert wait_until(arrived, timeout_s=5.0), "the subscriptions did not become active"


def of_topic(got: list, topic: str) -> list:
    return [m for t, m in got if t == topic]


@needs_mosquitto
def test_a_jpeg_matching_two_patterns_reaches_each_callback_once(broker, vision):
    obs, got = observer(broker, [T.VISION_IMAGE, "vision/#"])
    try:
        wait_subscribed(vision, got["vision/#"])
        for i in range(3):
            vision.publish(T.VISION_IMAGE, JPEG + bytes([i]))
        assert wait_until(lambda: len(of_topic(got["vision/#"], T.VISION_IMAGE)) >= 3)
        assert wait_until(lambda: len(of_topic(got[T.VISION_IMAGE], T.VISION_IMAGE)) >= 3)
        time.sleep(SETTLE_S)
        assert of_topic(got[T.VISION_IMAGE], T.VISION_IMAGE) == [JPEG + bytes([i]) for i in range(3)]
        assert of_topic(got["vision/#"], T.VISION_IMAGE) == [JPEG + bytes([i]) for i in range(3)]
    finally:
        obs.close()


@needs_mosquitto
def test_partly_overlapping_patterns_each_get_a_jpeg_once(broker, vision):
    # Neither pattern covers the other, but both match vision/image.
    obs, got = observer(broker, ["+/image", "vision/+"])
    try:
        wait_subscribed(vision, got["vision/+"])
        vision.publish(T.VISION_IMAGE, JPEG)
        assert wait_until(lambda: of_topic(got["+/image"], T.VISION_IMAGE) and of_topic(got["vision/+"], T.VISION_IMAGE))
        time.sleep(SETTLE_S)
        assert of_topic(got["+/image"], T.VISION_IMAGE) == [JPEG]
        assert of_topic(got["vision/+"], T.VISION_IMAGE) == [JPEG]
    finally:
        obs.close()


@needs_mosquitto
def test_a_json_message_matching_two_patterns_reaches_each_callback_once(broker, vision):
    # The second copy is for the other pattern, so the repeat check must not drop it.
    obs, got = observer(broker, [T.VISION_STATUS, "vision/#"])
    try:
        wait_subscribed(vision, got["vision/#"])
        fields = {k: v for k, v in example(T.VISION_STATUS).items() if k not in ("timestamp_s", "seq", "version", "writer")}
        sent = [vision.publish(T.VISION_STATUS, fields) for _ in range(3)]
        assert wait_until(lambda: len(of_topic(got[T.VISION_STATUS], T.VISION_STATUS)) >= 3
                          and len(of_topic(got["vision/#"], T.VISION_STATUS)) >= 3)
        time.sleep(SETTLE_S)
        assert [m["seq"] for m in of_topic(got[T.VISION_STATUS], T.VISION_STATUS)] == [m["seq"] for m in sent]
        assert [m["seq"] for m in of_topic(got["vision/#"], T.VISION_STATUS)] == [m["seq"] for m in sent]
    finally:
        obs.close()


@needs_mosquitto
def test_the_retained_message_for_a_new_pattern_reaches_only_the_new_callback(broker, vision):
    vision.publish_raw(T.VISION_MAZE, example(T.VISION_MAZE))
    obs, got = observer(broker, ["vision/#"])
    try:
        assert wait_until(lambda: of_topic(got["vision/#"], T.VISION_MAZE))
        new: list = []
        obs.subscribe(T.VISION_MAZE, lambda t, m, r: new.append(m))
        assert wait_until(lambda: new)
        time.sleep(SETTLE_S)
        assert len(new) == 1
        assert len(of_topic(got["vision/#"], T.VISION_MAZE)) == 1  # not again for the older pattern
    finally:
        obs.close()


@needs_mosquitto
def test_a_second_callback_on_a_pattern_takes_the_retained_message_and_the_first_does_not_again(broker, vision):
    vision.publish_raw(T.VISION_MAZE, example(T.VISION_MAZE))
    obs, got = observer(broker, [T.VISION_MAZE])
    try:
        assert wait_until(lambda: got[T.VISION_MAZE])
        second: list = []
        obs.subscribe(T.VISION_MAZE, lambda t, m, r: second.append(m))
        assert wait_until(lambda: second)
        time.sleep(SETTLE_S)
        assert len(second) == 1
        assert len(got[T.VISION_MAZE]) == 1
    finally:
        obs.close()


@needs_mosquitto
def test_resubscribe_delivers_the_retained_messages_again_to_every_callback(broker, vision):
    vision.publish_raw(T.VISION_MAZE, example(T.VISION_MAZE))
    obs, got = observer(broker, [T.VISION_MAZE, "vision/#"])
    try:
        assert wait_until(lambda: of_topic(got[T.VISION_MAZE], T.VISION_MAZE) and of_topic(got["vision/#"], T.VISION_MAZE))
        obs.resubscribe()  # the Recorder does this at the start of a recording (IF-09)
        assert wait_until(lambda: len(of_topic(got[T.VISION_MAZE], T.VISION_MAZE)) == 2
                          and len(of_topic(got["vision/#"], T.VISION_MAZE)) == 2)
        time.sleep(SETTLE_S)
        assert len(of_topic(got[T.VISION_MAZE], T.VISION_MAZE)) == 2
        assert len(of_topic(got["vision/#"], T.VISION_MAZE)) == 2
    finally:
        obs.close()


@needs_mosquitto
def test_after_unsubscribe_the_other_pattern_still_gets_each_message_once(broker, vision):
    obs, got = observer(broker, [T.VISION_IMAGE, "vision/#"])
    try:
        wait_subscribed(vision, got["vision/#"])
        assert obs.unsubscribe(T.VISION_IMAGE) == 1
        vision.publish(T.VISION_IMAGE, JPEG)
        assert wait_until(lambda: of_topic(got["vision/#"], T.VISION_IMAGE))
        time.sleep(SETTLE_S)
        assert of_topic(got["vision/#"], T.VISION_IMAGE) == [JPEG]
        assert of_topic(got[T.VISION_IMAGE], T.VISION_IMAGE) == []
    finally:
        obs.close()


@needs_mosquitto
def test_after_a_reconnect_each_callback_still_gets_a_jpeg_once():
    port = free_port()
    broker = start_mosquitto(["-p", str(port)], port)
    vision = Bus("vision", port=port)
    vision.connect()
    obs, got = observer(port, [T.VISION_IMAGE, "vision/#"])
    try:
        wait_subscribed(vision, got["vision/#"])
        stop_mosquitto(broker)
        broker = start_mosquitto(["-p", str(port)], port)  # both buses reconnect and subscribe again
        wait_subscribed(vision, got["vision/#"])
        before = {p: len(of_topic(got[p], T.VISION_IMAGE)) for p in got}
        vision.publish(T.VISION_IMAGE, JPEG)
        assert wait_until(lambda: all(len(of_topic(got[p], T.VISION_IMAGE)) > before[p] for p in got))
        time.sleep(SETTLE_S)
        assert {p: len(of_topic(got[p], T.VISION_IMAGE)) - before[p] for p in got} == {p: 1 for p in got}
    finally:
        obs.close()
        vision.close()
        stop_mosquitto(broker)


# One copy with several identifiers: MQTT 5 allows it, Mosquitto sends a copy per subscription instead, so these
# tests hand the copy to the Bus directly, with no broker.

def copy_of(topic: str, msg: dict, ids: list[int]) -> mqtt.MQTTMessage:
    m = mqtt.MQTTMessage(topic=topic.encode())
    m.payload = json.dumps(msg).encode()
    m.properties = Properties(PacketTypes.PUBLISH)
    m.properties.SubscriptionIdentifier = ids
    return m


def unconnected_observer(patterns: list[str]) -> tuple[Bus, dict[str, list]]:
    """Subscriptions get the identifiers 1, 2, 3, ... in the order of the patterns."""
    b = Bus("cs_app")
    got: dict[str, list] = {p: [] for p in patterns}
    for p in patterns:
        b.subscribe(p, lambda t, m, r, p=p: got[p].append(m))
    return b, got


def test_one_copy_with_several_identifiers_reaches_the_callbacks_of_each_of_them_once():
    bus, got = unconnected_observer([T.VISION_BALL, "vision/#", "+/image"])
    copy = copy_of(T.VISION_BALL, example(T.VISION_BALL), [1, 2])
    bus._on_message(None, None, copy)
    assert {p: len(m) for p, m in got.items()} == {T.VISION_BALL: 1, "vision/#": 1, "+/image": 0}
    bus._on_message(None, None, copy)  # a QoS 1 redelivery of the same copy
    assert {p: len(m) for p, m in got.items()} == {T.VISION_BALL: 1, "vision/#": 1, "+/image": 0}


def test_the_repeat_check_is_per_subscription():
    bus, got = unconnected_observer([T.VISION_BALL, "vision/#"])
    msg = example(T.VISION_BALL)
    bus._on_message(None, None, copy_of(T.VISION_BALL, msg, [1]))
    bus._on_message(None, None, copy_of(T.VISION_BALL, msg, [2]))  # the copy for the second subscription
    bus._on_message(None, None, copy_of(T.VISION_BALL, msg, [1, 2]))  # a redelivery for both
    assert {p: len(m) for p, m in got.items()} == {T.VISION_BALL: 1, "vision/#": 1}


def test_a_copy_for_an_unsubscribed_pattern_reaches_nobody():
    bus, got = unconnected_observer([T.VISION_BALL, "vision/#"])
    assert bus.unsubscribe("vision/#") == 1
    bus._on_message(None, None, copy_of(T.VISION_BALL, example(T.VISION_BALL), [2]))
    assert {p: len(m) for p, m in got.items()} == {T.VISION_BALL: 0, "vision/#": 0}


def test_a_replay_copy_reaches_only_the_overlapping_pattern_that_accepts_replay():
    b = Bus("cs_app")
    got: dict[str, list] = {T.VISION_BALL: [], "vision/#": []}
    b.subscribe(T.VISION_BALL, lambda t, m, r: got[T.VISION_BALL].append(m))  # identifier 1, no replay
    b.subscribe("vision/#", lambda t, m, r: got["vision/#"].append(m), accept_replay=True)  # identifier 2
    msg = {**example(T.VISION_BALL), "writer": "replay"}
    b._on_message(None, None, copy_of(T.VISION_BALL, msg, [1]))
    b._on_message(None, None, copy_of(T.VISION_BALL, msg, [2]))
    assert {p: len(m) for p, m in got.items()} == {T.VISION_BALL: 0, "vision/#": 1}


def test_unsubscribe_removes_the_repeat_lists_of_the_pattern():
    bus, _ = unconnected_observer([T.VISION_BALL, "vision/#"])
    bus._on_message(None, None, copy_of(T.VISION_BALL, example(T.VISION_BALL), [1, 2]))
    assert {slot[0] for slot in bus._seen} == {1, 2}
    assert bus.unsubscribe("vision/#") == 1
    assert {slot[0] for slot in bus._seen} == {1}


def test_resubscribe_sends_only_a_subscribe_for_each_pattern():
    # With an UNSUBSCRIBE first, a retained message published in the gap could be lost (review of #414).
    bus, _ = unconnected_observer([T.VISION_BALL, "vision/#"])
    sent = []
    bus._client.subscribe = lambda pattern, **kwargs: sent.append(("subscribe", pattern))
    bus._client.unsubscribe = lambda pattern, **kwargs: sent.append(("unsubscribe", pattern))
    bus.resubscribe()
    assert sent == [("subscribe", T.VISION_BALL), ("subscribe", "vision/#")]
