"""Tests of the command narrator (auto-controller/tools/command_narrator.py).

TEST PLAN
No broker is needed: the narrator gets the payload bytes as MQTT would deliver them, and the time as a number.

1. Answered     ball samples answered one after the other are one run, summed up when the input stops. A change of
                command topic closes the run; a pause of one second between two samples does not.
2. Not answered samples without a command are their own run. Its reason is the ai/status shortly after the sample and
                its route were both there: a route that comes late moves that moment, a route that came first is
                remembered, and a sample that never gets a route takes the status one ai/status period later.
                A ball seq that comes twice gives both samples their reason.
3. Each sample  with each_sample every ball sample is its own line, with its tilt or its reason, and ai/status
                changes are not printed. A line that came after a waiting sample is printed after it.
4. On change    ai/status and sys/online/auto_controller print once when they change and stay quiet while they
                repeat. A sample decided before any ai/status says so. After the input stopped, the next sequence
                prints its game state and limit again.
5. Limit        a tilt over max_tilt_deg is flagged.
6. Replay       a replayed ball sample is shown as not answered; other replayed messages are ignored.
7. Bad message  a message that fails its schema, or is not JSON, prints the reason instead of a crash, after the
                samples that wait before it.
8. Topics       the followed topics come from shared.topics.
"""
import json
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parents[1]))  # repo root, for `import shared`

from command_narrator import AUTO, BAD, INPUT, NO_COMMAND, ONLINE, PLATFORM_SPEC, CommandNarrator, Line  # noqa: E402

from shared import topics as T  # noqa: E402

MAX_TILT = "max_tilt_deg"  # name from shared/interfaces/variables.json
Event = tuple  # (time_s, topic, payload), or (time_s,) for time passing without a message


def payload(writer: str, **fields) -> bytes:
    return json.dumps({"timestamp_s": 1796378400.0, "seq": 0, "version": 1, "writer": writer, **fields}).encode()


def ball(seq: int, writer: str = "vision") -> bytes:
    return payload(writer, seq=seq, x_mm=-20.0, y_mm=-20.0, vx_mm_s=0.0, vy_mm_s=0.0, is_visible=True,
                   is_predicted=False, is_on_exit=False, frame_age_ms=15.0, meas_x_mm=-20.0, meas_y_mm=-20.0)


def route(ball_seq: int, writer: str = "vision") -> bytes:
    return payload(writer, maze_id="demo", target_cell=None, ball_seq=ball_seq, status="valid",
                   ball_cell={"row": 0, "col": 0},
                   target_points_mm=[[-20.0, 20.0], [20.0, 20.0]], distance_to_exit_cells=3)


def pid_command(ball_seq: int, x_deg: float, y_deg: float) -> bytes:
    return payload("auto_controller", target_tilt_x_deg=x_deg, target_tilt_y_deg=y_deg, ball_seq=ball_seq,
                   maze_id="demo")


def game_state(state: str, mode: str = "simple", writer: str = "game_manager") -> bytes:
    return payload(writer, state=state, mode=mode, game_id="20261204-100000", maze_id="demo", elapsed_s=0.0,
                   cell=None, distance_to_exit_cells=None, progress_pct=0.0, result="none")


def status(value: str, controller: str = "pid", model_version: str | None = None,
           writer: str = "auto_controller") -> bytes:
    return payload(writer, active_controller=controller, status=value, policy=None, model_version=model_version,
                   target_points_mm=[])


def limit(value_deg: float) -> bytes:
    variable = {"name": MAX_TILT, "value": value_deg, "default": 10.0, "min": 0.0, "max": 15.0, "step": 0.5,
                "choices": None, "is_live": True, "description": "Maximum allowed platform tilt angle."}
    return payload("bridge", variables=[variable])


def answered(seq: int, at_s: float, x_deg: float, y_deg: float) -> list[Event]:
    """A ball sample, its route 10 ms later and its PID command 10 ms after that."""
    return [(at_s, T.VISION_BALL, ball(seq)), (at_s + 0.01, T.PLAN_ROUTE, route(seq)),
            (at_s + 0.02, T.CONTROL_TARGET_TILT, pid_command(seq, x_deg, y_deg))]


def play(narrator: CommandNarrator, events: list[Event]) -> list[Line]:
    lines: list[Line] = []
    for at_s, *message in events:
        lines += narrator.message(*message, at_s) if message else narrator.tick(at_s)
    return lines


