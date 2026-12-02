"""Tests of A · Tilting Platform (design document A.9).

    python run_test.py --list
    python run_test.py <TEST-ID> [--input DIR]

Inputs are in fixtures/<TEST-ID>/. Each test prints PASS or FAIL for every check;
see shared/testing/runner.py for the helpers (check, load_json, play_fixture, observe, checklist).
"""
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))  # repo root, for `import shared`

from shared import topics as T  # noqa: E402
from shared.bus import now_s  # noqa: E402
from shared.interfaces import ValidationError, validate  # noqa: E402
from shared.testing import TestSuite  # noqa: E402
from fixtures.laptop_stand_in import BridgeProcess, LaptopStandIn  # noqa: E402
from fixtures.state_monitor import StateMonitor  # noqa: E402

suite = TestSuite(__file__)


@suite.test("A-T1", "Two-axis tilt", requirement="A-R1")
def a_t1(t):
    t.not_implemented()


@suite.test("A-T2", "Glove control", requirement="A-R2")
def a_t2(t):
    t.not_implemented()


@suite.test("A-T3", "Laptop commands", requirement="A-R3")
def a_t3(t):
    params = t.load_json("params.json")
    cases_file = t.load_json("cases.json")
    cases = [{**cases_file["defaults"], **case} for case in cases_file["cases"]]
    require_no_bridge(t)

    laptop = LaptopStandIn(t.host, t.port, params["game_state_rate_hz"])
    bridge = BridgeProcess(params["serial_port"], t.host, t.port, t.test_id)
    try:  # inside, so a failed start still stops whatever did start
        laptop.start()
        bridge.start()
        print(f"  bridge on {params['serial_port']}, its log: {bridge.log_path}")
        max_tilt_deg = wait_until_platform_ready(laptop, bridge, params)
        print(f"  max_tilt_deg = {max_tilt_deg} (from platform/variables_spec)")
        for case in cases:
            run_target_case(t, laptop, case, params, max_tilt_deg)
    finally:
        bridge.stop()
        laptop.close()


def require_no_bridge(t) -> None:
    """The test starts its own bridge, so none may run already."""
    t.require_broker()
    if t.observe([T.PLATFORM_STATE], 0.5):
        raise AssertionError("platform/state is already on the bus: stop the running bridge, the test starts its own")


def bridge_silent(bridge, params) -> str:
    """Why no platform/state came from the bridge the test started."""
    if bridge.has_exited():
        return f"the bridge stopped, see {bridge.log_path}"
    return f"no platform/state from the bridge: is the board (or tools/pretend_esp32.py) on {params['serial_port']}?"


def wait_until_platform_ready(laptop, bridge, params) -> float:
    """The bridge publishes platform/state and its spec, and the board follows commands (no E-stop, no fault)."""
    if not laptop.wait_for(lambda msg: True, params["bridge_start_timeout_s"]):
        raise AssertionError(bridge_silent(bridge, params))
    # platform/state and the spec are separate messages: the spec may arrive a moment later
    if not laptop.wait_for(lambda msg: laptop.platform_variable("max_tilt_deg") is not None,
                           params["bridge_start_timeout_s"]):
        raise AssertionError("no platform/variables_spec from the bridge")
    max_tilt_deg = laptop.platform_variable("max_tilt_deg")

    laptop.set_game("playing", "ai", "demo")  # a fresh game/state, so the board sees the laptop
    if not laptop.wait_for(lambda msg: not msg["is_e_stop"] and msg["fault"] == "none", params["level_timeout_s"]):
        msg = laptop.latest_platform_state()
        raise AssertionError(f"the platform does not take commands: is_e_stop = {msg['is_e_stop']}, "
                             f"fault = {msg['fault']} (clear the E-stop; on the board, keep the plate level "
                             f"until the IMU is calibrated)")
    return max_tilt_deg


