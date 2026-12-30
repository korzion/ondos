import copy
import json
import subprocess
import sys
from pathlib import Path

import pytest

from shared import topics as T
from shared.interfaces import ValidationError, validate, validate_file

ROOT = Path(__file__).resolve().parents[2]
EXAMPLES = json.loads((ROOT / "shared/interfaces/examples/messages.json").read_text(encoding="utf-8"))["examples"]


def example(topic):
    return copy.deepcopy(next(e["msg"] for e in EXAMPLES if e["topic"] == topic))


def test_generated_files_are_up_to_date():
    r = subprocess.run([sys.executable, str(ROOT / "shared/interfaces/gen.py"), "--check"], capture_output=True, text=True)
    assert r.returncode == 0, r.stdout + r.stderr


@pytest.mark.parametrize("ex", EXAMPLES, ids=lambda e: e["topic"])
def test_examples_are_valid(ex):
    validate(ex["topic"], ex["msg"])


def test_every_json_topic_has_an_example():
    names = {T.topic_info(e["topic"])["name"] for e in EXAMPLES}
    missing = {t["name"] for t in T.TOPIC_TABLE if t["payload"] != "jpeg"} - names
    assert not missing


def test_every_reply_result_has_an_example():
    assert {e["msg"]["result"] for e in EXAMPLES if e["topic"].startswith("sys/reply/")} == set(T.REPLY_RESULT_VALUES)


def test_maze_example_file():
    validate_file("maze_file", json.loads((ROOT / "shared/interfaces/examples/maze_file.json").read_text()))


@pytest.mark.parametrize("topic,change,why", [
    ("vision/ball", lambda m: m.pop("frame_age_ms"), "missing field (D4: never left out)"),
    ("vision/ball", lambda m: m.update(extra=1), "unknown field"),
    ("vision/ball", lambda m: m.update(version=2), "unsupported version"),
    ("vision/ball", lambda m: m.update(is_visible=None), "null in a required field"),
    ("vision/ball", lambda m: m.pop("writer"), "missing envelope field"),
    ("game/state", lambda m: m.update(state="running"), "unknown enum value"),
    ("game/state", lambda m: m.update(game_id="2026-12-04"), "bad game_id"),
    ("plan/route", lambda m: m.update(target_points_mm=[[0, 0]] * 4), "more than 3 route points"),
    ("cs/command", lambda m: m.update(mode=None), "set_mode without mode"),
    ("cs/command", lambda m: m.update(cmd="replay", mode=None), "replay without file/speed"),
    ("cs/command", lambda m: m.update(cmd="set_target", mode=None), "set_target without target_cell"),
    ("cs/command", lambda m: m.update(cmd="set_target", mode=None, target_cell=None), "set_target with a null cell"),
    ("cs/command", lambda m: m.update(cmd="replay_seek", mode=None), "replay_seek without position_s"),
    ("cs/command", lambda m: m.update(cmd="replay_seek", mode=None, position_s=None), "replay_seek without a position"),
    ("cs/command", lambda m: m.update(cmd="replay_seek", mode=None, position_s=-1), "negative position"),
    ("vision/maze", lambda m: m.pop("target_cell"), "maze without target_cell"),
    ("vision/maze", lambda m: m.update(target_cell={"row": -1, "col": 0}), "negative target row"),
    ("plan/distance_map", lambda m: m.pop("target_cell"), "distance map without target_cell"),
    ("plan/route", lambda m: m.pop("target_cell"), "route without target_cell"),
    ("sys/reply/game_manager", lambda m: m.update(result="rejected"), "rejected without reason"),
    ("sys/reply/game_manager", lambda m: m.update(result="failed"), "failed without reason"),
    ("sys/reply/game_manager", lambda m: m.update(result="finished"), "unknown result"),
    ("sys/reply/game_manager", lambda m: m.pop("reason"), "reply without the reason field"),
    ("sys/reply/game_manager", lambda m: m.pop("cmd"), "reply without the cmd field"),
    ("sys/reply/game_manager", lambda m: m.pop("request_id"), "reply without request_id"),
    ("sys/reply/game_manager", lambda m: m.update(request_id=None), "null request_id in a reply"),
    ("sys/reply/game_manager", lambda m: m.update(request_id=""), "empty request_id in a reply"),
    ("cs/command", lambda m: m.update(request_id=""), "empty request_id in a command"),
    ("cs/variables/platform", lambda m: m.update(request_id=""), "empty request_id in a variable change"),
    ("cs/variables/platform", lambda m: m.update(request_id=7), "request_id not a string"),
    ("cs/variables/platform", lambda m: m.update(max_tilt=3), "unknown variable name"),
    ("platform/variables_spec", lambda m: m["variables"][0].update(name="tilt_max"), "unknown variable in spec"),
    ("glove/state", lambda m: m.update(battery_pct=120), "percent out of range"),
])
def test_invalid_messages_are_rejected(topic, change, why):
    msg = example(topic)
    change(msg)
    with pytest.raises(ValidationError):
        validate(topic, msg)