def texts(lines: list[Line], topic: str) -> list[str]:
    return [text for _who, line_topic, text in lines if line_topic == topic]


# ---------------------------------------------------------------- 1. Answered
def test_answered_samples_are_one_run_summed_up_when_the_input_stops():
    lines = play(CommandNarrator(), [
        (0.0, PLATFORM_SPEC, limit(4.0)),
        *answered(1, at_s=1.00, x_deg=1.0, y_deg=-2.5),
        *answered(2, at_s=1.05, x_deg=3.0, y_deg=0.5),
        (3.0,),
    ])

    assert lines == [
        (INPUT, PLATFORM_SPEC, "max_tilt_deg 4.0"),
        (AUTO, T.CONTROL_TARGET_TILT, "answering each ball sample (from seq 1)"),
        (AUTO, T.CONTROL_TARGET_TILT, "2 ball samples (seq 1..2), all answered | largest tilt 3.00 deg, limit 4.0"),
        (INPUT, T.VISION_BALL, "stopped after 2 ball samples | 2 answered"),
    ]


def test_a_change_of_command_topic_closes_the_run():
    ai_command = payload("auto_controller", target_tilt_x_deg=2.0, target_tilt_y_deg=0.0,
                         model_version="ppo-20261201-2", ball_seq=1, maze_id="demo")
    lines = play(CommandNarrator(), [
        (1.00, T.VISION_BALL, ball(1)), (1.01, T.PLAN_ROUTE, route(1)), (1.02, T.AI_TARGET_TILT, ai_command),
        *answered(2, at_s=1.05, x_deg=1.0, y_deg=1.0),
        (3.0,),
    ])

    assert texts(lines, T.AI_TARGET_TILT) == [
        "answering each ball sample (from seq 1)",
        "1 ball sample (seq 1..1), all answered | largest tilt 2.00 deg",
    ]
    assert texts(lines, T.CONTROL_TARGET_TILT) == [
        "answering each ball sample (from seq 2)",
        "1 ball sample (seq 2..2), all answered | largest tilt 1.00 deg",
    ]


def test_a_pause_of_one_second_between_samples_does_not_end_the_input():
    lines = play(CommandNarrator(), [
        *answered(1, at_s=1.0, x_deg=1.0, y_deg=1.0), (1.5,), (1.95,),
        *answered(2, at_s=2.0, x_deg=1.0, y_deg=1.0), (4.0,),
    ])

    assert texts(lines, T.VISION_BALL) == ["stopped after 2 ball samples | 2 answered"]


# ---------------------------------------------------------------- 2. Not answered
def test_samples_without_a_command_are_their_own_run_with_the_status_right_after_the_decision():
    lines = play(CommandNarrator(), [
        *answered(1, at_s=1.00, x_deg=1.0, y_deg=1.0),
        (1.40, T.VISION_BALL, ball(2)), (1.41, T.PLAN_ROUTE, route(2)),
        (1.42, T.AI_STATUS, status("no_path")),    # the decision on sample 2
        (1.55, T.AI_STATUS, status("ball_lost")),  # the input after it went stale: not about sample 2
        (3.0,),
    ])

    assert texts(lines, T.CONTROL_TARGET_TILT) == [
        "answering each ball sample (from seq 1)",
        "1 ball sample (seq 1..1), all answered | largest tilt 1.00 deg",
    ]
    assert texts(lines, NO_COMMAND) == [
        "ball samples not answered (from seq 2)",
        "1 ball sample (seq 2..2), none answered | ai/status no_path",
    ]
    assert texts(lines, T.VISION_BALL) == ["stopped after 2 ball samples | 1 answered"]


def test_a_route_that_comes_late_moves_the_decision_to_its_arrival():
    lines = play(CommandNarrator(), [
        (4.90, T.AI_STATUS, status("stale_game", controller="none")),
        (5.00, T.VISION_BALL, ball(7)),
        (5.36, T.PLAN_ROUTE, route(7)),            # the ball sample is 360 ms old by now
        (5.37, T.AI_STATUS, status("ball_lost")),
        (5.50, T.AI_STATUS, status("stale_platform")),
        (6.5,),
    ])

    assert texts(lines, NO_COMMAND)[-1] == "1 ball sample (seq 7..7), none answered | ai/status ball_lost"


