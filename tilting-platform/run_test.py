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
_AR1_MAX_TOLERANCE_DEG = 1.0
_AR1_MAX_SETTLE_TIMEOUT_S = 1.0
_MIN_POST_SETTLE_HOLD_S = 0.3
_MIN_AXIS_EXCURSION_DEG = 3.0
_MIN_SPEED_STEP_DEG = 8.0
_MAX_SPEED_MARGIN_DEG_S = 5.0
_MAX_COMMAND_PERIOD_S = (T.COMMAND_TIMEOUT_MS / 1000.0) / 2.0
_APPLIED_BOUND_EPS_DEG = 0.05
_IMU_BOUND_MARGIN_DEG = 1.0
_APPLIED_SETTLE_TOL_DEG = 0.2
_SHORT_SPEED_WINDOW_S = 0.06
_SHORT_APPLIED_MARGIN_DEG_S = 10.0
_SPEED_WINDOW_S = 0.10
_NOMINAL_SAMPLE_DT_S = 0.02
_APPLIED_JUMP_MARGIN_DEG = 1.0
_IMU_JUMP_MARGIN_DEG = 2.5
_IMU_SMOOTH_WINDOW = 3
_IMU_SPEED_MARGIN_DEG_S = 10.0
_MAX_SAMPLE_GAP_S = 0.15
_MIN_POST_SETTLE_SAMPLES = 3
_STEP_END_GUARD_S = 0.03
_ONLINE_PROBE_S = 0.4
_BROKER_CONNECT_TIMEOUT_S = 3.0
_BROKER_PUBLISH_WAIT_S = 2.0
_THREAD_JOIN_TIMEOUT_S = 2.0
_CONFLICTING_PROGRAMS = ("game_manager", "auto_controller")


def _is_finite_number(value: object) -> bool:
    return isinstance(value, (int, float)) and not isinstance(value, bool) and math.isfinite(value)


def _clamp(value: float, limit: float) -> float:
    return max(-limit, min(limit, value))


def _check_clamped_motion_coverage(targets: list[dict[str, Any]], max_tilt_deg: float) -> list[str]:
    if max_tilt_deg < _MIN_AXIS_EXCURSION_DEG:
        return [f"max_tilt_deg {max_tilt_deg:.2f} < {_MIN_AXIS_EXCURSION_DEG:.1f} deg"]
    clamped = [(_clamp(float(s["target_tilt_x_deg"]), max_tilt_deg), _clamp(float(s["target_tilt_y_deg"]), max_tilt_deg)) for s in targets]
    max_x_deg = max(abs(x) for x, _ in clamped)
    max_y_deg = max(abs(y) for _, y in clamped)
    step_x_deg = max((abs(clamped[i][0] - clamped[i - 1][0]) for i in range(1, len(clamped))), default=0.0)
    step_y_deg = max((abs(clamped[i][1] - clamped[i - 1][1]) for i in range(1, len(clamped))), default=0.0)
    min_step_deg = min(_MIN_SPEED_STEP_DEG, 2.0 * max_tilt_deg)
    errors: list[str] = []
    if max_x_deg < _MIN_AXIS_EXCURSION_DEG or max_y_deg < _MIN_AXIS_EXCURSION_DEG:
        errors.append(f"clamped excursion X={max_x_deg:.1f} Y={max_y_deg:.1f} < {_MIN_AXIS_EXCURSION_DEG:.1f} deg")
    if step_x_deg < min_step_deg or step_y_deg < min_step_deg:
        errors.append(f"clamped step delta X={step_x_deg:.1f} Y={step_y_deg:.1f} < {min_step_deg:.1f} deg")
    return errors