REQUEST_ID_TOPICS = ("cs/command", "cs/variables/platform", "sys/reply/game_manager")


@pytest.mark.parametrize("topic", REQUEST_ID_TOPICS)
@pytest.mark.parametrize("request_id", ["7", "cs-app-7", "A" * 64])
def test_good_request_ids_are_accepted(topic, request_id):
    validate(topic, {**example(topic), "request_id": request_id})


@pytest.mark.parametrize("topic", REQUEST_ID_TOPICS)
@pytest.mark.parametrize("request_id", ["A" * 65, "cs_app-7", "cs app", "7/8", "é", "7\n8", "7\n"])
def test_bad_request_ids_are_rejected(topic, request_id):
    with pytest.raises(ValidationError):
        validate(topic, {**example(topic), "request_id": request_id})


@pytest.mark.parametrize("topic", ["cs/command", "cs/variables/platform"])
def test_request_id_may_be_null_until_the_control_station_is_cpp(topic):
    validate(topic, {**example(topic), "request_id": None})


@pytest.mark.parametrize("result", T.REPLY_RESULT_VALUES)
def test_every_reply_result_may_have_a_reason(result):
    validate("sys/reply/game_manager", {**example("sys/reply/game_manager"), "result": result, "reason": "busy"})


@pytest.mark.parametrize("result", ["accepted", "done"])
def test_reason_may_be_null_when_nothing_went_wrong(result):
    validate("sys/reply/game_manager", {**example("sys/reply/game_manager"), "result": result, "reason": None})


def test_topic_info_patterns():
    assert T.topic_info("platform/variables_spec")["writer"] == "bridge"
    assert T.topic_info("pid/variables_spec")["writer"] == "auto_controller"
    assert T.topic_info("game/variables_spec")["writer"] == "game_manager"
    assert T.topic_info("cs/variables/vision")["retained"] is True
    assert T.topic_info("sys/online/vision")["writer"] == "vision"
    assert T.topic_info("sys/reply/game_manager")["writer"] == "game_manager"
    with pytest.raises(KeyError):
        T.topic_info("sys/online/simulator")
    with pytest.raises(KeyError):
        T.topic_info("vision/balls")


def test_retained_and_qos_match_if03():
    retained = {t["name"] for t in T.TOPIC_TABLE if t["retained"]}
    assert retained == {"game/state", "plan/distance_map", "vision/maze", "vision/status", "vision/edit_state",
                        "cs/variables/{key}", "{key}/variables_spec", "sys/online/{program}"}
    qos1 = {t["name"] for t in T.TOPIC_TABLE if t["qos"] == 1}
    assert qos1 == retained | {"cs/command", "sys/reply/{program}", "vision/event", "game/warning"}
