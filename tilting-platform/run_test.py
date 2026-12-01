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
from typing import Any, Callable

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))  # repo root, for `import shared`

from shared import topics as T  # noqa: E402
from shared.interfaces import ValidationError, validate  # noqa: E402
from shared.testing import TestSuite  # noqa: E402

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


def _build_inject_glove_packet(step: dict[str, Any], seq: int) -> dict[str, Any]:
    return {
        "seq": seq,
        "hand_tilt_x_deg": float(step["hand_tilt_x_deg"]),
        "hand_tilt_y_deg": float(step["hand_tilt_y_deg"]),
        "ax_m_s2": 0.0,
        "ay_m_s2": 0.0,
        "az_m_s2": 9.81,
        "gx_deg_s": 0.0,
        "gy_deg_s": 0.0,
        "gz_deg_s": 0.0,
        "is_calibrated": True,
    }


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
    inject_fn: Callable[[dict[str, Any]], None] | None = None,
) -> None:
    from shared.bus import Bus

    game_bus = Bus("game_manager", host, port)
    inject_period_s = 1.0 / float(cfg["sample_rate_hz"])
    game_period_s = 1.0 / _A_T2_GAME_STATE_RATE_HZ
    seq = 0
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
                if inject_fn is not None:
                    inject_fn(_build_inject_glove_packet(step, seq))
                seq += 1
                remaining_s = deadline_s - time.time()
                if remaining_s <= 0.0:
                    break
                time.sleep(min(inject_period_s, remaining_s))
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
        # TODO (#31, #201): pass inject_fn once Platform Bridge injection path is finalized.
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
    t.not_implemented()


@suite.test("A-T4", "State publishing", requirement="A-R4")
def a_t4(t):
    t.not_implemented()


@suite.test("A-T5", "Safe state", requirement="A-R5")
def a_t5(t):
    t.not_implemented()


if __name__ == "__main__":
    suite.main()
