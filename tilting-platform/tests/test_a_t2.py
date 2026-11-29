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


def _make_glove_sample(t_s: float, hx_deg: float, hy_deg: float) -> tuple[dict, float]:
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
        "is_calibrated": True,
        "is_connected": True,
        "firmware_version": 1,
    }
    return msg, t_s


def _make_platform_sample(
    t_s: float, x_deg: float, y_deg: float, *, fault: str = "none", is_e_stop: bool = False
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
        "source": "glove",
        "mode": "glove",
        "mode_button_presses": 0,
        "is_e_stop": is_e_stop,
        "is_laptop_connected": True,
        "is_glove_connected": True,
        "fault": fault,
    }
    return msg, t_s


def _simulate_glove_run(
    cfg: dict, max_tilt_deg: float, gain: float, deadzone_deg: float, max_speed_deg_s: float = 60.0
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
        hx = float(step["hand_tilt_x_deg"])
        hy = float(step["hand_tilt_y_deg"])
        goal_x = run_test._a_t2_expected_tilt(hx, gain, deadzone_deg, max_tilt_deg)
        goal_y = run_test._a_t2_expected_tilt(hy, gain, deadzone_deg, max_tilt_deg)
        n_ticks = int(round(float(step["hold_s"]) / dt_s))
        for _ in range(n_ticks):
            max_step = max_speed_deg_s * dt_s
            cur_x += max(-max_step, min(max_step, goal_x - cur_x))
            cur_y += max(-max_step, min(max_step, goal_y - cur_y))
            glove_samples.append(_make_glove_sample(t_now, hx, hy))
            platform_samples.append(_make_platform_sample(t_now, cur_x, cur_y))
            t_now += dt_s
        step_windows.append((step, t_start, t_now - 0.001))

    return step_windows, glove_samples, platform_samples


def test_fixture_and_compliant_glove_run_pass() -> None:
    cfg = json.loads((MODULE_DIR / "fixtures/A-T2/glove_data.json").read_text(encoding="utf-8"))
    ok, detail = run_test._validate_a_t2_fixture(cfg)
    assert ok, detail

    step_windows, g_samples, p_samples = _simulate_glove_run(cfg, 12.0, 1.0, 2.0)
    schema_err, fault_err, bound_err = run_test._check_a_t2_safety(g_samples, p_samples, 12.0, 3.0)
    track_err = run_test._check_a_t2_tracking(step_windows, g_samples, p_samples, 12.0, 1.0, 2.0, 3.0, 1.0)
    assert not (schema_err or fault_err or bound_err or track_err), (
        schema_err, fault_err, bound_err, track_err
    )


def test_violations_are_detected() -> None:
    cfg = json.loads((MODULE_DIR / "fixtures/A-T2/glove_data.json").read_text(encoding="utf-8"))
    step_windows, g_samples, p_samples = _simulate_glove_run(cfg, 12.0, 1.0, 2.0)

    # 1) Tracking error > 3 deg fails
    bad_track = copy.deepcopy(p_samples)
    idx = max(i for i, (_, t_s) in enumerate(bad_track) if t_s <= step_windows[2][2])
    bad_track[idx][0]["tilt_x_deg"] = 5.0  # expected 10.0, diff = 5.0 > 3.0
    assert run_test._check_a_t2_tracking(step_windows, g_samples, bad_track, 12.0, 1.0, 2.0, 3.0, 1.0)

    # 2) Exceeding max_tilt_deg fails bound check
    over_tilt = copy.deepcopy(p_samples)
    over_tilt[10][0]["applied_tilt_x_deg"] = 13.5
    _, _, bound_err = run_test._check_a_t2_safety(g_samples, over_tilt, 12.0, 3.0)
    assert bound_err

    # 3) E-stop / fault fails safety check
    estop = copy.deepcopy(p_samples)
    estop[5][0]["is_e_stop"] = True
    _, fault_err, _ = run_test._check_a_t2_safety(g_samples, estop, 12.0, 3.0)
    assert fault_err


def test_param_extraction_and_validation() -> None:
    cfg = json.loads((MODULE_DIR / "fixtures/A-T2/glove_data.json").read_text(encoding="utf-8"))

    bad_mode = copy.deepcopy(cfg)
    bad_mode["mode"] = "simple"
    ok, _ = run_test._validate_a_t2_fixture(bad_mode)
    assert not ok

    spec_msg = {
        "variables": [
            {"name": "max_tilt_deg", "value": 15.0},
            {"name": "glove_gain", "value": 0.8},
            {"name": "glove_deadzone_deg", "value": 1.5},
        ]
    }
    assert run_test._extract_a_t2_params(
        [(run_test.T.variables_spec("platform"), spec_msg, 1.0)], cfg
    ) == (15.0, 0.8, 1.5)
    assert run_test._extract_a_t2_params([], cfg) == (12.0, 1.0, 2.0)


if __name__ == "__main__":
    tests = [
        test_fixture_and_compliant_glove_run_pass,
        test_violations_are_detected,
        test_param_extraction_and_validation,
    ]
    for fn in tests:
        fn()
        print(f"  PASS  {fn.__name__}")
    print(f"A-T2 unit tests: PASS ({len(tests)}/{len(tests)})")
