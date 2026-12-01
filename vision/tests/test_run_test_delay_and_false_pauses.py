"""C-T2 (frame_age_ms) and C-T9 (no hand_present) of run_test.py, on copies of their example recordings."""
from __future__ import annotations

import json
import shutil
import subprocess
import sys
from pathlib import Path

import pytest

VISION_DIR = Path(__file__).resolve().parents[1]
RUN_TEST = VISION_DIR / "run_test.py"


def copy_fixture(test_id: str, tmp_path: Path) -> Path:
    folder = tmp_path / test_id
    shutil.copytree(VISION_DIR / "fixtures" / test_id, folder)
    return folder


def read_lines(folder: Path) -> list[dict]:
    return [json.loads(raw) for raw in (folder / "recording.jsonl").read_text(encoding="utf-8").splitlines()]


def write_lines(folder: Path, lines: list[dict]) -> None:
    (folder / "recording.jsonl").write_text("".join(json.dumps(line) + "\n" for line in lines), encoding="utf-8")


def run(test_id: str, folder: Path | None = None) -> tuple[int, str]:
    args = [sys.executable, str(RUN_TEST), test_id] + ([] if folder is None else ["--input", str(folder)])
    result = subprocess.run(args, capture_output=True, text=True, cwd=VISION_DIR)
    return result.returncode, result.stdout + result.stderr


def failed(output: str) -> list[str]:
    return [line for line in output.splitlines() if line.strip().startswith("FAIL ")]


@pytest.mark.parametrize("test_id", ["C-T2", "C-T9"])
def test_the_example_recording_passes(test_id):
    code, output = run(test_id)
    assert code == 0 and f"{test_id}: PASS" in output, output


# ------------------------------------------------------------ C-T2
def test_c_t2_fails_on_one_frame_age_of_40_ms(tmp_path):
    folder = copy_fixture("C-T2", tmp_path)
    lines = read_lines(folder)
    lines[500]["msg"]["frame_age_ms"] = 40.0
    write_lines(folder, lines)
    code, output = run("C-T2", folder)
    assert code != 0 and any("every frame_age_ms below 40 ms" in line and "1 of 1801" in line
                             for line in failed(output)), output


def test_c_t2_passes_just_below_the_limit(tmp_path):
    folder = copy_fixture("C-T2", tmp_path)
    lines = read_lines(folder)
    lines[500]["msg"]["frame_age_ms"] = 39.9
    write_lines(folder, lines)
    assert run("C-T2", folder)[0] == 0


def test_c_t2_fails_on_a_replayed_recording(tmp_path):
    folder = copy_fixture("C-T2", tmp_path)
    lines = read_lines(folder)
    lines[10]["msg"]["writer"] = "replay"
    write_lines(folder, lines)
    code, output = run("C-T2", folder)
    assert code != 0 and any("live Vision output" in line for line in failed(output)), output


def test_c_t2_fails_on_a_short_recording(tmp_path):
    folder = copy_fixture("C-T2", tmp_path)
    write_lines(folder, read_lines(folder)[:900])  # about 30 s
    code, output = run("C-T2", folder)
    assert code != 0 and any("at least 60 s long" in line for line in failed(output)), output


def test_c_t2_fails_without_ball_lines(tmp_path):
    folder = copy_fixture("C-T2", tmp_path)
    write_lines(folder, read_lines(folder)[:1])  # the header only
    code, output = run("C-T2", folder)
    assert code != 0, output


def test_c_t2_reads_only_the_ball_lines(tmp_path):
    folder = copy_fixture("C-T2", tmp_path)
    lines = read_lines(folder)
    other = {"t_recv_s": lines[1]["t_recv_s"], "topic": "vision/status", "msg": {"frame_age_ms": 99.0}}
    write_lines(folder, [lines[0], other, *lines[1:]])
    assert run("C-T2", folder)[0] == 0


# ------------------------------------------------------------ C-T9
def test_c_t9_fails_on_one_hand_present(tmp_path):
    folder = copy_fixture("C-T9", tmp_path)
    lines = read_lines(folder)
    lines[121]["msg"].update(state="hand_present", reason="hand")
    write_lines(folder, lines)
    code, output = run("C-T9", folder)
    assert code != 0 and any("no hand_present" in line and "120.0 s" in line for line in failed(output)), output


def test_c_t9_does_not_count_occluded_as_hand_present(tmp_path):
    folder = copy_fixture("C-T9", tmp_path)
    lines = read_lines(folder)
    lines[121]["msg"].update(state="occluded", reason="markers_hidden")
    write_lines(folder, lines)
    code, output = run("C-T9", folder)
    assert code == 0 and "occluded/markers_hidden 1" in output, output


def test_c_t9_fails_on_a_gap_in_the_edit_state(tmp_path):
    folder = copy_fixture("C-T9", tmp_path)
    lines = read_lines(folder)
    write_lines(folder, lines[:100] + lines[104:])  # 4 lines left out: 5 s from one line to the next
    code, output = run("C-T9", folder)
    assert code != 0 and any("the whole time" in line and "5.0 s" in line for line in failed(output)), output


def test_c_t9_counts_a_gap_at_the_end_of_the_recording(tmp_path):
    folder = copy_fixture("C-T9", tmp_path)
    lines = read_lines(folder)
    last = lines[-1]
    other = {"t_recv_s": last["t_recv_s"] + 5.0, "topic": "vision/status", "msg": {}}
    write_lines(folder, [*lines, other])
    code, output = run("C-T9", folder)
    assert code != 0 and any("the whole time" in line for line in failed(output)), output


def test_c_t9_fails_on_a_recording_shorter_than_5_min(tmp_path):
    folder = copy_fixture("C-T9", tmp_path)
    write_lines(folder, read_lines(folder)[:250])
    code, output = run("C-T9", folder)
    assert code != 0 and any("at least 300 s long" in line for line in failed(output)), output


def test_c_t9_fails_without_edit_state_lines(tmp_path):
    folder = copy_fixture("C-T9", tmp_path)
    lines = read_lines(folder)
    status = [{"t_recv_s": line["t_recv_s"], "topic": "vision/status", "msg": {}} for line in lines[1:]]
    write_lines(folder, [lines[0], *status])
    code, output = run("C-T9", folder)
    assert code != 0 and any("no hand_present" in line for line in failed(output)), output