def _validate_a_t1_targets(targets: object, min_hold_s: float) -> tuple[bool, str]:
    if not isinstance(targets, list) or not targets:
        return False, "targets must be a non-empty list"
    for idx, step in enumerate(targets, start=1):
        if (
            not isinstance(step, dict)
            or not _is_finite_number(step.get("target_tilt_x_deg"))
            or not _is_finite_number(step.get("target_tilt_y_deg"))
            or not _is_finite_number(step.get("hold_s"))
            or float(step["hold_s"]) < min_hold_s
        ):
            return False, f"target step {idx} has invalid fields or hold_s < {min_hold_s:.2f} s"
    max_x_deg = max(abs(float(s["target_tilt_x_deg"])) for s in targets)
    max_y_deg = max(abs(float(s["target_tilt_y_deg"])) for s in targets)
    if max_x_deg < _MIN_AXIS_EXCURSION_DEG or max_y_deg < _MIN_AXIS_EXCURSION_DEG:
        return False, f"targets must move both X and Y by >= {_MIN_AXIS_EXCURSION_DEG:.1f} deg"
    step_x_deg = max((abs(float(targets[i]["target_tilt_x_deg"]) - float(targets[i - 1]["target_tilt_x_deg"])) for i in range(1, len(targets))), default=0.0)
    step_y_deg = max((abs(float(targets[i]["target_tilt_y_deg"]) - float(targets[i - 1]["target_tilt_y_deg"])) for i in range(1, len(targets))), default=0.0)
    if step_x_deg < _MIN_SPEED_STEP_DEG or step_y_deg < _MIN_SPEED_STEP_DEG:
        return False, f"targets must include >= {_MIN_SPEED_STEP_DEG:.1f} deg transition on both X and Y"
    return True, f"{len(targets)} target steps valid"


def _validate_a_t1_fixture(cfg: dict[str, Any]) -> tuple[bool, str]:
    if not isinstance(cfg.get("maze_id"), str) or not cfg["maze_id"].strip():
        return False, "invalid maze_id"
    if cfg.get("mode") != "simple":
        return False, "mode must be 'simple'"
    if not _is_finite_number(cfg.get("tolerance_deg")) or not (0.0 < float(cfg["tolerance_deg"]) <= _AR1_MAX_TOLERANCE_DEG):
        return False, f"tolerance_deg must be in (0, {_AR1_MAX_TOLERANCE_DEG}]"
    if not _is_finite_number(cfg.get("settle_timeout_s")) or not (0.0 < float(cfg["settle_timeout_s"]) <= _AR1_MAX_SETTLE_TIMEOUT_S):
        return False, f"settle_timeout_s must be in (0, {_AR1_MAX_SETTLE_TIMEOUT_S}]"
    rate_hz = cfg.get("command_rate_hz")
    if not _is_finite_number(rate_hz) or float(rate_hz) <= 0.0 or (1.0 / float(rate_hz)) > _MAX_COMMAND_PERIOD_S:
        return False, f"command_rate_hz must keep period <= {_MAX_COMMAND_PERIOD_S:.2f} s"
    for key in ("max_tilt_deg_fallback", "max_tilt_speed_deg_s_fallback"):
        if not _is_finite_number(cfg.get(key)) or float(cfg[key]) <= 0.0:
            return False, f"invalid positive number {key!r}"
    margin = cfg.get("speed_margin_deg_s")
    if not _is_finite_number(margin) or not (0.0 <= float(margin) <= _MAX_SPEED_MARGIN_DEG_S):
        return False, f"speed_margin_deg_s must be in [0, {_MAX_SPEED_MARGIN_DEG_S}]"
    min_hold_s = float(cfg["settle_timeout_s"]) + _MIN_POST_SETTLE_HOLD_S
    return _validate_a_t1_targets(cfg.get("targets"), min_hold_s)


def _probe_online_programs(host: str, port: int) -> dict[str, bool]:
    import paho.mqtt.client as mqtt

    programs = (*_CONFLICTING_PROGRAMS, "bridge")
    topic_to_prog = {T.sys_online(name): name for name in programs}
    status = {name: False for name in programs}
    ready = threading.Event()

    def on_connect(client, *args) -> None:
        for topic in topic_to_prog:
            client.subscribe(topic, qos=1)
        ready.set()

    def on_message(client, userdata, message) -> None:
        if message.topic in topic_to_prog:
            status[topic_to_prog[message.topic]] = message.payload == b"true"

    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=f"ondos-at1-probe-{id(ready):x}")
    client.on_connect, client.on_message = on_connect, on_message
    client.connect(host, port)
    client.loop_start()
    try:
        if not ready.wait(_BROKER_CONNECT_TIMEOUT_S):
            raise RuntimeError(f"failed to connect to MQTT broker at {host}:{port}")
        time.sleep(_ONLINE_PROBE_S)
        return status
    finally:
        client.loop_stop()
        client.disconnect()