def run_target_case(t, laptop, case, params, max_tilt_deg) -> None:
    """Set the game/state of the case, stream its target, check the platform/state seen during the stream."""
    laptop.set_game(case["state"], case["mode"], case["maze_id"], case["game_state_age_ms"])
    time.sleep(params["settle_s"])  # the board gets the new HostState first

    x_deg, y_deg = case["target"]
    period_s = 1.0 / params["target_rate_hz"]
    stream_start = now_s()
    stream_end_mono = time.monotonic() + params["stream_s"]
    while time.monotonic() < stream_end_mono:
        laptop.send_target(case["topic"], x_deg, y_deg, case["target_maze_id"], case["writer"])
        time.sleep(period_s)
    stream_end = now_s()
    time.sleep(params["after_stream_s"])  # a rejected target must not move the plate late either

    tol = params["tolerance_deg"]
    if case["expect"] == "applied":
        check_applied(t, case, laptop.platform_states_between(stream_start, stream_end), max_tilt_deg, tol)
    else:
        check_rejected(t, case, laptop.platform_states_between(stream_start, stream_end + params["after_stream_s"]), tol)

    # the next case starts from a level plate: no targets, so the command timeout levels it
    if not laptop.wait_for(lambda msg: msg["source"] == "none" and is_level(msg, tol), params["level_timeout_s"]):
        raise AssertionError(f"the plate did not level after '{case['name']}': {laptop.latest_platform_state()}")


def check_applied(t, case, states, max_tilt_deg, tol) -> None:
    """The board follows the target from the matching source, clamped to max_tilt_deg, never beyond it."""
    x_deg, y_deg = case["target"]
    want = (clamp(x_deg, max_tilt_deg), clamp(y_deg, max_tilt_deg))
    want_source = "ai" if case["topic"] == T.AI_TARGET_TILT else "simple"
    if not states:
        t.check(f"{case['name']}: applied", False, "no platform/state during the stream")
        return
    last = states[-1]
    got = (last["applied_tilt_x_deg"], last["applied_tilt_y_deg"])
    beyond = [m for m in states if max(abs(m["applied_tilt_x_deg"]), abs(m["applied_tilt_y_deg"])) > max_tilt_deg + tol]
    ok = (last["source"] == want_source and abs(got[0] - want[0]) <= tol and abs(got[1] - want[1]) <= tol
          and not beyond)
    t.check(f"{case['name']}: applied", ok,
            f"target ({x_deg:g}, {y_deg:g}) -> want ({want[0]:g}, {want[1]:g}) from {want_source}; "
            f"got ({got[0]:.2f}, {got[1]:.2f}) from {last['source']}"
            + (f"; {len(beyond)} messages beyond max_tilt_deg" if beyond else ""))


def check_rejected(t, case, states, tol) -> None:
    """The plate never follows: every platform/state has source none and a level applied tilt."""
    followed = [m for m in states if m["source"] != "none" or not is_level(m, tol)]
    worst = max((max(abs(m["applied_tilt_x_deg"]), abs(m["applied_tilt_y_deg"])) for m in states), default=0.0)
    t.check(f"{case['name']}: rejected", bool(states) and not followed,
            f"{len(states)} platform/state, {len(followed)} followed the target, largest applied tilt {worst:.2f} deg"
            if states else "no platform/state during the stream")


def is_level(msg, tol) -> bool:
    return abs(msg["applied_tilt_x_deg"]) <= tol and abs(msg["applied_tilt_y_deg"]) <= tol


def clamp(value, limit):
    return max(-limit, min(limit, value))


STATE_TOPICS = (T.PLATFORM_STATE, T.GLOVE_STATE)


@suite.test("A-T4", "State publishing", requirement="A-R4")
def a_t4(t):
    params = t.load_json("params.json")
    require_no_bridge(t)

    monitor = StateMonitor(t.host, t.port, STATE_TOPICS, f"ondos-test-{t.test_id}")
    bridge = BridgeProcess(params["serial_port"], t.host, t.port, t.test_id)
    try:  # inside, so a failed start still stops whatever did start
        monitor.start()
        bridge.start()
        print(f"  bridge on {params['serial_port']}, its log: {bridge.log_path}")
        if not monitor.wait_for_first(T.PLATFORM_STATE, params["bridge_start_timeout_s"]):
            raise AssertionError(bridge_silent(bridge, params))
        time.sleep(params["warmup_s"])  # the bridge's first messages come while it is still starting
        print(f"  watching {', '.join(STATE_TOPICS)} for {params['monitor_s']:g} s")
        window = monitor.record(params["monitor_s"])
        for topic in STATE_TOPICS:
            arrivals = monitor.arrivals_between(topic, *window)
            check_fields(t, topic, arrivals)
            check_rate(t, topic, arrivals, window, params["min_rate_hz"])
            check_gaps(t, topic, arrivals, window, params["max_gap_ms"])
    finally:
        bridge.stop()
        monitor.close()


