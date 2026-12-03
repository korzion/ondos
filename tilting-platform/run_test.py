"""Tests of A · Tilting Platform (design document A.9).

    python run_test.py --list
    python run_test.py <TEST-ID> [--input DIR]

Inputs are in fixtures/<TEST-ID>/. Each test prints PASS or FAIL for every check;
see shared/testing/runner.py for the helpers (check, load_json, play_fixture, observe, checklist).
"""
from __future__ import annotations

from dataclasses import dataclass
import math
import sys
import threading
import time
from pathlib import Path
from typing import Any

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))  # repo root, for `import shared`

from shared import topics as T  # noqa: E402
from shared.bus import now_s  # noqa: E402
from shared.interfaces import ValidationError, validate  # noqa: E402
from shared.testing import TestSuite  # noqa: E402
from fixtures.laptop_stand_in import BridgeProcess, LaptopStandIn  # noqa: E402
from fixtures.state_monitor import StateMonitor  # noqa: E402

suite = TestSuite(__file__)

_A_T2_OBSERVE_TAIL_S = 1.0
_A_T2_GAME_ID = "20261204-140500"
_A_T2_GAME_STATE_RATE_HZ = 10.0
_A_T2_ANGLE_EPS_DEG = 0.05
_A_T2_IMU_BOUND_TOL_DEG = 0.5  # small IMU measurement noise margin, separate from tracking tolerance
_A_T2_HAND_MATCH_TOL_DEG = 0.5
_A_T2_BOUNDARY_MARGIN_S = 0.05
_A_T2_STARTUP_GRACE_S = 0.5
_A_T2_CLEANUP_WAIT_S = 0.25


@dataclass(frozen=True)
class AT2Params:
    max_tilt_deg: float
    glove_gain: float
    deadzone_deg: float
    tolerance_deg: float
    settle_timeout_s: float


def _a_t2_is_finite(value: object) -> bool:
    return isinstance(value, (int, float)) and not isinstance(value, bool) and math.isfinite(value)


def _a_t2_clamp(value: float, limit: float) -> float:
    return max(-limit, min(limit, value))


def _a_t2_expected_tilt(hand_deg: float, gain: float, deadzone_deg: float, max_tilt_deg: float) -> float:
    mag = abs(hand_deg) - deadzone_deg
    if mag <= 0.0:
        return 0.0
    return _a_t2_clamp(math.copysign(mag * gain, hand_deg), max_tilt_deg)


def _validate_a_t2_fixture(cfg: dict[str, Any]) -> tuple[bool, str]:
    if not isinstance(cfg.get("maze_id"), str) or not cfg["maze_id"].strip():
        return False, "invalid maze_id"
    if cfg.get("mode") != "glove":
        return False, "mode must be 'glove'"
    for key in ("tolerance_deg", "settle_timeout_s", "sample_rate_hz"):
        if not _a_t2_is_finite(cfg.get(key)) or float(cfg[key]) <= 0.0:
            return False, f"invalid positive number {key!r}"
    steps = cfg.get("steps")
    if not isinstance(steps, list) or not steps:
        return False, "steps must be a non-empty list"
    settle_s = float(cfg["settle_timeout_s"])
    for idx, step in enumerate(steps, start=1):
        if (
            not isinstance(step, dict)
            or not _a_t2_is_finite(step.get("hand_tilt_x_deg"))
            or not _a_t2_is_finite(step.get("hand_tilt_y_deg"))
            or not _a_t2_is_finite(step.get("hold_s"))
            or float(step["hold_s"]) <= settle_s + _A_T2_BOUNDARY_MARGIN_S
        ):
            return False, f"step {idx} has invalid fields or hold_s too short for settle_timeout_s"
    return True, f"{len(steps)} glove steps valid"