def _clear_retained_game_state(host: str, port: int) -> None:
    import paho.mqtt.client as mqtt

    connected = threading.Event()
    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=f"ondos-at1-clear-{id(connected):x}")
    client.on_connect = lambda *args: connected.set()
    client.connect(host, port)
    client.loop_start()
    try:
        if connected.wait(_BROKER_CONNECT_TIMEOUT_S):
            client.publish(T.GAME_STATE, b"", qos=1, retain=True).wait_for_publish(_BROKER_PUBLISH_WAIT_S)
    finally:
        client.loop_stop()
        client.disconnect()


def _extract_platform_limits(
    observed: list[tuple[str, Any, float]], cfg: dict[str, Any]
) -> tuple[float, float, list[str]]:
    max_tilt_deg = float(cfg["max_tilt_deg_fallback"])
    max_speed_deg_s = float(cfg["max_tilt_speed_deg_s_fallback"])
    spec_topic = T.variables_spec("platform")
    errors: list[str] = []
    first_pair: tuple[float, float] | None = None
    for topic, msg, _ in observed:
        if topic != spec_topic or not isinstance(msg, dict) or msg.get("writer") == "replay":
            continue
        try:
            validate(spec_topic, msg)
        except ValidationError as exc:
            errors.append(f"invalid platform/variables_spec: {exc}")
            continue
        vals = {v.get("name"): v.get("value") for v in msg.get("variables", [])}
        t_val, s_val = vals.get("max_tilt_deg"), vals.get("max_tilt_speed_deg_s")
        if not _is_finite_number(t_val) or float(t_val) <= 0.0 or not _is_finite_number(s_val) or float(s_val) <= 0.0:
            errors.append("platform/variables_spec missing positive max_tilt_deg or max_tilt_speed_deg_s")
            continue
        pair = (float(t_val), float(s_val))
        if first_pair is None:
            first_pair = pair
            max_tilt_deg, max_speed_deg_s = pair
        elif pair != first_pair:
            errors.append(f"platform limits changed during test: {first_pair} -> {pair}")
    if first_pair is None:
        errors.append("missing live platform/variables_spec limits")
    return max_tilt_deg, max_speed_deg_s, errors


