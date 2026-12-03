"""Offline unit tests for A-T1 helpers in tilting-platform/run_test.py (A-R1)."""
from __future__ import annotations

import copy
import json
import math
import random
import sys
from pathlib import Path

MODULE_DIR = Path(__file__).resolve().parents[1]
REPO_ROOT = MODULE_DIR.parent
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))
if str(MODULE_DIR) not in sys.path:
    sys.path.insert(0, str(MODULE_DIR))

import run_test  # noqa: E402

SAMPLE_DT_S = 0.02
JITTER_RUN_COUNT = 20
MAX_JITTER_S = 0.0015
IMU_NOISE_DEG = 0.2
BASE_TIME_S = 1000.0


def _make_platform_sample(
    msg_ts_s: float, x_deg: float, y_deg: float, *, recv_s: float | None = None, imu_x: float | None = None, imu_y: float | None = None
) -> tuple[dict, float]:
    msg = {
        "timestamp_s": msg_ts_s, "seq": int(round((msg_ts_s if recv_s is None else recv_s) * 50.0)), "version": 1, "writer": "bridge",
        "tilt_x_deg": x_deg if imu_x is None else imu_x, "tilt_y_deg": y_deg if imu_y is None else imu_y,
        "applied_tilt_x_deg": x_deg, "applied_tilt_y_deg": y_deg,
        "source": "simple", "mode": "simple", "mode_button_presses": 0,
        "is_e_stop": False, "is_laptop_connected": True, "is_glove_connected": False, "fault": "none",
    }
    return msg, (msg_ts_s if recv_s is None else recv_s)


def _simulate_trajectory(
    cfg: dict, max_tilt_deg: float, max_speed_deg_s: float, *, rng: random.Random | None = None, noise_deg: float = 0.0
) -> tuple[list[tuple[dict, float, float]], list[tuple[dict, float]]]:
    cur_x = cur_y = 0.0
    t_now = BASE_TIME_S
    step_windows, samples = [], []
    for step in cfg["targets"]:
        t_start = t_now
        goal_x = run_test._clamp(float(step["target_tilt_x_deg"]), max_tilt_deg)
        goal_y = run_test._clamp(float(step["target_tilt_y_deg"]), max_tilt_deg)
        for _ in range(int(round(float(step["hold_s"]) / SAMPLE_DT_S))):
            max_step = max_speed_deg_s * SAMPLE_DT_S
            cur_x += max(-max_step, min(max_step, goal_x - cur_x))
            cur_y += max(-max_step, min(max_step, goal_y - cur_y))
            ts = t_now + (rng.uniform(-MAX_JITTER_S, MAX_JITTER_S) if rng else 0.0)
            imu_x = cur_x + (rng.uniform(-noise_deg, noise_deg) if rng else 0.0)
            imu_y = cur_y + (rng.uniform(-noise_deg, noise_deg) if rng else 0.0)
            samples.append(_make_platform_sample(ts, cur_x, cur_y, recv_s=t_now, imu_x=imu_x, imu_y=imu_y))
            t_now += SAMPLE_DT_S
        step_windows.append((step, t_start, t_now - 0.001))
    return step_windows, samples


def test_fixture_and_compliant_trajectory_pass() -> None:
    cfg = json.loads((MODULE_DIR / "fixtures/A-T1/targets.json").read_text(encoding="utf-8"))
    ok, detail = run_test._validate_a_t1_fixture(cfg)
    assert ok, detail
    step_windows, samples = _simulate_trajectory(cfg, 12.0, 60.0)
    valid, schema_err = run_test._validate_platform_samples(samples)
    assert not schema_err and not run_test._check_a_t1_faults(valid)
    assert not run_test._check_clamped_motion_coverage(cfg["targets"], 12.0)
    assert not run_test._check_a_t1_angle_bounds(valid, 12.0)
    assert not run_test._check_a_t1_speed_limits(valid, 60.0, float(cfg["speed_margin_deg_s"]))
    assert not run_test._check_a_t1_step_tracking(step_windows, valid, 12.0, cfg)


def test_timestamp_jitter_passes_twenty_runs() -> None:
    cfg = json.loads((MODULE_DIR / "fixtures/A-T1/targets.json").read_text(encoding="utf-8"))
    for seed in range(JITTER_RUN_COUNT):
        rng = random.Random(seed)
        step_windows, samples = _simulate_trajectory(cfg, 12.0, 60.0, rng=rng, noise_deg=IMU_NOISE_DEG)
        speed_err = run_test._check_a_t1_speed_limits(samples, 60.0, float(cfg["speed_margin_deg_s"]))
        track_err = run_test._check_a_t1_step_tracking(step_windows, samples, 12.0, cfg)
        assert not speed_err and not track_err, (seed, speed_err, track_err)


def test_speed_jump_and_small_move_violations_caught() -> None:
    cfg = json.loads((MODULE_DIR / "fixtures/A-T1/targets.json").read_text(encoding="utf-8"))
    _, samples = _simulate_trajectory(cfg, 12.0, 60.0)
    applied_jump = copy.deepcopy(samples)
    applied_jump[2][0]["timestamp_s"] = applied_jump[1][0]["timestamp_s"] + 0.004
    applied_jump[2][0]["applied_tilt_x_deg"] = 10.0
    assert run_test._check_a_t1_speed_limits(applied_jump, 60.0, 5.0)
    imu_jump = copy.deepcopy(samples)
    imu_jump[2][0]["tilt_x_deg"] = 10.0
    assert run_test._check_a_t1_speed_limits(imu_jump, 60.0, 5.0)

    small_cfg = copy.deepcopy(cfg)
    small_cfg["targets"] = [
        {"name": "zero", "target_tilt_x_deg": 0.0, "target_tilt_y_deg": 0.0, "hold_s": 1.3},
        {"name": "move6", "target_tilt_x_deg": 6.0, "target_tilt_y_deg": -6.0, "hold_s": 1.4},
    ]
    for fast_speed in (80.0, 120.0, 130.0):
        _, fast_small = _simulate_trajectory(small_cfg, 12.0, fast_speed)
        assert run_test._check_a_t1_speed_limits(fast_small, 60.0, 5.0), fast_speed


