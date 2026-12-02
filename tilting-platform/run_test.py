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
from shared.testing import TestSuite  # noqa: E402
from fixtures.laptop_stand_in import BridgeProcess, LaptopStandIn  # noqa: E402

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
    t.require_broker()
    if t.observe([T.PLATFORM_STATE], 0.5):
        raise AssertionError("platform/state is already on the bus: stop the running bridge, the test starts its own")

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


def wait_until_platform_ready(laptop, bridge, params) -> float:
    """The bridge publishes platform/state and its spec, and the board follows commands (no E-stop, no fault)."""
    if not laptop.wait_for(lambda msg: True, params["bridge_start_timeout_s"]):
        if bridge.has_exited():
            raise AssertionError(f"the bridge stopped, see {bridge.log_path}")
        raise AssertionError(f"no platform/state from the bridge: is the board (or tools/pretend_esp32.py) "
                             f"on {params['serial_port']}?")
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


@suite.test("A-T4", "State publishing", requirement="A-R4")
def a_t4(t):
    t.not_implemented()


@suite.test("A-T5", "Safe state", requirement="A-R5")
def a_t5(t):
    t.not_implemented()


if __name__ == "__main__":
    suite.main()
