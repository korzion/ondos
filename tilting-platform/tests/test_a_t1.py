"""Offline unit tests for A-T1 helpers in tilting-platform/run_test.py (A-R1)."""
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


def _make_platform_sample(t_s: float, x_deg: float, y_deg: float, *, fault: str = "none", is_e_stop: bool = False) -> tuple[dict, float]:
    msg = {
        "timestamp_s": t_s,
        "seq": int(round(t_s * 50.0)),
        "version": 1,
        "writer": "bridge",
        "tilt_x_deg": x_deg,
        "tilt_y_deg": y_deg,
        "applied_tilt_x_deg": x_deg,
        "applied_tilt_y_deg": y_deg,
        "source": "simple",
        "mode": "simple",
        "mode_button_presses": 0,
        "is_e_stop": is_e_stop,
        "is_laptop_connected": True,
        "is_glove_connected": False,
        "fault": fault,
    }
    return msg, t_s


def _simulate_trajectory(cfg: dict, max_tilt_deg: float, max_speed_deg_s: float) -> tuple[list[tuple[dict, float, float]], list[tuple[dict, float]]]:
    dt_s = 0.02
    cur_x = 0.0
    cur_y = 0.0
    t_now = 1000.0
    step_windows = []
    samples = []
    for step in cfg["targets"]:
        t_start = t_now
        goal_x = run_test._clamp(float(step["target_tilt_x_deg"]), max_tilt_deg)
        goal_y = run_test._clamp(float(step["target_tilt_y_deg"]), max_tilt_deg)
        n_ticks = int(round(float(step["hold_s"]) / dt_s))
        for _ in range(n_ticks):
            max_step = max_speed_deg_s * dt_s
            cur_x += max(-max_step, min(max_step, goal_x - cur_x))
            cur_y += max(-max_step, min(max_step, goal_y - cur_y))
            samples.append(_make_platform_sample(t_now, cur_x, cur_y))
            t_now += dt_s
        step_windows.append((step, t_start, t_now - 0.001))
    return step_windows, samples


def test_fixture_and_compliant_trajectory_pass() -> None:
    cfg = json.loads((MODULE_DIR / "fixtures/A-T1/targets.json").read_text(encoding="utf-8"))
    ok, detail = run_test._validate_a_t1_fixture(cfg)
    assert ok, detail

    step_windows, samples = _simulate_trajectory(cfg, 12.0, 60.0)
    schema_err, fault_err, bound_err, speed_err = run_test._check_a_t1_samples_safety(samples, 12.0, 60.0, cfg)
    track_err = run_test._check_a_t1_step_tracking(step_windows, samples, 12.0, 1.0, 1.0)
    assert not (schema_err or fault_err or bound_err or speed_err or track_err), (
        schema_err, fault_err, bound_err, speed_err, track_err
    )


def test_violations_are_detected() -> None:
    cfg = json.loads((MODULE_DIR / "fixtures/A-T1/targets.json").read_text(encoding="utf-8"))
    step_windows, samples = _simulate_trajectory(cfg, 12.0, 60.0)

    # 1) Too-slow response misses settle timeout
    slow_windows, slow_samples = _simulate_trajectory(cfg, 12.0, 2.0)
    assert run_test._check_a_t1_step_tracking(slow_windows, slow_samples, 12.0, 1.0, 1.0)

    # 2) Exceeding max_tilt_deg fails bound check
    over_samples = copy.deepcopy(samples)
    over_samples[10][0]["applied_tilt_x_deg"] = 13.5
    _, _, bound_err, _ = run_test._check_a_t1_samples_safety(over_samples, 12.0, 60.0, cfg)
    assert bound_err

    # 3) Exceeding slew rate fails speed check
    fast_samples = copy.deepcopy(samples)
    fast_samples[1][0]["applied_tilt_x_deg"] = 5.0
    _, _, _, speed_err = run_test._check_a_t1_samples_safety(fast_samples, 12.0, 60.0, cfg)
    assert speed_err

    # 4) Fault / E-stop fails safety check
    fault_samples = copy.deepcopy(samples)
    fault_samples[5][0]["fault"] = "imu"
    _, fault_err, _, _ = run_test._check_a_t1_samples_safety(fault_samples, 12.0, 60.0, cfg)
    assert fault_err

    # 5) Brief overshoot that drifts away by end of hold still fails tracking
    drift_samples = copy.deepcopy(samples)
    drift_idx = max(i for i, (_, t_s) in enumerate(drift_samples) if t_s <= step_windows[1][2])
    drift_samples[drift_idx][0]["tilt_x_deg"] = 2.0
    assert run_test._check_a_t1_step_tracking(step_windows, drift_samples, 12.0, 1.0, 1.0)


def test_fixture_validation_and_limit_extraction() -> None:
    cfg = json.loads((MODULE_DIR / "fixtures/A-T1/targets.json").read_text(encoding="utf-8"))

    bad_mode = copy.deepcopy(cfg)
    bad_mode["mode"] = "glove"
    ok, _ = run_test._validate_a_t1_fixture(bad_mode)
    assert not ok

    bad_maze = copy.deepcopy(cfg)
    bad_maze["maze_id"] = "   "
    ok, _ = run_test._validate_a_t1_fixture(bad_maze)
    assert not ok

    spec_msg = {
        "variables": [
            {"name": "max_tilt_deg", "value": 15.0},
            {"name": "max_tilt_speed_deg_s", "value": 90.0},
        ]
    }
    assert run_test._extract_platform_limits(
        [(run_test.T.variables_spec("platform"), spec_msg, 1.0)], cfg
    ) == (15.0, 90.0)
    assert run_test._extract_platform_limits([], cfg) == (12.0, 60.0)

    replay_msg, _ = _make_platform_sample(10.0, 0.0, 0.0)
    replay_msg["writer"] = "replay"
    early_msg, _ = _make_platform_sample(9.5, 0.0, 0.0)
    live_msg, _ = _make_platform_sample(10.5, 1.0, -1.0)
    observed = [
        (run_test.T.PLATFORM_STATE, replay_msg, 10.0),
        (run_test.T.PLATFORM_STATE, early_msg, 9.5),
        (run_test.T.PLATFORM_STATE, live_msg, 10.5),
    ]
    live = run_test._live_platform_samples(observed, min_t_s=10.0)
    assert len(live) == 1 and live[0][1] == 10.5


if __name__ == "__main__":
    tests = [
        test_fixture_and_compliant_trajectory_pass,
        test_violations_are_detected,
        test_fixture_validation_and_limit_extraction,
    ]
    for fn in tests:
        fn()
        print(f"  PASS  {fn.__name__}")
    print(f"A-T1 unit tests: PASS ({len(tests)}/{len(tests)})")