def test_a_route_that_came_before_its_ball_sample_is_remembered():
    lines = play(CommandNarrator(), [
        (1.00, T.PLAN_ROUTE, route(5)),
        (1.36, T.VISION_BALL, ball(5)),            # the decision: the route is 360 ms old
        (1.37, T.AI_STATUS, status("no_path")),
        (1.45, T.AI_STATUS, status("ball_lost")),  # later than a decision takes: not about sample 5
        (3.0,),
    ])

    assert texts(lines, NO_COMMAND)[-1] == "1 ball sample (seq 5..5), none answered | ai/status no_path"


def test_a_ball_seq_that_comes_twice_gives_both_samples_their_reason():
    lines = play(CommandNarrator(each_sample=True), [
        (0.90, T.AI_STATUS, status("no_path")),
        (1.00, T.VISION_BALL, ball(5)), (1.01, T.PLAN_ROUTE, route(5)),
        (1.02, T.VISION_BALL, ball(5)),  # the same seq again while the first sample still waits
        (3.0,),
    ])

    assert texts(lines, NO_COMMAND) == ["seq 5 not answered | ai/status no_path"] * 2


def test_a_sample_that_never_gets_a_route_takes_the_status_one_period_later():
    lines = play(CommandNarrator(), [
        (0.90, T.AI_STATUS, status("stale_platform", controller="none")),
        (1.00, T.VISION_BALL, ball(9)),
        (1.07, T.AI_STATUS, status("no_path")),
        (1.27, T.AI_STATUS, status("stale_game", controller="none")),
        (3.0,),
    ])

    assert texts(lines, NO_COMMAND)[-1] == "1 ball sample (seq 9..9), none answered | ai/status no_path"


# ---------------------------------------------------------------- 3. Each sample
def test_each_sample_is_its_own_line_in_the_order_of_the_bus():
    lines = play(CommandNarrator(each_sample=True), [
        (0.50, T.GAME_STATE, game_state("playing")),
        *answered(102, at_s=1.00, x_deg=-0.1, y_deg=1.4),
        (1.03, T.AI_STATUS, status("active")),
        (1.36, T.GAME_STATE, game_state("e_stop")),
        (1.40, T.VISION_BALL, ball(105)), (1.41, T.PLAN_ROUTE, route(105)),
        (1.42, T.AI_STATUS, status("e_stop")),
        (1.60, T.GAME_STATE, game_state("playing")),  # the next case starts while sample 105 still waits
        (3.0,),
    ])

    assert lines == [
        (INPUT, T.GAME_STATE, "playing | mode simple | maze demo"),
        (AUTO, T.CONTROL_TARGET_TILT, "seq 102 answered | tilt x -0.10, y 1.40 deg"),
        (INPUT, T.GAME_STATE, "playing -> e_stop | mode simple | maze demo"),
        (AUTO, NO_COMMAND, "seq 105 not answered | ai/status e_stop"),
        (INPUT, T.GAME_STATE, "e_stop -> playing | mode simple | maze demo"),
        (INPUT, T.VISION_BALL, "stopped after 2 ball samples | 1 answered"),
    ]


# ---------------------------------------------------------------- 4. On change
def test_ai_status_is_printed_only_when_it_changes():
    lines = play(CommandNarrator(), [
        (1.0, T.AI_STATUS, status("ball_lost", controller="ai", model_version="ppo-20261201-2")),
        (1.1, T.AI_STATUS, status("ball_lost", controller="ai", model_version="ppo-20261201-2")),
        (1.2, T.AI_STATUS, status("active", controller="ai", model_version="ppo-20261201-2")),
        (1.3, T.AI_STATUS, status("active", controller="ai", model_version="ppo-20261201-2")),
        (1.4, T.AI_STATUS, status("stale_game", controller="none")),
    ])

    assert lines == [
        (AUTO, T.AI_STATUS, "ball_lost | controller ai | model ppo-20261201-2"),
        (AUTO, T.AI_STATUS, "ball_lost -> active | controller ai | model ppo-20261201-2"),
        (AUTO, T.AI_STATUS, "active -> stale_game | controller none"),
    ]


def test_auto_controller_going_offline_is_printed():
    lines = play(CommandNarrator(), [(1.0, ONLINE, b"true"), (2.0, ONLINE, b"true"), (3.0, ONLINE, b"false")])

    assert lines == [(AUTO, ONLINE, "online"), (AUTO, ONLINE, "online -> OFFLINE")]


