"""C-T2 (frame_age_ms) and C-T9 (no hand_present) of run_test.py.

C-T2 runs whole (it needs no camera). C-T9 plays a clip through Vision, which takes about a minute, so its checks are
tested here on given vision/edit_state sequences; `python vision/run_test.py C-T9` plays the synthetic clip."""
from __future__ import annotations

import json
import shutil
import subprocess
import sys
from pathlib import Path

import pytest

from shared.testing import TestContext as Context
from vision import run_test as rt

VISION_DIR = Path(__file__).resolve().parents[1]
RUN_TEST = VISION_DIR / "run_test.py"


def copy_fixture(test_id: str, tmp_path: Path) -> Path:
    folder = tmp_path / test_id
    shutil.copytree(VISION_DIR / "fixtures" / test_id, folder)
    return folder


def edit_params(folder: Path, **changes) -> None:
    params = json.loads((folder / "params.json").read_text(encoding="utf-8"))
    params.update(changes)
    (folder / "params.json").write_text(json.dumps(params), encoding="utf-8")


def run(test_id: str, folder: Path | None = None) -> tuple[int, str]:
    args = [sys.executable, str(RUN_TEST), test_id] + ([] if folder is None else ["--input", str(folder)])
    result = subprocess.run(args, capture_output=True, text=True, cwd=VISION_DIR)
    return result.returncode, result.stdout + result.stderr


def failed(output: str) -> list[str]:
    return [line for line in output.splitlines() if line.strip().startswith("FAIL ")]


# ------------------------------------------------------------ C-T2
def write_recording(folder: Path, change=None) -> None:
    """The synthetic recording of the fixture as a file, changed by change(lines); params then read the file."""
    params = json.loads((folder / "params.json").read_text(encoding="utf-8"))
    lines = rt._c_t2_synthetic_lines(params["synthetic"])
    if change is not None:
        change(lines)
    header = {"type": "header", "format_version": 1, "game_id": "20261201-200000", "maze_id": "demo"}
    (folder / "recording.jsonl").write_text("".join(json.dumps(line) + "\n" for line in [header, *lines]),
                                            encoding="utf-8")
    edit_params(folder, recording="recording.jsonl")


def test_c_t2_example_passes():
    code, output = run("C-T2")
    assert code == 0 and "C-T2: PASS" in output, output


def test_c_t2_reads_a_recording_file(tmp_path):
    folder = copy_fixture("C-T2", tmp_path)
    write_recording(folder)
    code, output = run("C-T2", folder)
    assert code == 0 and "recording.jsonl" in output, output


def test_c_t2_fails_on_one_frame_age_of_40_ms(tmp_path):
    folder = copy_fixture("C-T2", tmp_path)
    write_recording(folder, lambda lines: lines[500]["msg"].update(frame_age_ms=40.0))
    code, output = run("C-T2", folder)
    assert code != 0 and any("every frame_age_ms below 40 ms" in line and "1 of 1801" in line
                             for line in failed(output)), output


def test_c_t2_passes_just_below_the_limit(tmp_path):
    folder = copy_fixture("C-T2", tmp_path)
    write_recording(folder, lambda lines: lines[500]["msg"].update(frame_age_ms=39.9))
    assert run("C-T2", folder)[0] == 0


def test_c_t2_fails_on_a_replayed_recording(tmp_path):
    folder = copy_fixture("C-T2", tmp_path)
    write_recording(folder, lambda lines: lines[10]["msg"].update(writer="replay"))
    code, output = run("C-T2", folder)
    assert code != 0 and any("live Vision output" in line for line in failed(output)), output


def test_c_t2_fails_on_a_short_recording(tmp_path):
    folder = copy_fixture("C-T2", tmp_path)
    write_recording(folder, lambda lines: lines.__delitem__(slice(900, None)))  # about 30 s
    code, output = run("C-T2", folder)
    assert code != 0 and any("at least 60 s long" in line for line in failed(output)), output


def test_c_t2_reads_only_the_ball_lines(tmp_path):
    folder = copy_fixture("C-T2", tmp_path)
    write_recording(folder, lambda lines: lines.insert(1, {"t_recv_s": lines[0]["t_recv_s"], "topic": "vision/status",
                                                          "msg": {"frame_age_ms": 99.0}}))
    assert run("C-T2", folder)[0] == 0


def test_c_t2_fails_without_ball_lines(tmp_path):
    folder = copy_fixture("C-T2", tmp_path)
    write_recording(folder, lambda lines: lines.clear())
    code, output = run("C-T2", folder)
    assert code != 0 and "Traceback" not in output, output


@pytest.mark.parametrize("params_text", [
    "{ broken",
    json.dumps({"recording": None, "synthetic": None, "max_frame_age_ms": 40, "min_duration_s": 60}),
    json.dumps({"recording": None, "synthetic": {"seed": 1, "duration_s": 60, "fps_hz": 30, "frame_age_ms": [30, 12]},
                "max_frame_age_ms": 40, "min_duration_s": 60}),
    json.dumps({"recording": "missing.jsonl", "synthetic": None, "max_frame_age_ms": 40, "min_duration_s": 60}),
    json.dumps({"recording": None, "synthetic": None, "min_duration_s": 60}),
])
def test_c_t2_an_unusable_input_is_one_failed_check(tmp_path, params_text):
    folder = copy_fixture("C-T2", tmp_path)
    (folder / "params.json").write_text(params_text, encoding="utf-8")
    code, output = run("C-T2", folder)
    assert code != 0 and "Traceback" not in output and len(failed(output)) == 1, output
    assert "inputs:" in failed(output)[0]


