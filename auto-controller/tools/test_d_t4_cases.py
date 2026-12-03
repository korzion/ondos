"""Tests of the D-T4 case table (auto-controller/tools/d_t4_cases.py).

TEST PLAN (a small input folder written by the test; no broker)
1. Load     the cases come in the order of the README list, with its text; the expected topic follows the mode in
            expected.json; a blocked case has its expected ai/status; a sample not in the README comes last.
2. Verdict  a command on the expected topic is OK, on the other topic FAIL; a blocked case is OK only without a
            command and with the expected ai/status among those seen around it (the rule of D-T4); without a model
            an AI case is OK with no_model.
"""
import json
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parents[1]))  # repo root, for `import shared`

import d_t4_cases as d  # noqa: E402

README = """# D-T4
- `input.jsonl`: cases
  1. `ball_seq=105` (`t=3.30s`): `e_stop` + `simple` -> **blocked** (`e_stop`)
  2. `ball_seq=101` (`t=1.70s`, with `1190` keepalive): `playing` + `ai`, all inputs fresh -> **allowed**
"""
EXPECTED = {"max_tilt_deg": 10.0,
            "expected_commands": [{"ball_seq": 101, "mode": "ai", "maze_id": "demo"}],
            "blocked_ball_seqs": [105, 1190],
            "expected_statuses": ["e_stop"],
            "expected_case_statuses": [{"ball_seq": 105, "mode": "simple", "status": "e_stop"},
                                       {"ball_seq": 101, "mode": "ai", "status": "active"}]}


def write_folder(folder: Path) -> Path:
    (folder / "README.md").write_text(README, encoding="utf-8")
    (folder / "expected.json").write_text(json.dumps(EXPECTED), encoding="utf-8")
    return folder


# ---------------------------------------------------------------- 1. Load
def test_cases_follow_the_readme_with_the_expected_outcome(tmp_path: Path):
    cases = d.load_cases(write_folder(tmp_path))

    assert [(c.number, c.seq) for c in cases] == [(1, 105), (2, 101), (3, 1190)]
    assert cases[0].description == "e_stop + simple"
    assert (cases[0].expected_topic, cases[0].expected_status) == (None, "e_stop")
    assert cases[0].expected_text() == "no command (e_stop)"
    assert cases[1].description == "playing + ai, all inputs fresh"
    assert cases[1].expected_topic == "ai/target_tilt"  # mode ai
    assert cases[1].expected_text().startswith("command on ai/target_tilt")
    assert cases[2].description == d.NOT_IN_README and cases[2].expected_text() == "no command"


# ---------------------------------------------------------------- 2. Verdict
def test_the_verdict_of_a_case(tmp_path: Path):
    blocked, allowed, extra = d.load_cases(write_folder(tmp_path))

    assert d.is_ok(allowed, "ai/target_tilt", ())
    assert not d.is_ok(allowed, "control/target_tilt", ())
    assert not d.is_ok(allowed, None, ("active",))
    assert d.is_ok(blocked, None, ("idle", "e_stop"))  # any ai/status of the window, as D-T4 judges
    assert not d.is_ok(blocked, None, ("idle",))
    assert not d.is_ok(blocked, "control/target_tilt", ("e_stop",))
    assert d.is_ok(extra, None, ())  # no status named: no command is enough
    assert d.got_text(None, "ai/status e_stop") == "no command (e_stop)"


def test_without_a_model_an_ai_case_is_ok_with_no_model(tmp_path: Path):
    _blocked, allowed, _extra = d.load_cases(write_folder(tmp_path))

    # run_test.py D-T4 expects no_model instead of active for the AI cases when no model is loaded
    assert d.is_ok(allowed, None, ("idle", "no_model"))
    assert allowed.expected_text() == "command on ai/target_tilt, or no_model"