def _extract_a_t2_params(
    observed: list[tuple[str, Any, float]],
) -> tuple[float, float, float] | None:
    max_tilt_deg: float | None = None
    glove_gain: float | None = None
    deadzone_deg: float | None = None
    spec_topic = T.variables_spec("platform")
    for topic, msg, _ in observed:
        if topic != spec_topic or not isinstance(msg, dict):
            continue
        for var in msg.get("variables", []):
            name, value = var.get("name"), var.get("value")
            if name == "max_tilt_deg" and _a_t2_is_finite(value) and float(value) > 0.0:
                max_tilt_deg = float(value)
            elif name == "glove_gain" and _a_t2_is_finite(value) and float(value) >= 0.0:
                glove_gain = float(value)
            elif name == "glove_deadzone_deg" and _a_t2_is_finite(value) and float(value) >= 0.0:
                deadzone_deg = float(value)
    if max_tilt_deg is None or glove_gain is None or deadzone_deg is None:
        return None
    return max_tilt_deg, glove_gain, deadzone_deg


def _cleanup_a_t2_game_state(game_bus: Any, maze_id: str, wait_s: float = _A_T2_CLEANUP_WAIT_S) -> None:
    game_bus.publish(
        T.GAME_STATE,
        {
            "state": "setup",
            "mode": "glove",
            "game_id": None,
            "maze_id": maze_id,
            "elapsed_s": 0.0,
            "cell": {"row": 0, "col": 0},
            "distance_to_exit_cells": 0,
            "progress_pct": 0.0,
            "result": "none",
        },
    )
    if wait_s > 0.0:
        time.sleep(wait_s)
    if not hasattr(game_bus, "clear_retained"):
        raise RuntimeError("Bus does not implement clear_retained()")
    game_bus.clear_retained(T.GAME_STATE)


def _stream_a_t2_inputs(
    cfg: dict[str, Any],
    host: str,
    port: int,
    step_windows: list[tuple[dict[str, Any], float, float]],
    stream_errors: list[str],
) -> None:
    from shared.bus import Bus

    game_bus = Bus("game_manager", host, port)
    game_period_s = 1.0 / _A_T2_GAME_STATE_RATE_HZ
    try:
        game_bus.connect()
        t_epoch_s = time.time()
        next_game_s = t_epoch_s
        for step in cfg["steps"]:
            t_start_s = time.time()
            deadline_s = t_start_s + float(step["hold_s"])
            while True:
                now_s = time.time()
                if now_s >= next_game_s:
                    game_bus.publish(
                        T.GAME_STATE,
                        {
                            "state": "playing",
                            "mode": "glove",
                            "game_id": _A_T2_GAME_ID,
                            "maze_id": cfg["maze_id"],
                            "elapsed_s": max(0.0, now_s - t_epoch_s),
                            "cell": {"row": 0, "col": 0},
                            "distance_to_exit_cells": 1,
                            "progress_pct": 0.0,
                            "result": "none",
                        },
                    )
                    next_game_s = now_s + game_period_s
                remaining_s = deadline_s - time.time()
                if remaining_s <= 0.0:
                    break
                time.sleep(min(game_period_s, remaining_s))
            step_windows.append((step, t_start_s, time.time()))
    except Exception as exc:
        stream_errors.append(f"{type(exc).__name__}: {exc}")
    finally:
        try:
            _cleanup_a_t2_game_state(game_bus, cfg["maze_id"])
        except Exception as exc:
            stream_errors.append(f"cleanup {type(exc).__name__}: {exc}")
        game_bus.close()


def _live_topic_samples(
    observed: list[tuple[str, Any, float]], topic_name: str, min_t_s: float | None
) -> list[tuple[dict[str, Any], float]]:
    return [
        (msg, t_s)
        for topic, msg, t_s in observed
        if topic == topic_name
        and isinstance(msg, dict)
        and msg.get("writer") != "replay"
        and (min_t_s is None or t_s >= min_t_s)
    ]


