"""Tests of A · Tilting Platform (design document A.9).

    python run_test.py --list
    python run_test.py <TEST-ID> [--input DIR]

Inputs are in fixtures/<TEST-ID>/. Each test prints PASS or FAIL for every check;
see shared/testing/runner.py for the helpers (check, load_json, play_fixture, observe, checklist).
"""
from __future__ import annotations

import math
import sys
import threading
import time
from pathlib import Path
from typing import Any

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))  # repo root, for `import shared`

from shared import topics as T  # noqa: E402
from shared.interfaces import ValidationError, validate  # noqa: E402
from shared.testing import TestSuite  # noqa: E402

suite = TestSuite(__file__)

_A_T1_OBSERVE_TAIL_S = 1.0
_A_T1_GAME_ID = "20261204-140500"
_ANGLE_EPS_DEG = 0.05
_MIN_SPEED_DT_S = 0.005


def _is_finite_number(value: object) -> bool:
    return isinstance(value, (int, float)) and not isinstance(value, bool) and math.isfinite(value)


def _clamp(value: float, limit: float) -> float:
    return max(-limit, min(limit, value))


def _validate_a_t1_fixture(cfg: dict[str, Any]) -> tuple[bool, str]:
    if not isinstance(cfg.get("maze_id"), str) or not cfg["maze_id"].strip():
        return False, "invalid maze_id"
    if cfg.get("mode") not in ("simple", "ai"):
        return False, "mode must be 'simple' or 'ai'"
    positive_keys = (
        "tolerance_deg",
        "settle_timeout_s",
        "command_rate_hz",
        "max_tilt_deg_fallback",
        "max_tilt_speed_deg_s_fallback",
    )
    for key in positive_keys:
        if not _is_finite_number(cfg.get(key)) or float(cfg[key]) <= 0.0:
            return False, f"invalid positive number {key!r}"
    if not _is_finite_number(cfg.get("speed_margin_deg_s")) or float(cfg["speed_margin_deg_s"]) < 0.0:
        return False, "invalid speed_margin_deg_s"
    targets = cfg.get("targets")
    if not isinstance(targets, list) or not targets:
        return False, "targets must be a non-empty list"
    for idx, step in enumerate(targets, start=1):
        if (
            not isinstance(step, dict)
            or not _is_finite_number(step.get("target_tilt_x_deg"))
            or not _is_finite_number(step.get("target_tilt_y_deg"))
            or not _is_finite_number(step.get("hold_s"))
            or float(step["hold_s"]) <= 0.0
        ):
            return False, f"target step {idx} has invalid fields"
    return True, f"{len(targets)} target steps valid"


def _extract_platform_limits(observed: list[tuple[str, Any, float]], cfg: dict[str, Any]) -> tuple[float, float]:
    max_tilt_deg = float(cfg["max_tilt_deg_fallback"])
    max_speed_deg_s = float(cfg["max_tilt_speed_deg_s_fallback"])
    spec_topic = T.variables_spec("platform")
    for topic, msg, _ in observed:
        if topic != spec_topic or not isinstance(msg, dict):
            continue
        for var in msg.get("variables", []):
            name, value = var.get("name"), var.get("value")
            if name == "max_tilt_deg" and _is_finite_number(value) and float(value) > 0.0:
                max_tilt_deg = float(value)
            elif name == "max_tilt_speed_deg_s" and _is_finite_number(value) and float(value) > 0.0:
                max_speed_deg_s = float(value)
    return max_tilt_deg, max_speed_deg_s


