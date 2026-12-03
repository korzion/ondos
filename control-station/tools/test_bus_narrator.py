"""Tests of the bus narrator (control-station/tools/bus_narrator.py).

TEST PLAN
No broker is needed: the narrator gets the payload bytes as MQTT would deliver them.

1. Every time   cs/command, game/warning, vision/maze and cs/variables/<key> print each message.
2. On change    game/state prints a transition once and stays quiet while it repeats; a change of mode or result
                prints too. vision/edit_state, platform/state and sys/online print only when they change.
3. Specs        the first spec of a key lists its values, a repeat prints nothing, a change prints only that value.
4. Replay       a replayed game/state is followed apart from the live one and is labelled REPLAY.
5. Bad message  a message that fails its schema, or is not JSON, prints the reason instead of a crash.
6. Topics       the followed topics come from shared.topics and include one per config key and per program.
"""
import json
import sys
from datetime import datetime
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parents[1]))  # repo root, for `import shared`

from bus_narrator import BusNarrator  # noqa: E402

from shared import topics as T  # noqa: E402

CLOCK = datetime(2026, 12, 4, 10, 0, 0)
GAME_ID = "20261204-100000"
KP, KD = "pid_kp_deg_per_mm", "pid_kd_deg_per_mm_s"  # names from shared/interfaces/variables.json
TIME_WIDTH = len("10:00:00.000  ")


def payload(writer: str, **fields) -> bytes:
    return json.dumps({"timestamp_s": 1796378400.0, "seq": 0, "version": 1, "writer": writer, **fields}).encode()


def game_state(state: str, writer: str = "game_manager", mode: str = "simple", result: str = "none") -> bytes:
    return payload(writer, state=state, mode=mode, game_id=GAME_ID, maze_id="demo", elapsed_s=0.0, cell=None,
                   distance_to_exit_cells=None, progress_pct=0.0, result=result)


def edit_state(state: str, reason: str | None = None) -> bytes:
    return payload("vision", state=state, maze_id="demo", game_id=None, reason=reason)


def platform_state(is_e_stop: bool) -> bytes:
    return payload("bridge", tilt_x_deg=0.0, tilt_y_deg=0.0, applied_tilt_x_deg=0.0, applied_tilt_y_deg=0.0,
                   source="simple", mode="simple", mode_button_presses=0, is_e_stop=is_e_stop,
                   is_laptop_connected=True, is_glove_connected=True, fault="none")


def spec(*values: float) -> bytes:
    names = (KP, KD)
    return payload("auto_controller", variables=[{"name": name, "value": value, "default": value, "min": 0.0,
                                                  "max": 10.0, "step": 0.1, "choices": None, "is_live": True,
                                                  "description": name}
                                                 for name, value in zip(names, values)])


def lines(narrator: BusNarrator, *messages: tuple[str, bytes]) -> list[str]:
    printed = [narrator.line(topic, body, clock=CLOCK) for topic, body in messages]
    return [line for line in printed if line is not None]


# 1. Every time ---------------------------------------------------------------------------------------------------

def test_every_command_is_printed_with_its_options() -> None:
    start = payload("cs_app", cmd="start", mode=None, file=None, speed=None)
    replay = payload("cs_app", cmd="replay", mode=None, file="20261204-100000.jsonl", speed=2)
    printed = lines(BusNarrator(), (T.CS_COMMAND, start), (T.CS_COMMAND, start), (T.CS_COMMAND, replay))
    assert len(printed) == 3
    assert printed[0] == "10:00:00.000       APP -> cs/command                  start"
    assert printed[2].endswith("replay file 20261204-100000.jsonl speed 2")


def test_warning_maze_and_variables_are_printed_every_time() -> None:
    warning = payload("game_manager", kind="not_moving", intensity_pct=60)
    variables = payload("cs_app", **{KP: 12.0})
    printed = lines(BusNarrator(), (T.GAME_WARNING, warning), (T.GAME_WARNING, warning),
                    (T.cs_variables("pid"), variables))
    assert len(printed) == 3
    assert "WARNING not_moving (60 %)" in printed[0]
    assert printed[2].endswith(f"set {KP}=12.0")


# 2. On change ----------------------------------------------------------------------------------------------------