def _check_a_t2_safety(
    glove_samples: list[tuple[dict[str, Any], float]],
    platform_samples: list[tuple[dict[str, Any], float]],
    max_tilt_deg: float,
) -> tuple[list[str], list[str], list[str]]:
    schema_errors: list[str] = []
    fault_errors: list[str] = []
    bound_errors: list[str] = []

    for idx, (msg, _) in enumerate(glove_samples):
        try:
            validate(T.GLOVE_STATE, msg)
        except ValidationError as exc:
            schema_errors.append(f"glove[{idx}]: {exc}")

    for idx, (msg, _) in enumerate(platform_samples):
        try:
            validate(T.PLATFORM_STATE, msg)
        except ValidationError as exc:
            schema_errors.append(f"platform[{idx}]: {exc}")
            continue
        if msg["is_e_stop"] or msg["fault"] != "none":
            fault_errors.append(f"platform[{idx}]: is_e_stop={msg['is_e_stop']}, fault={msg['fault']}")
        ax, ay = float(msg["applied_tilt_x_deg"]), float(msg["applied_tilt_y_deg"])
        tx, ty = float(msg["tilt_x_deg"]), float(msg["tilt_y_deg"])
        if (
            max(abs(ax), abs(ay)) > max_tilt_deg + _A_T2_ANGLE_EPS_DEG
            or max(abs(tx), abs(ty)) > max_tilt_deg + _A_T2_IMU_BOUND_TOL_DEG
        ):
            bound_errors.append(f"platform[{idx}]: applied=({ax:.2f},{ay:.2f}) imu=({tx:.2f},{ty:.2f})")

    return schema_errors, fault_errors, bound_errors


def _check_a_t2_state(
    glove_samples: list[tuple[dict[str, Any], float]],
    platform_samples: list[tuple[dict[str, Any], float]],
    start_t_s: float,
) -> list[str]:
    errors: list[str] = []
    check_after_s = start_t_s + _A_T2_STARTUP_GRACE_S
    for idx, (msg, t_s) in enumerate(glove_samples):
        if t_s < check_after_s:
            continue
        if not msg.get("is_connected") or not msg.get("is_calibrated"):
            errors.append(
                f"glove[{idx}]: connected={msg.get('is_connected')}, calibrated={msg.get('is_calibrated')}"
            )
    for idx, (msg, t_s) in enumerate(platform_samples):
        if t_s < check_after_s:
            continue
        if (
            msg.get("source") != "glove"
            or msg.get("mode") != "glove"
            or not msg.get("is_laptop_connected")
            or not msg.get("is_glove_connected")
        ):
            errors.append(
                f"platform[{idx}]: source={msg.get('source')}, mode={msg.get('mode')}, "
                f"laptop={msg.get('is_laptop_connected')}, glove={msg.get('is_glove_connected')}"
            )
    return errors


def _check_a_t2_step(
    name: str,
    step: dict[str, Any],
    t_start_s: float,
    t_end_s: float,
    glove_samples: list[tuple[dict[str, Any], float]],
    platform_samples: list[tuple[dict[str, Any], float]],
    params: AT2Params,
) -> str | None:
    win_start = t_start_s + _A_T2_BOUNDARY_MARGIN_S
    win_end = t_end_s - _A_T2_BOUNDARY_MARGIN_S
    g_win = [(msg, t_s) for msg, t_s in glove_samples if win_start <= t_s <= win_end]
    if not g_win:
        return f"{name}: missing glove samples in window"

    hx_ref, hy_ref = float(step["hand_tilt_x_deg"]), float(step["hand_tilt_y_deg"])
    for msg, _ in g_win:
        if (
            abs(float(msg["hand_tilt_x_deg"]) - hx_ref) > _A_T2_HAND_MATCH_TOL_DEG
            or abs(float(msg["hand_tilt_y_deg"]) - hy_ref) > _A_T2_HAND_MATCH_TOL_DEG
        ):
            return (
                f"{name}: glove/state ({msg['hand_tilt_x_deg']:.2f},{msg['hand_tilt_y_deg']:.2f}) "
                f"!= fixture ({hx_ref:.2f},{hy_ref:.2f})"
            )

    exp_x = _a_t2_expected_tilt(hx_ref, params.glove_gain, params.deadzone_deg, params.max_tilt_deg)
    exp_y = _a_t2_expected_tilt(hy_ref, params.glove_gain, params.deadzone_deg, params.max_tilt_deg)
    post_settle = [
        (msg, t_s)
        for msg, t_s in platform_samples
        if (t_start_s + params.settle_timeout_s) <= t_s <= win_end
    ]
    if not post_settle:
        return f"{name}: no platform samples after settle_timeout_s"

    for msg, _ in post_settle:
        if (
            abs(float(msg["tilt_x_deg"]) - exp_x) > params.tolerance_deg
            or abs(float(msg["tilt_y_deg"]) - exp_y) > params.tolerance_deg
        ):
            return (
                f"{name}: expected=({exp_x:.1f},{exp_y:.1f}) "
                f"imu=({msg['tilt_x_deg']:.2f},{msg['tilt_y_deg']:.2f})"
            )
    return None