def _stream_step(
    game_bus: Any,
    ctrl_bus: Any,
    cfg: dict[str, Any],
    step: dict[str, Any],
    seq_start: int,
    t_epoch_s: float,
) -> tuple[int, float, float]:
    period_s = 1.0 / float(cfg["command_rate_hz"])
    t_start_s = time.time()
    deadline_s = t_start_s + float(step["hold_s"])
    ball_seq = seq_start
    while True:
        game_bus.publish(T.GAME_STATE, {
            "state": "playing", "mode": cfg["mode"], "game_id": _A_T1_GAME_ID,
            "maze_id": cfg["maze_id"], "elapsed_s": max(0.0, time.time() - t_epoch_s),
            "cell": {"row": 0, "col": 0}, "distance_to_exit_cells": 1,
            "progress_pct": 0.0, "result": "none",
        })
        ctrl_bus.publish(T.CONTROL_TARGET_TILT, {
            "target_tilt_x_deg": float(step["target_tilt_x_deg"]),
            "target_tilt_y_deg": float(step["target_tilt_y_deg"]),
            "ball_seq": ball_seq, "maze_id": cfg["maze_id"],
        })
        ball_seq += 1
        remaining_s = deadline_s - time.time()
        if remaining_s <= 0.0:
            break
        time.sleep(min(period_s, remaining_s))
    return ball_seq, t_start_s, time.time()


def _stream_a_t1_commands(
    cfg: dict[str, Any],
    host: str,
    port: int,
    step_windows: list[tuple[dict[str, Any], float, float]],
    stream_errors: list[str],
) -> None:
    from shared.bus import Bus
    game_bus = Bus("game_manager", host, port)
    ctrl_bus = Bus("auto_controller", host, port)
    try:
        game_bus.connect()
        ctrl_bus.connect()
        ball_seq = 1
        t_epoch_s = time.time()
        for step in cfg["targets"]:
            ball_seq, t_start_s, t_end_s = _stream_step(game_bus, ctrl_bus, cfg, step, ball_seq, t_epoch_s)
            step_windows.append((step, t_start_s, t_end_s))
    except Exception as exc:
        stream_errors.append(f"{type(exc).__name__}: {exc}")
    finally:
        ctrl_bus.close()
        game_bus.close()


def _check_a_t1_samples_safety(
    samples: list[tuple[dict[str, Any], float]],
    max_tilt_deg: float,
    max_speed_deg_s: float,
    cfg: dict[str, Any],
) -> tuple[list[str], list[str], list[str], list[str]]:
    tolerance_deg = float(cfg["tolerance_deg"])
    speed_limit = max_speed_deg_s + float(cfg["speed_margin_deg_s"])
    schema_errors: list[str] = []
    fault_errors: list[str] = []
    bound_errors: list[str] = []
    speed_errors: list[str] = []
    prev: tuple[float, float, float] | None = None

    for idx, (msg, t_recv_s) in enumerate(samples):
        try:
            validate(T.PLATFORM_STATE, msg)
        except ValidationError as exc:
            schema_errors.append(f"sample {idx}: {exc}")
            continue
        if msg["is_e_stop"] or msg["fault"] != "none":
            fault_errors.append(f"sample {idx}: is_e_stop={msg['is_e_stop']}, fault={msg['fault']}")
        ax, ay = float(msg["applied_tilt_x_deg"]), float(msg["applied_tilt_y_deg"])
        tx, ty = float(msg["tilt_x_deg"]), float(msg["tilt_y_deg"])
        if max(abs(ax), abs(ay)) > max_tilt_deg + _ANGLE_EPS_DEG or max(abs(tx), abs(ty)) > max_tilt_deg + tolerance_deg:
            bound_errors.append(f"sample {idx}: applied=({ax:.2f},{ay:.2f}) imu=({tx:.2f},{ty:.2f})")
        ts = float(msg["timestamp_s"]) if _is_finite_number(msg.get("timestamp_s")) else t_recv_s
        if prev is not None and (ts - prev[2]) >= _MIN_SPEED_DT_S:
            dt_s = ts - prev[2]
            rate = max(abs(ax - prev[0]), abs(ay - prev[1])) / dt_s
            if rate > speed_limit:
                speed_errors.append(f"sample {idx}: {rate:.1f} > {speed_limit:.1f} deg/s")
        prev = (ax, ay, ts)
    return schema_errors, fault_errors, bound_errors, speed_errors