def test_a_sample_decided_before_any_ai_status_says_so():
    lines = play(CommandNarrator(each_sample=True),
                 [(1.00, T.VISION_BALL, ball(1)), (1.01, T.PLAN_ROUTE, route(1)), (2.0,)])

    assert lines[0] == (AUTO, NO_COMMAND, "seq 1 not answered | no ai/status yet")


def test_the_next_sequence_prints_its_game_state_and_limit_again():
    def sequence(start_s: float) -> list[Event]:
        return [(start_s, PLATFORM_SPEC, limit(4.0)), (start_s + 0.5, T.GAME_STATE, game_state("playing")),
                *answered(1, at_s=start_s + 1.0, x_deg=1.0, y_deg=1.0), (start_s + 3.0,)]

    lines = play(CommandNarrator(), sequence(0.0) + sequence(10.0))

    assert texts(lines, T.GAME_STATE) == ["playing | mode simple | maze demo"] * 2
    assert texts(lines, PLATFORM_SPEC) == ["max_tilt_deg 4.0"] * 2


# ---------------------------------------------------------------- 5. Limit
def test_a_tilt_over_the_limit_is_flagged():
    events = [(0.0, PLATFORM_SPEC, limit(4.0)), *answered(1, at_s=1.00, x_deg=1.0, y_deg=-4.5), (3.0,)]

    assert texts(play(CommandNarrator(), events), T.CONTROL_TARGET_TILT)[-1] == (
        "1 ball sample (seq 1..1), all answered | largest tilt 4.50 deg, limit 4.0 | !! OVER THE LIMIT")
    assert texts(play(CommandNarrator(each_sample=True), events), T.CONTROL_TARGET_TILT) == [
        "seq 1 answered | tilt x 1.00, y -4.50 deg, limit 4.0 | !! OVER THE LIMIT"]


# ---------------------------------------------------------------- 6. Replay
def test_a_replayed_ball_sample_is_not_answered_and_other_replayed_messages_are_ignored():
    lines = play(CommandNarrator(each_sample=True), [
        (0.50, T.GAME_STATE, game_state("playing")),
        (1.00, T.VISION_BALL, ball(113, writer="replay")), (1.01, T.PLAN_ROUTE, route(113, writer="replay")),
        (1.02, T.GAME_STATE, game_state("paused", writer="replay")),
        (1.03, T.AI_STATUS, status("idle", writer="replay")),
        (3.0,),
    ])

    assert lines == [
        (INPUT, T.GAME_STATE, "playing | mode simple | maze demo"),
        (AUTO, NO_COMMAND, "seq 113 not answered | replayed sample"),
        (INPUT, T.VISION_BALL, "stopped after 1 ball sample | 0 answered"),
    ]


# ---------------------------------------------------------------- 7. Bad message
def test_a_message_that_fails_its_schema_or_is_not_json_prints_the_reason():
    narrator = CommandNarrator()

    [(who, topic, text)] = narrator.message(T.AI_STATUS, status("flying"), 1.0)
    assert (who, topic) == (BAD, T.AI_STATUS)
    assert text.startswith("bad message: ") and "flying" in text

    [(who, topic, text)] = narrator.message(T.VISION_BALL, b"not json", 2.0)
    assert (who, topic) == (BAD, T.VISION_BALL)
    assert text.startswith("bad message: ")


def test_a_bad_message_is_printed_after_the_sample_that_waits_before_it():
    lines = play(CommandNarrator(each_sample=True), [
        (1.00, T.VISION_BALL, ball(1)), (1.01, T.PLAN_ROUTE, route(1)),
        (1.05, T.AI_STATUS, b"not json"),
        (3.0,),
    ])

    assert [who for who, _topic, _text in lines[:2]] == [AUTO, BAD]


# ---------------------------------------------------------------- 8. Topics
def test_the_followed_topics_come_from_shared_topics():
    assert sorted(CommandNarrator().topics()) == sorted([
        T.VISION_BALL, T.PLAN_ROUTE, T.AI_TARGET_TILT, T.CONTROL_TARGET_TILT, T.AI_STATUS, T.GAME_STATE,
        T.variables_spec("platform"), T.sys_online("auto_controller"),
    ])