def _check_a_t2_tracking(
    step_windows: list[tuple[dict[str, Any], float, float]],
    glove_samples: list[tuple[dict[str, Any], float]],
    platform_samples: list[tuple[dict[str, Any], float]],
    params: AT2Params,
) -> list[str]:
    failures: list[str] = []
    for idx, (step, t_start_s, t_end_s) in enumerate(step_windows, start=1):
        err = _check_a_t2_step(
            step.get("name", f"step_{idx}"),
            step,
            t_start_s,
            t_end_s,
            glove_samples,
            platform_samples,
            params,
        )
        if err:
            failures.append(err)
    return failures


@suite.test("A-T1", "Two-axis tilt", requirement="A-R1")
def a_t1(t):
    t.not_implemented()


@suite.test("A-T2", "Glove control", requirement="A-R2")
def a_t2(t):
    cfg = t.load_json("glove_data.json")
    cfg_ok, cfg_detail = _validate_a_t2_fixture(cfg)
    t.check("glove_data.json fixture is valid", cfg_ok, cfg_detail)
    if not cfg_ok:
        return

    t.require_broker()
    step_windows: list[tuple[dict[str, Any], float, float]] = []
    stream_errors: list[str] = []
    total_duration_s = sum(float(s["hold_s"]) for s in cfg["steps"]) + _A_T2_OBSERVE_TAIL_S
    stream_thread = threading.Thread(
        target=_stream_a_t2_inputs,
        args=(cfg, t.host, t.port, step_windows, stream_errors),
        daemon=True,
    )
    observed = t.observe(
        [T.GLOVE_STATE, T.PLATFORM_STATE, T.variables_spec("platform")],
        total_duration_s,
        start=stream_thread.start,
    )
    stream_thread.join(timeout=2.0)

    min_t_s = step_windows[0][1] if step_windows else None
    glove_samples = _live_topic_samples(observed, T.GLOVE_STATE, min_t_s)
    platform_samples = _live_topic_samples(observed, T.PLATFORM_STATE, min_t_s)
    t.check(
        "received glove/state and platform/state samples",
        not stream_errors and len(glove_samples) > 0 and len(platform_samples) > 0,
        f"errors={stream_errors}, glove={len(glove_samples)}, platform={len(platform_samples)}",
    )
    if not glove_samples or not platform_samples or min_t_s is None:
        return

    extracted = _extract_a_t2_params(observed)
    t.check("platform/variables_spec provides glove params", extracted is not None, str(extracted))
    if extracted is None:
        return

    max_tilt_deg, glove_gain, deadzone_deg = extracted
    params = AT2Params(
        max_tilt_deg=max_tilt_deg,
        glove_gain=glove_gain,
        deadzone_deg=deadzone_deg,
        tolerance_deg=float(cfg["tolerance_deg"]),
        settle_timeout_s=float(cfg["settle_timeout_s"]),
    )
    schema_err, fault_err, bound_err = _check_a_t2_safety(glove_samples, platform_samples, max_tilt_deg)
    state_err = _check_a_t2_state(glove_samples, platform_samples, min_t_s)
    track_err = _check_a_t2_tracking(step_windows, glove_samples, platform_samples, params)

    t.check("glove/state and platform/state pass IF-02 schema", not schema_err, str(schema_err[:2]))
    t.check("glove/platform connection, calibration, source, and mode valid", not state_err, str(state_err[:2]))
    t.check("zero e_stop or fault during test", not fault_err, str(fault_err[:2]))
    t.check(f"tilts remain within +/-{max_tilt_deg:.1f} deg", not bound_err, str(bound_err[:2]))
    t.check(
        f"plate follows hand tilt within +/-{params.tolerance_deg:.1f} deg",
        len(step_windows) == len(cfg["steps"]) and not track_err,
        str(track_err[:2]),
    )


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
    from fixtures.platform_link import COMMANDED, MEASURED, PlatformLink

    cfg = t.load_json("a_t5.json")
    # eye_check: the IMU is not used (none fitted, or it does not follow the plate). The test
    # reads the angle the firmware commands and asks the operator what the plate really did.
    cfg["keys"] = COMMANDED if cfg.get("eye_check") else MEASURED
    if cfg.get("eye_check"):
        print("  EYE CHECK: the plate angle is not measured. Watch the plate and answer y/n.")
    try:
        link = PlatformLink(cfg["port"])
    except OSError as error:  # serial.SerialException: wrong port, or another program has it
        t.check("serial port opens", False, f"{cfg['port']}: {error}")
        return
    try:
        if not _a_t5_wait_ready(t, link, cfg):
            return
        _a_t5_command_timeout(t, link, cfg)
        _a_t5_software_e_stop(t, link, cfg)
        _a_t5_button(t, link, cfg)
    finally:
        link.close()
        print("  The servo power may still be ON: use the main switch.")