def test_settle_continuity_applied_and_nan_checks() -> None:
    cfg = json.loads((MODULE_DIR / "fixtures/A-T1/targets.json").read_text(encoding="utf-8"))
    step_windows, samples = _simulate_trajectory(cfg, 12.0, 60.0)
    post_idx = next(i for i, (_, ts) in enumerate(samples) if step_windows[1][1] + 1.05 <= ts <= step_windows[1][2] - 0.1)
    for field, bad_val in (("tilt_x_deg", 2.0), ("applied_tilt_x_deg", 0.0), ("source", "none"), ("mode", "glove"), ("is_laptop_connected", False)):
        bad = copy.deepcopy(samples)
        bad[post_idx][0][field] = bad_val
        assert run_test._check_a_t1_step_tracking(step_windows, bad, 12.0, cfg), field
    nan_sample = copy.deepcopy(samples)
    nan_sample[post_idx][0]["tilt_x_deg"] = math.nan
    assert run_test._check_a_t1_angle_bounds(nan_sample, 12.0)
    assert run_test._check_a_t1_speed_limits(nan_sample, 60.0, 5.0)
    assert run_test._check_a_t1_step_tracking(step_windows, nan_sample, 12.0, cfg)
    sparse = [samples[0], samples[-1]]
    assert run_test._check_a_t1_step_tracking([step_windows[0]], sparse, 12.0, cfg)
    gapped = [(m, t_s) for m, t_s in samples if not (step_windows[1][1] + 0.4 <= t_s <= step_windows[1][1] + 0.7)]
    assert run_test._check_a_t1_step_tracking(step_windows, gapped, 12.0, cfg)


def test_invalid_schema_sample_does_not_crash() -> None:
    cfg = json.loads((MODULE_DIR / "fixtures/A-T1/targets.json").read_text(encoding="utf-8"))
    step_windows, samples = _simulate_trajectory(cfg, 12.0, 60.0)
    broken = copy.deepcopy(samples)
    del broken[20][0]["tilt_x_deg"]
    valid, schema_err = run_test._validate_platform_samples(broken)
    assert len(schema_err) == 1
    assert not run_test._check_a_t1_faults(valid)
    assert not run_test._check_a_t1_step_tracking(step_windows, valid, 12.0, cfg)


def test_fixture_motion_margin_and_mandatory_spec() -> None:
    cfg = json.loads((MODULE_DIR / "fixtures/A-T1/targets.json").read_text(encoding="utf-8"))
    for key, val in (("mode", "ai"), ("command_rate_hz", 2.0), ("tolerance_deg", 30.0), ("speed_margin_deg_s", 1000.0)):
        bad = copy.deepcopy(cfg)
        bad[key] = val
        assert not run_test._validate_a_t1_fixture(bad)[0], (key, val)
    one_deg = copy.deepcopy(cfg)
    one_deg["targets"] = [{"name": "tiny", "target_tilt_x_deg": 1.0, "target_tilt_y_deg": 1.0, "hold_s": 1.4}]
    assert not run_test._validate_a_t1_fixture(one_deg)[0]
    assert run_test._check_clamped_motion_coverage(cfg["targets"], 2.0)

    spec_ok = {"timestamp_s": 1.0, "seq": 1, "version": 1, "writer": "bridge", "variables": [{"name": "max_tilt_deg", "value": 15.0, "default": 15.0, "min": 1.0, "max": 20.0, "choices": None, "is_live": True, "description": "m"}, {"name": "max_tilt_speed_deg_s", "value": 90.0, "default": 90.0, "min": 1.0, "max": 120.0, "choices": None, "is_live": True, "description": "s"}]}
    replay_spec = {**spec_ok, "writer": "replay"}
    incomplete_spec = {**spec_ok, "variables": [spec_ok["variables"][0]]}
    assert run_test._extract_platform_limits([], cfg)[2]
    assert run_test._extract_platform_limits([(run_test.T.variables_spec("platform"), replay_spec, 1.0)], cfg)[2]
    assert run_test._extract_platform_limits([(run_test.T.variables_spec("platform"), incomplete_spec, 1.0)], cfg)[2]
    assert run_test._extract_platform_limits([(run_test.T.variables_spec("platform"), spec_ok, 1.0)], cfg) == (15.0, 90.0, [])


if __name__ == "__main__":
    tests = [
        test_fixture_and_compliant_trajectory_pass,
        test_timestamp_jitter_passes_twenty_runs,
        test_speed_jump_and_small_move_violations_caught,
        test_settle_continuity_applied_and_nan_checks,
        test_invalid_schema_sample_does_not_crash,
        test_fixture_motion_margin_and_mandatory_spec,
    ]
    for fn in tests:
        fn()
        print(f"  PASS  {fn.__name__}")
    print(f"A-T1 unit tests: PASS ({len(tests)}/{len(tests)})")