# ------------------------------------------------------------ C-T9 checks on given edit_state sequences
def edit_line(time_s: float, state: str, reason: str | None = None) -> tuple[float, dict]:
    return time_s, {"state": state, "reason": reason, "maze_id": "m", "game_id": None}


def play_ending(seconds: int, states: dict[int, tuple[str, str | None]] | None = None, start: str = "clear"):
    """A start state at 0 s, then clear once a second, with the given states at given seconds."""
    lines = [edit_line(0.0, "occluded", "markers_hidden"), edit_line(1.0, start)]
    for second in range(2, seconds + 1):
        lines.append(edit_line(float(second), *((states or {}).get(second, ("clear", None)))))
    return lines


def check_clip(monkeypatch, lines, end_s, synthetic=True, min_duration_s=300.0):
    monkeypatch.setattr(rt, "_c_t9_play_clip", lambda clip_dir, inputs, maze_files_dir: (lines, end_s))
    t = Context("C-T9", VISION_DIR / "fixtures" / "C-T9")
    inputs = {"synthetic": {} if synthetic else None, "min_duration_s": min_duration_s, "max_edit_state_gap_s": 2.0}
    rt._check_c_t9_clip(t, "play", inputs, Path("."), Path("."))
    return {check.name: (check.ok, check.detail) for check in t.checks}


def test_c_t9_a_clear_play_passes(monkeypatch):
    results = check_clip(monkeypatch, play_ending(30), 30.5)
    assert all(ok for ok, _ in results.values()) and len(results) == 3, results


def test_c_t9_one_hand_present_fails_with_its_time(monkeypatch):
    results = check_clip(monkeypatch, play_ending(30, {12: ("hand_present", "hand")}), 30.5)
    ok, detail = results["play: no hand_present"]
    assert not ok and "first at 12.0 s" in detail


def test_c_t9_a_hand_present_before_the_maze_is_read_counts_too(monkeypatch):
    lines = [edit_line(0.0, "hand_present", "hand"), *play_ending(30)[1:]]
    assert not check_clip(monkeypatch, lines, 30.5)["play: no hand_present"][0]


def test_c_t9_occluded_is_not_hand_present(monkeypatch):
    results = check_clip(monkeypatch, play_ending(30, {12: ("occluded", "markers_hidden")}), 30.5)
    assert results["play: no hand_present"][0]


def test_c_t9_fails_when_the_maze_is_never_read(monkeypatch):
    lines = [edit_line(float(second), "occluded", "markers_hidden") for second in range(10)]
    results = check_clip(monkeypatch, lines, 10.0)
    assert results["play: clip usable (Vision read the maze: edit_state clear)"] == (False, "never clear")
    assert set(results) == {"play: clip usable (Vision read the maze: edit_state clear)", "play: no hand_present"}


def test_c_t9_hand_present_is_checked_also_when_the_maze_is_never_read(monkeypatch):
    lines = [edit_line(float(second), "hand_present", "hand") for second in range(10)]
    ok, detail = check_clip(monkeypatch, lines, 10.0)["play: no hand_present"]
    assert not ok and "10 hand_present" in detail


def test_c_t9_fails_without_any_edit_state(monkeypatch):
    results = check_clip(monkeypatch, [], 10.0)
    assert results["play: clip usable (Vision read the maze: edit_state clear)"][0] is False
    assert results["play: no hand_present"] == (False, "no vision/edit_state at all")


def test_c_t9_fails_on_a_gap_in_the_edit_state(monkeypatch):
    lines = [line for line in play_ending(30) if not 10.0 < line[0] < 15.0]
    ok, detail = check_clip(monkeypatch, lines, 30.5)["play: vision/edit_state published the whole time"]
    assert not ok and "5.0 s" in detail


def test_c_t9_counts_a_gap_at_the_end_of_the_clip(monkeypatch):
    ok, _ = check_clip(monkeypatch, play_ending(30), 35.0)["play: vision/edit_state published the whole time"]
    assert not ok


def test_c_t9_a_recorded_clip_needs_5_min_of_play(monkeypatch):
    short = check_clip(monkeypatch, play_ending(200), 200.5, synthetic=False)
    assert short["play: at least 300 s of play after the maze was read"][0] is False
    long = check_clip(monkeypatch, play_ending(302), 302.5, synthetic=False)
    assert long["play: at least 300 s of play after the maze was read"][0] is True


@pytest.mark.parametrize("change", [
    lambda params: params.pop("max_edit_state_gap_s"),
    lambda params: params["synthetic"].update(shadow_gain=1.5),
    lambda params: params["synthetic"].update(tilt_period_s=0),
    lambda params: params.update(maze_file="missing.json"),
    lambda params: params.update(synthetic=None, clips=["../x"]),
])
def test_c_t9_an_unusable_input_is_one_failed_check(tmp_path, change):
    folder = copy_fixture("C-T9", tmp_path)
    params = json.loads((folder / "params.json").read_text(encoding="utf-8"))
    change(params)
    (folder / "params.json").write_text(json.dumps(params), encoding="utf-8")
    code, output = run("C-T9", folder)
    assert code != 0 and "Traceback" not in output and len(failed(output)) == 1, output


def test_c_t9_broken_json_is_one_failed_check(tmp_path):
    folder = copy_fixture("C-T9", tmp_path)
    (folder / "params.json").write_text("{ broken", encoding="utf-8")
    code, output = run("C-T9", folder)
    assert code != 0 and "Traceback" not in output and len(failed(output)) == 1, output