def _check_a_t1_step_tracking(
    step_windows: list[tuple[dict[str, Any], float, float]],
    samples: list[tuple[dict[str, Any], float]],
    max_tilt_deg: float,
    tolerance_deg: float,
    settle_timeout_s: float,
) -> list[str]:
    failures: list[str] = []
    for idx, (step, t_start_s, t_end_s) in enumerate(step_windows, start=1):
        name = step.get("name", f"step_{idx}")
        exp_x = _clamp(float(step["target_tilt_x_deg"]), max_tilt_deg)
        exp_y = _clamp(float(step["target_tilt_y_deg"]), max_tilt_deg)
        window = [(msg, t_s) for msg, t_s in samples if t_start_s <= t_s <= t_end_s]
        if not window:
            failures.append(f"{name}: no platform/state samples")
            continue
        settled = any(
            t_s <= t_start_s + settle_timeout_s
            and abs(float(msg["tilt_x_deg"]) - exp_x) <= tolerance_deg
            and abs(float(msg["tilt_y_deg"]) - exp_y) <= tolerance_deg
            for msg, t_s in window
        )
        last_msg = window[-1][0]
        end_ok = (
            abs(float(last_msg["tilt_x_deg"]) - exp_x) <= tolerance_deg
            and abs(float(last_msg["tilt_y_deg"]) - exp_y) <= tolerance_deg
        )
        if not settled or not end_ok:
            failures.append(f"{name}: expected=({exp_x:.1f},{exp_y:.1f}) last_imu=({last_msg['tilt_x_deg']:.2f},{last_msg['tilt_y_deg']:.2f})")
    return failures


def _live_platform_samples(
    observed: list[tuple[str, Any, float]], min_t_s: float | None
) -> list[tuple[dict[str, Any], float]]:
    return [
        (msg, t_s)
        for topic, msg, t_s in observed
        if topic == T.PLATFORM_STATE
        and isinstance(msg, dict)
        and msg.get("writer") != "replay"
        and (min_t_s is None or t_s >= min_t_s)
    ]


@suite.test("A-T1", "Two-axis tilt", requirement="A-R1")
def a_t1(t):
    cfg = t.load_json("targets.json")
    cfg_ok, cfg_detail = _validate_a_t1_fixture(cfg)
    t.check("targets.json fixture is valid", cfg_ok, cfg_detail)
    if not cfg_ok:
        return

    t.require_broker()
    step_windows: list[tuple[dict[str, Any], float, float]] = []
    stream_errors: list[str] = []
    total_duration_s = sum(float(s["hold_s"]) for s in cfg["targets"]) + _A_T1_OBSERVE_TAIL_S
    stream_thread = threading.Thread(
        target=_stream_a_t1_commands,
        args=(cfg, t.host, t.port, step_windows, stream_errors),
        daemon=True,
    )
    observed = t.observe(
        [T.PLATFORM_STATE, T.variables_spec("platform")],
        total_duration_s,
        start=stream_thread.start,
    )
    stream_thread.join(timeout=2.0)

    min_t_s = step_windows[0][1] if step_windows else None
    samples = _live_platform_samples(observed, min_t_s)
    t.check("received platform/state samples", not stream_errors and len(samples) > 0, f"errors={stream_errors}, {len(samples)} msgs")
    if not samples:
        return

    max_tilt_deg, max_speed_deg_s = _extract_platform_limits(observed, cfg)
    schema_err, fault_err, bound_err, speed_err = _check_a_t1_samples_safety(samples, max_tilt_deg, max_speed_deg_s, cfg)
    track_err = _check_a_t1_step_tracking(
        step_windows, samples, max_tilt_deg, float(cfg["tolerance_deg"]), float(cfg["settle_timeout_s"])
    )

    t.check("platform/state messages pass IF-02 schema", not schema_err, str(schema_err[:2]))
    t.check("zero e_stop or fault during test", not fault_err, str(fault_err[:2]))
    t.check(f"tilts remain within +/-{max_tilt_deg:.1f} deg", not bound_err, str(bound_err[:2]))
    t.check(f"slew rate remains within {max_speed_deg_s:.1f} deg/s", not speed_err, str(speed_err[:2]))
    t.check("all target angles reached within settle timeout", len(step_windows) == len(cfg["targets"]) and not track_err, str(track_err[:2]))


@suite.test("A-T2", "Glove control", requirement="A-R2")
def a_t2(t):
    t.not_implemented()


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