def _is_ready(s):
    return s["is_laptop_connected"] and not s["is_e_stop"] and s["fault"] == "none"


def _a_t5_wait_ready(t, link, cfg):
    print("  Waiting for the platform (laptop connected, no E-stop, fault = none) ...")
    state = link.wait_for(lambda s: s["is_laptop_connected"], 3)
    if state and state.state["is_e_stop"]:
        link.send_command("clear_e_stop")  # left over from an earlier run
    ready = link.wait_for(_is_ready, cfg["ready_wait_s"])
    last = link.latest()
    detail = "no PlatformState: is the firmware on the board and the port right?" if last is None else (
        f"e_stop={last.state['is_e_stop']} laptop={last.state['is_laptop_connected']} fault={last.state['fault']}")
    return t.check("platform ready", ready is not None, "" if ready else detail)


def _a_t5_tilt(t, link, cfg, name):
    """Tilts the plate to cfg['tilt_deg']; returns True when it got there."""
    _wait_enter(cfg, f"the plate will TILT to {cfg['tilt_deg']} deg")
    link.set_target(tuple(cfg["tilt_deg"]))
    keys = cfg["keys"]
    reached = link.wait_for(lambda s: max(abs(s[keys[0]]), abs(s[keys[1]])) >= cfg["tilted_deg"], cfg["tilt_wait_s"])
    ok = t.check(f"{name}: plate tilted first", reached is not None,
                 f"needs >= {cfg['tilted_deg']} deg" if reached is None else f"{reached.max_tilt_deg(keys):.1f} deg")
    if ok and cfg.get("eye_check"):
        time.sleep(cfg["eye_settle_s"])  # the servos reach the commanded angle
        _eye(t, f"{name}: the plate is tilted")
    return ok


def _wait_enter(cfg, what):
    if cfg.get("eye_check"):
        input(f"     >>> Press Enter, then watch: {what} <<<")


def _eye(t, item):
    t.checklist([f"(eye) {item}"])


def _first_level(link, start_s, cfg):
    """First sample after start_s that is level and stays level until now."""
    time.sleep(cfg["level_within_s"] + cfg["stay_level_s"])
    samples = link.samples_since(start_s)
    for i, s in enumerate(samples):
        if all(x.is_level(cfg["level_deg"], cfg["keys"]) for x in samples[i:]):
            return s
    return None


