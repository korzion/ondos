"""Offline unit tests for A-T2 helpers in tilting-platform/run_test.py (A-R2)."""
from __future__ import annotations

import copy
import json
import sys
from pathlib import Path

MODULE_DIR = Path(__file__).resolve().parents[1]
REPO_ROOT = MODULE_DIR.parent
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))
if str(MODULE_DIR) not in sys.path:
    sys.path.insert(0, str(MODULE_DIR))

import run_test  # noqa: E402

# Hand-calculated expected plate tilts for glove_data.json with max_tilt=12.0, gain=1.0, deadzone=2.0
# Formula: sign(hand) * max(0, |hand| - deadzone) * gain, clamped to +/-max_tilt
HAND_CALCULATED_TARGETS = {
    "level_start": (0.0, 0.0),
    "inside_deadzone": (0.0, 0.0),      # |1.2| <= 2.0
    "plus_x": (8.0, 0.0),               # (10 - 2) * 1 = 8.0
    "minus_x": (-8.0, 0.0),             # -(10 - 2) * 1 = -8.0
    "plus_y": (0.0, 8.0),
    "minus_y": (0.0, -8.0),
    "diagonal_pos_neg": (6.0, -6.0),    # (8 - 2) * 1 = 6.0
    "over_limit_clamped": (12.0, -12.0),  # (25 - 2) * 1 = 23 -> clamped to 12.0
    "level_end": (0.0, 0.0),
}


def _make_glove_sample(
    t_s: float, hx_deg: float, hy_deg: float, *, connected: bool = True, calibrated: bool = True
) -> tuple[dict, float]:
    msg = {
        "timestamp_s": t_s,
        "seq": int(round(t_s * 50.0)),
        "version": 1,
        "writer": "bridge",
        "hand_tilt_x_deg": hx_deg,
        "hand_tilt_y_deg": hy_deg,
        "ax_m_s2": 0.0,
        "ay_m_s2": 0.0,
        "az_m_s2": 9.81,
        "gx_deg_s": 0.0,
        "gy_deg_s": 0.0,
        "gz_deg_s": 0.0,
        "battery_pct": 90,
        "rssi_dbm": -50,
        "is_calibrated": calibrated,
        "is_connected": connected,
        "firmware_version": 1,
    }
    return msg, t_s


def _make_platform_sample(
    t_s: float,
    x_deg: float,
    y_deg: float,
    *,
    fault: str = "none",
    is_e_stop: bool = False,
    source: str = "glove",
    mode: str = "glove",
    laptop_connected: bool = True,
    glove_connected: bool = True,
) -> tuple[dict, float]:
    msg = {
        "timestamp_s": t_s,
        "seq": int(round(t_s * 50.0)),
        "version": 1,
        "writer": "bridge",
        "tilt_x_deg": x_deg,
        "tilt_y_deg": y_deg,
        "applied_tilt_x_deg": x_deg,
        "applied_tilt_y_deg": y_deg,
        "source": source,
        "mode": mode,
        "mode_button_presses": 0,
        "is_e_stop": is_e_stop,
        "is_laptop_connected": laptop_connected,
        "is_glove_connected": glove_connected,
        "fault": fault,
    }
    return msg, t_s


def _simulate_hand_calculated_run(
    cfg: dict, *, glove_offset_s: float = 0.0, max_speed_deg_s: float = 60.0
) -> tuple[list[tuple[dict, float, float]], list[tuple[dict, float]], list[tuple[dict, float]]]:
    dt_s = 0.02
    cur_x = 0.0
    cur_y = 0.0
    t_now = 1000.0
    step_windows = []
    glove_samples = []
    platform_samples = []

    for step in cfg["steps"]:
        t_start = t_now
        hx, hy = float(step["hand_tilt_x_deg"]), float(step["hand_tilt_y_deg"])
        goal_x, goal_y = HAND_CALCULATED_TARGETS[step["name"]]
        n_ticks = int(round(float(step["hold_s"]) / dt_s))
        for _ in range(n_ticks):
            max_step = max_speed_deg_s * dt_s
            cur_x += max(-max_step, min(max_step, goal_x - cur_x))
            cur_y += max(-max_step, min(max_step, goal_y - cur_y))
            glove_samples.append(_make_glove_sample(t_now + glove_offset_s, hx, hy))
            platform_samples.append(_make_platform_sample(t_now, cur_x, cur_y))
            t_now += dt_s
        step_windows.append((step, t_start, t_now))

    return step_windows, glove_samples, platform_samples