def check_fields(t, topic, arrivals) -> None:
    """Every message has the IF-02 fields (schema of the topic, envelope included) and comes from the bridge."""
    if not arrivals:
        t.check(f"{topic}: IF-02 fields", False, f"no {topic} at all{NO_MESSAGES_HINT.get(topic, '')}")
        return
    writer = T.topic_info(topic)["writer"]
    errors = []
    for _, msg in arrivals:
        try:
            validate(topic, msg)
            if msg["writer"] != writer:
                raise ValidationError(f"{topic}: writer is {msg['writer']}, not {writer}")
        except ValidationError as e:
            errors.append(e)
    t.check(f"{topic}: IF-02 fields", not errors,
            f"{len(arrivals)} messages, {len(errors)} wrong" + (f"; first: {errors[0].message}" if errors else ""))


NO_MESSAGES_HINT = {
    T.GLOVE_STATE: " (board: is the glove on and paired? pretend_esp32.py: started with --glove? "
                   "see fixtures/A-T4/README.md)",
}


def check_rate(t, topic, arrivals, window, min_rate_hz) -> None:
    """Messages per second over the whole window, so a topic that stops early counts as slow."""
    duration_s = window[1] - window[0]
    rate_hz = len(arrivals) / duration_s
    t.check(f"{topic}: rate", rate_hz >= min_rate_hz,
            f"{len(arrivals)} messages in {duration_s:.2f} s = {rate_hz:.1f} Hz (need >= {min_rate_hz:g} Hz)")


def check_gaps(t, topic, arrivals, window, max_gap_ms) -> None:
    """No gap above max_gap_ms between two arrivals, counting from the start and up to the end of the window.

    The detail also says where a gap came from: the bridge's own timestamps (timestamp_s) show a gap the bridge
    made (or the board, before it); missing seq numbers are messages lost between the bridge and the test.
    """
    times = [window[0]] + [arrived for arrived, _ in arrivals] + [window[1]]
    gaps_ms = [(b - a) * 1000 for a, b in zip(times, times[1:])]
    over = [g for g in gaps_ms if g > max_gap_ms]
    stamped = [msg for _, msg in arrivals if is_stamped(msg)]
    stamp_gap_ms = max(((b["timestamp_s"] - a["timestamp_s"]) * 1000 for a, b in zip(stamped, stamped[1:])),
                       default=0.0)
    missing_seq = sum(max(0, b["seq"] - a["seq"] - 1) for a, b in zip(stamped, stamped[1:]))
    t.check(f"{topic}: gaps", not over,
            f"largest {max(gaps_ms):.0f} ms (allowed {max_gap_ms:g} ms), {len(over)} above; "
            f"in the bridge's timestamp_s: largest {stamp_gap_ms:.0f} ms; {missing_seq} seq missing")


def is_stamped(msg) -> bool:
    """A number in timestamp_s and an integer in seq. check_fields reports a message without them; the gap check
    only skips it, so a broken message cannot stop the checks that follow."""
    if not isinstance(msg, dict):
        return False
    timestamp_s, seq = msg.get("timestamp_s"), msg.get("seq")
    is_number = isinstance(timestamp_s, (int, float)) and not isinstance(timestamp_s, bool)
    is_integer = isinstance(seq, int) and not isinstance(seq, bool)
    return is_number and is_integer


@suite.test("A-T5", "Safe state", requirement="A-R5")
def a_t5(t):
    t.not_implemented()


if __name__ == "__main__":
    suite.main()