def _stream_step(
    game_bus: Any, ctrl_bus: Any, cfg: dict[str, Any], step: dict[str, Any], seq_start: int, t_epoch_s: float
) -> tuple[int, float, float]:
    period_s = 1.0 / float(cfg["command_rate_hz"])
    t_start_s = time.time()
    deadline_s = t_start_s + float(step["hold_s"])
    ball_seq = seq_start
    while True:
        game_bus.publish(T.GAME_STATE, {
            "state": "playing", "mode": cfg["mode"], "game_id": _A_T1_GAME_ID,
            "maze_id": cfg["maze_id"], "elapsed_s": max(0.0, time.time() - t_epoch_s),
            "cell": {"row": 0, "col": 0}, "distance_to_exit_cells": 1, "progress_pct": 0.0, "result": "none",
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
    cfg: dict[str, Any], host: str, port: int, step_windows: list[tuple[dict[str, Any], float, float]], stream_errors: list[str]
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


def _live_platform_samples(observed: list[tuple[str, Any, float]], min_t_s: float | None) -> list[tuple[dict[str, Any], float]]:
    return [
        (msg, t_s) for topic, msg, t_s in observed
        if topic == T.PLATFORM_STATE and isinstance(msg, dict) and msg.get("writer") != "replay" and (min_t_s is None or t_s >= min_t_s)
    ]


def _validate_platform_samples(samples: list[tuple[dict[str, Any], float]]) -> tuple[list[tuple[dict[str, Any], float]], list[str]]:
    valid_samples: list[tuple[dict[str, Any], float]] = []
    schema_errors: list[str] = []
    for idx, (msg, t_s) in enumerate(samples):
        try:
            validate(T.PLATFORM_STATE, msg)
            valid_samples.append((msg, t_s))
        except ValidationError as exc:
            schema_errors.append(f"sample {idx}: {exc}")
    return valid_samples, schema_errors


def _check_a_t1_faults(valid_samples: list[tuple[dict[str, Any], float]]) -> list[str]:
    return [
        f"sample {idx}: is_e_stop={msg['is_e_stop']}, fault={msg['fault']}"
        for idx, (msg, _) in enumerate(valid_samples)
        if msg["is_e_stop"] or msg["fault"] != "none"
    ]


def _check_a_t1_angle_bounds(valid_samples: list[tuple[dict[str, Any], float]], max_tilt_deg: float) -> list[str]:
    bound_errors: list[str] = []
    imu_limit_deg = max_tilt_deg + _IMU_BOUND_MARGIN_DEG
    for idx, (msg, _) in enumerate(valid_samples):
        ax, ay, ix, iy = msg["applied_tilt_x_deg"], msg["applied_tilt_y_deg"], msg["tilt_x_deg"], msg["tilt_y_deg"]
        if not all(_is_finite_number(v) for v in (ax, ay, ix, iy)):
            bound_errors.append(f"sample {idx}: non-finite angle")
            continue
        applied_x_deg, applied_y_deg, imu_x_deg, imu_y_deg = float(ax), float(ay), float(ix), float(iy)
        if max(abs(applied_x_deg), abs(applied_y_deg)) > max_tilt_deg + _APPLIED_BOUND_EPS_DEG or max(abs(imu_x_deg), abs(imu_y_deg)) > imu_limit_deg:
            bound_errors.append(f"sample {idx}: applied=({applied_x_deg:.2f},{applied_y_deg:.2f}) imu=({imu_x_deg:.2f},{imu_y_deg:.2f})")
    return bound_errors


def _sample_timestamp_s(msg: dict[str, Any], t_recv_s: float) -> float:
    ts = msg.get("timestamp_s")
    return float(ts) if _is_finite_number(ts) else t_recv_s


def _smooth_imu_angles(valid_samples: list[tuple[dict[str, Any], float]]) -> list[tuple[float, float]]:
    raw = [(float(msg["tilt_x_deg"]), float(msg["tilt_y_deg"])) for msg, _ in valid_samples]
    smoothed: list[tuple[float, float]] = []
    for idx in range(len(raw)):
        lo = max(0, idx - _IMU_SMOOTH_WINDOW + 1)
        win = raw[lo:idx + 1]
        smoothed.append((sum(p[0] for p in win) / len(win), sum(p[1] for p in win) / len(win)))
    return smoothed


def _check_step_jumps(
    ts_list: list[float], applied: list[tuple[float, float]], raw_imu: list[tuple[float, float]], max_speed_deg_s: float
) -> list[str]:
    errors: list[str] = []
    for idx in range(len(ts_list)):
        if not all(math.isfinite(v) for v in (*applied[idx], *raw_imu[idx])):
            errors.append(f"sample {idx}: non-finite angle in speed check")
            continue
        if idx == 0 or not all(math.isfinite(v) for v in (*applied[idx - 1], *raw_imu[idx - 1])):
            continue
        dt_step_s = max(0.0, ts_list[idx] - ts_list[idx - 1])
        eff_dt_s = max(dt_step_s, _NOMINAL_SAMPLE_DT_S)
        applied_jump_deg = max(abs(applied[idx][0] - applied[idx - 1][0]), abs(applied[idx][1] - applied[idx - 1][1]))
        imu_jump_deg = max(abs(raw_imu[idx][0] - raw_imu[idx - 1][0]), abs(raw_imu[idx][1] - raw_imu[idx - 1][1]))
        if applied_jump_deg > max_speed_deg_s * eff_dt_s + _APPLIED_JUMP_MARGIN_DEG:
            errors.append(f"sample {idx}: applied jump {applied_jump_deg:.2f} deg in {dt_step_s * 1000:.1f} ms")
        if imu_jump_deg > max_speed_deg_s * eff_dt_s + _IMU_JUMP_MARGIN_DEG:
            errors.append(f"sample {idx}: imu jump {imu_jump_deg:.2f} deg in {dt_step_s * 1000:.1f} ms")
    return errors


def _check_windowed_rates(
    ts_list: list[float],
    applied: list[tuple[float, float]],
    smooth_imu: list[tuple[float, float]],
    window_s: float,
    applied_limit_deg_s: float,
    imu_limit_deg_s: float | None,
) -> list[str]:
    errors: list[str] = []
    left = 0
    for idx in range(1, len(ts_list)):
        while left + 1 < idx and ts_list[idx] - ts_list[left + 1] >= window_s:
            left += 1
        win_dt_s = ts_list[idx] - ts_list[left]
        if win_dt_s < window_s:
            continue
        applied_rate_deg_s = max(abs(applied[idx][0] - applied[left][0]), abs(applied[idx][1] - applied[left][1])) / win_dt_s
        if applied_rate_deg_s > applied_limit_deg_s:
            errors.append(f"sample {idx}: applied {applied_rate_deg_s:.1f} > {applied_limit_deg_s:.1f} deg/s ({window_s:.2f} s)")
        if imu_limit_deg_s is not None:
            imu_rate_deg_s = max(abs(smooth_imu[idx][0] - smooth_imu[left][0]), abs(smooth_imu[idx][1] - smooth_imu[left][1])) / win_dt_s
            if imu_rate_deg_s > imu_limit_deg_s:
                errors.append(f"sample {idx}: imu {imu_rate_deg_s:.1f} > {imu_limit_deg_s:.1f} deg/s ({window_s:.2f} s)")
    return errors


def _check_a_t1_speed_limits(
    valid_samples: list[tuple[dict[str, Any], float]], max_speed_deg_s: float, applied_margin_deg_s: float
) -> list[str]:
    ts_list = [_sample_timestamp_s(msg, t_s) for msg, t_s in valid_samples]
    applied = [(float(msg["applied_tilt_x_deg"]), float(msg["applied_tilt_y_deg"])) for msg, _ in valid_samples]
    raw_imu = [(float(msg["tilt_x_deg"]), float(msg["tilt_y_deg"])) for msg, _ in valid_samples]
    jump_errors = _check_step_jumps(ts_list, applied, raw_imu, max_speed_deg_s)
    if jump_errors:
        return jump_errors
    smooth_imu = _smooth_imu_angles(valid_samples)
    short_limit_deg_s = max_speed_deg_s + max(applied_margin_deg_s, _SHORT_APPLIED_MARGIN_DEG_S)
    short_errors = _check_windowed_rates(ts_list, applied, smooth_imu, _SHORT_SPEED_WINDOW_S, short_limit_deg_s, None)
    long_errors = _check_windowed_rates(
        ts_list, applied, smooth_imu, _SPEED_WINDOW_S,
        max_speed_deg_s + applied_margin_deg_s, max_speed_deg_s + _IMU_SPEED_MARGIN_DEG_S,
    )
    return short_errors + long_errors


def _check_step_continuity(window: list[tuple[dict[str, Any], float]], t_start_s: float, eff_end_s: float) -> str | None:
    if len(window) < _MIN_POST_SETTLE_SAMPLES:
        return f"only {len(window)} samples"
    times = [t_s for _, t_s in window]
    gaps = [times[0] - t_start_s, *(times[i] - times[i - 1] for i in range(1, len(times))), eff_end_s - times[-1]]
    worst_gap_s = max(gaps)
    if worst_gap_s > _MAX_SAMPLE_GAP_S:
        return f"sample gap {worst_gap_s:.3f} s > {_MAX_SAMPLE_GAP_S:.2f} s"
    return None


def _check_a_t1_step_tracking(
    step_windows: list[tuple[dict[str, Any], float, float]], valid_samples: list[tuple[dict[str, Any], float]], max_tilt_deg: float, cfg: dict[str, Any]
) -> list[str]:
    tolerance_deg, settle_timeout_s, expected_mode = float(cfg["tolerance_deg"]), float(cfg["settle_timeout_s"]), str(cfg["mode"])
    failures: list[str] = []
    for idx, (step, t_start_s, t_end_s) in enumerate(step_windows, start=1):
        name = step.get("name", f"step_{idx}")
        exp_x_deg, exp_y_deg = _clamp(float(step["target_tilt_x_deg"]), max_tilt_deg), _clamp(float(step["target_tilt_y_deg"]), max_tilt_deg)
        eff_end_s = max(t_start_s, t_end_s - _STEP_END_GUARD_S)
        window = [(msg, t_s) for msg, t_s in valid_samples if t_start_s <= t_s <= eff_end_s]
        gap_err = _check_step_continuity(window, t_start_s, eff_end_s)
        if gap_err:
            failures.append(f"{name}: {gap_err}")
            continue
        post_settle = [(msg, t_s) for msg, t_s in window if t_s >= t_start_s + settle_timeout_s]
        if len(post_settle) < _MIN_POST_SETTLE_SAMPLES:
            failures.append(f"{name}: only {len(post_settle)} post-settle samples")
            continue
        bad = [
            msg for msg, _ in post_settle
            if not all(_is_finite_number(msg[k]) for k in ("tilt_x_deg", "tilt_y_deg", "applied_tilt_x_deg", "applied_tilt_y_deg"))
            or abs(float(msg["tilt_x_deg"]) - exp_x_deg) > tolerance_deg or abs(float(msg["tilt_y_deg"]) - exp_y_deg) > tolerance_deg
            or abs(float(msg["applied_tilt_x_deg"]) - exp_x_deg) > _APPLIED_SETTLE_TOL_DEG or abs(float(msg["applied_tilt_y_deg"]) - exp_y_deg) > _APPLIED_SETTLE_TOL_DEG
            or msg["source"] != expected_mode or msg["mode"] != expected_mode or not msg["is_laptop_connected"]
        ]
        if bad:
            m = bad[0]
            failures.append(f"{name}: exp=({exp_x_deg:.1f},{exp_y_deg:.1f}) got imu=({m['tilt_x_deg']:.2f},{m['tilt_y_deg']:.2f}) src={m['source']}")
    return failures


def _direction_checklist_items(
    step_windows: list[tuple[dict[str, Any], float, float]], valid_samples: list[tuple[dict[str, Any], float]], max_tilt_deg: float, settle_timeout_s: float
) -> list[str]:
    specs = (("+X", lambda x, y: x >= _MIN_AXIS_EXCURSION_DEG and abs(y) < 1.0), ("-X", lambda x, y: x <= -_MIN_AXIS_EXCURSION_DEG and abs(y) < 1.0),
             ("+Y", lambda x, y: y >= _MIN_AXIS_EXCURSION_DEG and abs(x) < 1.0), ("-Y", lambda x, y: y <= -_MIN_AXIS_EXCURSION_DEG and abs(x) < 1.0))
    items: list[str] = []
    for label, pred in specs:
        match = next(((s, t0, t1) for s, t0, t1 in step_windows if pred(float(s["target_tilt_x_deg"]), float(s["target_tilt_y_deg"]))), None)
        if match is None:
            items.append(f"Physical tilt matched {label} direction and angle")
            continue
        s, t0, t1 = match
        post = [m for m, ts in valid_samples if t0 + settle_timeout_s <= ts <= t1 - _STEP_END_GUARD_S]
        exp_x, exp_y = _clamp(float(s["target_tilt_x_deg"]), max_tilt_deg), _clamp(float(s["target_tilt_y_deg"]), max_tilt_deg)
        if post:
            mean_x = sum(float(m["tilt_x_deg"]) for m in post) / len(post)
            mean_y = sum(float(m["tilt_y_deg"]) for m in post) / len(post)
            items.append(f"Platform tilted {label}: commanded ({exp_x:+.1f}, {exp_y:+.1f}) deg, IMU measured ({mean_x:+.2f}, {mean_y:+.2f}) deg — physical angle matches")
        else:
            items.append(f"Platform tilted {label}: commanded ({exp_x:+.1f}, {exp_y:+.1f}) deg — physical angle matches")
    return items


def _run_a_t1_checks(t, cfg: dict[str, Any], observed: list[tuple[str, Any, float]], step_windows: list[tuple[dict[str, Any], float, float]], stream_errors: list[str]) -> None:
    min_t_s = step_windows[0][1] if step_windows else None
    raw_samples = _live_platform_samples(observed, min_t_s)
    t.check("received platform/state samples", not stream_errors and len(raw_samples) > 0, f"errors={stream_errors}, {len(raw_samples)} msgs")
    if not raw_samples:
        return
    valid_samples, schema_err = _validate_platform_samples(raw_samples)
    max_tilt_deg, max_speed_deg_s, spec_err = _extract_platform_limits(observed, cfg)
    motion_err = _check_clamped_motion_coverage(cfg["targets"], max_tilt_deg)
    fault_err = _check_a_t1_faults(valid_samples)
    bound_err = _check_a_t1_angle_bounds(valid_samples, max_tilt_deg)
    speed_err = _check_a_t1_speed_limits(valid_samples, max_speed_deg_s, float(cfg["speed_margin_deg_s"]))
    track_err = _check_a_t1_step_tracking(step_windows, valid_samples, max_tilt_deg, cfg)
    t.check("platform/state messages pass IF-02 schema", not schema_err and bool(valid_samples), str(schema_err[:2]))
    t.check("platform/variables_spec received, valid, and constant", not spec_err, str(spec_err[:2]))
    t.check("clamped targets exercise both X and Y motion", not motion_err, str(motion_err[:2]))
    t.check("zero e_stop or fault during test", bool(valid_samples) and not fault_err, str(fault_err[:2]))
    t.check(f"tilts remain within +/-{max_tilt_deg:.1f} deg", bool(valid_samples) and not bound_err, str(bound_err[:2]))
    t.check(f"slew rate remains within {max_speed_deg_s:.1f} deg/s", len(valid_samples) >= _MIN_POST_SETTLE_SAMPLES and not speed_err, str(speed_err[:2]))
    t.check("all steps settled and tracked with applied commands", len(step_windows) == len(cfg["targets"]) and not track_err, str(track_err[:2]))
    t.checklist(_direction_checklist_items(step_windows, valid_samples, max_tilt_deg, float(cfg["settle_timeout_s"])))


@suite.test("A-T1", "Two-axis tilt", requirement="A-R1")
def a_t1(t):
    cfg = t.load_json("targets.json")
    cfg_ok, cfg_detail = _validate_a_t1_fixture(cfg)
    t.check("targets.json fixture is valid", cfg_ok, cfg_detail)
    if not cfg_ok:
        return
    t.require_broker()
    online = _probe_online_programs(t.host, t.port)
    conflicts = [p for p in _CONFLICTING_PROGRAMS if online.get(p)]
    if not t.check("no conflicting game_manager or auto_controller online", not conflicts, str(conflicts)):
        return
    if not t.check("platform bridge is online", online.get("bridge", False), "sys/online/bridge"):
        return
    print("  [info] Watch the platform tilt +X, -X, +Y, -Y and compare physical angles with the IMU readings below.")
    step_windows: list[tuple[dict[str, Any], float, float]] = []
    stream_errors: list[str] = []
    total_duration_s = sum(float(s["hold_s"]) for s in cfg["targets"]) + _A_T1_OBSERVE_TAIL_S
    stream_thread = threading.Thread(target=_stream_a_t1_commands, args=(cfg, t.host, t.port, step_windows, stream_errors), daemon=True)
    try:
        observed = t.observe([T.PLATFORM_STATE, T.variables_spec("platform")], total_duration_s, start=stream_thread.start)
        stream_thread.join(timeout=_THREAD_JOIN_TIMEOUT_S)
    finally:
        _clear_retained_game_state(t.host, t.port)
    _run_a_t1_checks(t, cfg, observed, step_windows, stream_errors)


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