def test_compliant_run_and_timing_offset_pass() -> None:
    cfg = json.loads((MODULE_DIR / "fixtures/A-T2/glove_data.json").read_text(encoding="utf-8"))
    ok, detail = run_test._validate_a_t2_fixture(cfg)
    assert ok, detail

    params = run_test.AT2Params(12.0, 1.0, 2.0, 3.0, 1.0)
    for offset_s in (0.0, -0.02):
        step_windows, g_samples, p_samples = _simulate_hand_calculated_run(cfg, glove_offset_s=offset_s)
        schema_err, fault_err, bound_err = run_test._check_a_t2_safety(g_samples, p_samples, 12.0)
        state_err = run_test._check_a_t2_state(g_samples, p_samples, step_windows[0][1])
        track_err = run_test._check_a_t2_tracking(step_windows, g_samples, p_samples, params)
        assert not (schema_err or fault_err or bound_err or state_err or track_err), (
            offset_s, schema_err, fault_err, bound_err, state_err, track_err
        )


def test_stationary_plate_and_disconnected_glove_fail() -> None:
    cfg = json.loads((MODULE_DIR / "fixtures/A-T2/glove_data.json").read_text(encoding="utf-8"))
    params = run_test.AT2Params(12.0, 1.0, 2.0, 3.0, 1.0)
    step_windows, g_samples, p_samples = _simulate_hand_calculated_run(cfg)

    zero_g = [_make_glove_sample(t_s, 0.0, 0.0) for _, t_s in g_samples]
    zero_p = [_make_platform_sample(t_s, 0.0, 0.0) for _, t_s in p_samples]
    assert run_test._check_a_t2_tracking(step_windows, zero_g, zero_p, params)

    bad_g = [_make_glove_sample(t_s, m["hand_tilt_x_deg"], m["hand_tilt_y_deg"], connected=False) for m, t_s in g_samples]
    bad_p = [_make_platform_sample(t_s, m["tilt_x_deg"], m["tilt_y_deg"], source="none", mode="simple") for m, t_s in p_samples]
    assert run_test._check_a_t2_state(bad_g, p_samples, step_windows[0][1])
    assert run_test._check_a_t2_state(g_samples, bad_p, step_windows[0][1])


def test_safety_and_post_settle_violations_detected() -> None:
    cfg = json.loads((MODULE_DIR / "fixtures/A-T2/glove_data.json").read_text(encoding="utf-8"))
    params = run_test.AT2Params(12.0, 1.0, 2.0, 3.0, 1.0)
    step_windows, g_samples, p_samples = _simulate_hand_calculated_run(cfg)

    drifted = copy.deepcopy(p_samples)
    t_start = step_windows[2][1]
    mid_idx = next(i for i, (_, t_s) in enumerate(drifted) if t_s >= t_start + 1.02)
    drifted[mid_idx][0]["tilt_x_deg"] = 3.0
    assert run_test._check_a_t2_tracking(step_windows, g_samples, drifted, params)

    over_imu = copy.deepcopy(p_samples)
    over_imu[10][0]["tilt_x_deg"] = 12.8
    _, _, bound_err = run_test._check_a_t2_safety(g_samples, over_imu, 12.0)
    assert bound_err

    estop = copy.deepcopy(p_samples)
    estop[5][0]["is_e_stop"] = True
    _, fault_err, _ = run_test._check_a_t2_safety(g_samples, estop, 12.0)
    assert fault_err


def test_params_and_cleanup() -> None:
    assert run_test._extract_a_t2_params([]) is None

    spec_msg = {
        "variables": [
            {"name": "max_tilt_deg", "value": 12.0},
            {"name": "glove_gain", "value": 0.0},
            {"name": "glove_deadzone_deg", "value": 1.5},
        ]
    }
    assert run_test._extract_a_t2_params([(run_test.T.variables_spec("platform"), spec_msg, 1.0)]) == (
        12.0,
        0.0,
        1.5,
    )

    events: list[tuple[str, object]] = []

    class FakeBus:
        def publish(self, topic: str, payload: dict) -> None:
            full_msg = {
                "timestamp_s": 1000.0,
                "seq": 1,
                "version": 1,
                "writer": "game_manager",
                **payload,
            }
            run_test.validate(topic, full_msg)
            events.append(("publish", (topic, payload["state"], payload["mode"], payload["game_id"])))

        def clear_retained(self, topic: str) -> None:
            events.append(("clear_retained", topic))

    run_test._cleanup_a_t2_game_state(FakeBus(), "demo", wait_s=0.0)
    assert events == [
        ("publish", (run_test.T.GAME_STATE, "setup", "glove", None)),
        ("clear_retained", run_test.T.GAME_STATE),
    ]

    class NoClearBus:
        def publish(self, topic: str, payload: dict) -> None:
            pass

    raised = False
    try:
        run_test._cleanup_a_t2_game_state(NoClearBus(), "demo", wait_s=0.0)
    except RuntimeError:
        raised = True
    assert raised


if __name__ == "__main__":
    tests = [
        test_compliant_run_and_timing_offset_pass,
        test_stationary_plate_and_disconnected_glove_fail,
        test_safety_and_post_settle_violations_detected,
        test_params_and_cleanup,
    ]
    for fn in tests:
        fn()
        print(f"  PASS  {fn.__name__}")
    print(f"A-T2 unit tests: PASS ({len(tests)}/{len(tests)})")