def test_game_state_prints_the_transition_once() -> None:
    printed = lines(BusNarrator(), (T.GAME_STATE, game_state("ready")), (T.GAME_STATE, game_state("playing")),
                    (T.GAME_STATE, game_state("playing")), (T.GAME_STATE, game_state("playing")))
    assert len(printed) == 2
    assert "GM -> game/state" in printed[1]
    assert f"ready -> playing | mode simple | game {GAME_ID} | maze demo" in printed[1]


def test_game_state_prints_a_new_result_and_mode() -> None:
    printed = lines(BusNarrator(), (T.GAME_STATE, game_state("playing")),
                    (T.GAME_STATE, game_state("finished", result="completed")),
                    (T.GAME_STATE, game_state("finished", mode="ai", result="completed")))
    assert len(printed) == 3
    assert printed[1].endswith("playing -> finished | mode simple | game 20261204-100000 | maze demo "
                               "| result completed")
    assert "| mode ai |" in printed[2]


def test_edit_state_platform_and_online_print_only_changes() -> None:
    printed = lines(BusNarrator(),
                    (T.VISION_EDIT_STATE, edit_state("clear")), (T.VISION_EDIT_STATE, edit_state("clear")),
                    (T.VISION_EDIT_STATE, edit_state("hand_present", "hand")),
                    (T.PLATFORM_STATE, platform_state(False)), (T.PLATFORM_STATE, platform_state(False)),
                    (T.PLATFORM_STATE, platform_state(True)),
                    (T.sys_online("vision"), b"true"), (T.sys_online("vision"), b"true"),
                    (T.sys_online("vision"), b"false"))
    assert [line[TIME_WIDTH:] for line in printed] == [
        "  VISION -> vision/edit_state           playfield clear",
        "  VISION -> vision/edit_state           playfield hand_present (hand)",
        "  BRIDGE -> platform/state              e-stop off | fault none | mode simple | source simple",
        "  BRIDGE -> platform/state              E-STOP ON | fault none | mode simple | source simple",
        "  VISION -> sys/online/vision           online",
        "  VISION -> sys/online/vision           OFFLINE",
    ]


# 3. Specs --------------------------------------------------------------------------------------------------------

def test_a_spec_prints_its_values_then_only_what_changed() -> None:
    topic = T.variables_spec("pid")
    printed = lines(BusNarrator(), (topic, spec(1.0, 0.5)), (topic, spec(1.0, 0.5)), (topic, spec(10.0, 0.5)))
    assert len(printed) == 2
    assert printed[0].endswith(f"2 variables: {KP}=1.0, {KD}=0.5")
    assert printed[1].endswith(f"now in use: {KP}=10.0")


# 4. Replay -------------------------------------------------------------------------------------------------------

def test_a_replayed_game_state_is_followed_apart_from_the_live_one() -> None:
    printed = lines(BusNarrator(), (T.GAME_STATE, game_state("playing")),
                    (T.GAME_STATE, game_state("paused", writer="replay")),
                    (T.GAME_STATE, game_state("playing")))
    assert len(printed) == 2
    assert "REPLAY -> game/state" in printed[1]


# 5. Bad message --------------------------------------------------------------------------------------------------

def test_a_bad_message_prints_the_reason() -> None:
    no_cmd = payload("cs_app", mode=None, file=None, speed=None)
    printed = lines(BusNarrator(), (T.CS_COMMAND, no_cmd), (T.CS_COMMAND, b"{not json"))
    assert len(printed) == 2
    assert all("!! -> cs/command" in line and "bad message:" in line for line in printed)
    assert "'cmd'" in printed[0]


# 6. Topics -------------------------------------------------------------------------------------------------------

def test_the_followed_topics_come_from_shared_topics() -> None:
    topics = BusNarrator().topics()
    assert len(topics) == len(set(topics))
    for topic in (T.CS_COMMAND, T.GAME_STATE, T.GAME_WARNING, T.VISION_EDIT_STATE, T.VISION_MAZE, T.PLATFORM_STATE):
        assert topic in topics
    for key in T.CONFIG_KEY_VALUES:
        assert T.cs_variables(key) in topics and T.variables_spec(key) in topics
    for program in T.WRITER_VALUES:
        assert T.sys_online(program) in topics