def _a_t5_command_timeout(t, link, cfg):
    print("  1) Command timeout: tilt, then stop the TargetTilt stream")
    if not _a_t5_tilt(t, link, cfg, "timeout"):
        link.stop_targets()
        return
    _wait_enter(cfg, "the commands STOP, the plate must become level within 1 s")
    last_sent_s = link.stop_targets()
    timeout_s = last_sent_s + cfg["command_timeout_s"]
    level = _first_level(link, timeout_s, cfg)
    took_s = None if level is None else level.time_s - timeout_s
    t.check(f"timeout: below {cfg['level_deg']} deg within {cfg['level_within_s']} s",
            took_s is not None and took_s <= cfg["level_within_s"],
            "never level" if took_s is None else f"{max(took_s, 0):.2f} s after the timeout")
    last = link.latest()
    t.check("timeout: source = none", last.state["source"] == "none", f"source={last.state['source']}")
    if cfg.get("eye_check"):
        _eye(t, f"timeout: the plate became level within about {cfg['level_within_s']} s and stays level")


def _a_t5_software_e_stop(t, link, cfg):
    print("  2) Software E-stop while the laptop keeps sending targets")
    if not _a_t5_tilt(t, link, cfg, "software E-stop"):
        link.stop_targets()
        return
    _wait_enter(cfg, "software E-STOP, the plate must become level and stay level")
    sent_s = link.send_command("e_stop")
    seen = link.wait_for(lambda s: s["is_e_stop"], cfg["e_stop_seen_within_s"])
    t.check("software E-stop: is_e_stop = 1", seen is not None)
    level = _first_level(link, sent_s, cfg)
    took_s = None if level is None else level.time_s - sent_s
    t.check(f"software E-stop: below {cfg['level_deg']} deg within {cfg['level_within_s']} s",
            took_s is not None and took_s <= cfg["level_within_s"],
            "never level" if took_s is None else f"{took_s:.2f} s")

    # Locks: the targets keep coming, the platform must not follow them.
    lock_start_s = time.monotonic()
    time.sleep(cfg["lock_check_s"])
    held = link.samples_since(lock_start_s)
    locked = bool(held) and all(s.state["is_e_stop"] and s.state["source"] == "none"
                                and s.is_level(cfg["level_deg"], cfg["keys"]) for s in held)
    t.check(f"software E-stop: locked for {cfg['lock_check_s']} s while targets are sent", locked,
            f"max tilt {max((s.max_tilt_deg(cfg['keys']) for s in held), default=0):.1f} deg")
    if cfg.get("eye_check"):
        _eye(t, "software E-stop: the plate became level within about 1 s and did not move again")

    link.stop_targets()
    link.send_command("clear_e_stop")
    t.check("software E-stop: clear_e_stop ends it", link.wait_for(_is_ready, cfg["clear_wait_s"]) is not None)


def _a_t5_button(t, link, cfg):
    print("  3) Physical E-stop button")
    print("     >>> PRESS the E-stop button now and KEEP it pressed <<<")
    pressed = link.wait_for(lambda s: s["is_e_stop"], cfg["button_wait_s"])
    if not t.check("button: is_e_stop = 1", pressed is not None, "" if pressed else "not seen"):
        return

    link.send_command("clear_e_stop")  # must be refused while the button is pressed
    time.sleep(cfg["clear_wait_s"])
    t.check("button: clear_e_stop refused while pressed", link.latest().state["is_e_stop"])

    t.checklist(["Servo power is OFF (the servos are limp, the plate moves by hand)"])

    print("     >>> RELEASE the E-stop button, then press Enter <<<")
    input()
    link.send_command("clear_e_stop")
    t.check("button: clear_e_stop after release ends it", link.wait_for(_is_ready, cfg["clear_wait_s"]) is not None)


if __name__ == "__main__":
    suite.main()
