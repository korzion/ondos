"""Writes the golden file of the A-T3 checks: made-up platform states and what run_test.py's checks say about them.

    python tilting-platform/cpp/tests/comparison/make_target_checks_golden.py     (from the repository root)

Goes away with run_test.py (#293). See ../golden/target_checks/README.md.
"""
import json
import sys
from pathlib import Path

MODULE_DIR = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(MODULE_DIR))

import run_test  # noqa: E402
from shared import topics as T  # noqa: E402

GOLDEN_FILE = Path(__file__).resolve().parents[1] / "golden" / "target_checks" / "python_target_checks_golden.json"
MAX_TILT_DEG, TOLERANCE_DEG = 12.0, 0.05
AI, SIMPLE = T.AI_TARGET_TILT, T.CONTROL_TARGET_TILT
LEVEL = ["none", 0.0, 0.0]

# (name, topic, target, states as [source, applied x, applied y])
CASES = [
    ("follows the ai target", AI, [5.0, -3.0], [LEVEL, ["ai", 2.5, -1.5], ["ai", 5.0, -3.0]]),
    ("follows the simple target", SIMPLE, [-4.0, 2.5], [LEVEL, ["simple", -4.0, 2.5]]),
    ("clamped", AI, [20.0, -18.0], [["ai", 12.0, -12.0]]),
    ("within the tolerance", AI, [5.0, -3.0], [["ai", 5.04, -3.04]]),
    ("x off", AI, [5.0, -3.0], [["ai", 5.06, -3.0]]),
    ("y off", AI, [5.0, -3.0], [["ai", 5.0, -2.9]]),
    ("another source", AI, [5.0, -3.0], [["simple", 5.0, -3.0]]),
    ("beyond the limit on the way", AI, [20.0, 0.0], [["ai", 12.5, 0.0], ["ai", 0.0, -13.0], ["ai", 12.0, 0.0]]),
    ("stops following", AI, [5.0, 5.0], [["ai", 5.0, 5.0], LEVEL]),
    ("no state", AI, [5.0, 5.0], []),
    ("never moves", AI, [5.0, 5.0], [LEVEL, LEVEL, LEVEL]),
    ("moves without a source", AI, [5.0, 5.0], [LEVEL, ["none", 0.0, -0.06], LEVEL]),
    ("a source without a move", AI, [5.0, 5.0], [LEVEL, ["glove", 0.0, 0.0]]),
    ("a small tilt within the tolerance", AI, [5.0, 5.0], [["none", 0.04, -0.04]]),
    ("level target", AI, [0.0, 0.0], [["ai", 0.0, 0.0]]),
]


class Results:
    """Takes the place of the TestContext."""

    def __init__(self):
        self.checks = []

    def check(self, name, ok, detail=""):
        self.checks.append({"name": name, "ok": bool(ok), "detail": detail})


def run_case(name, topic, target, states):
    """Both checks on every case, whatever it is made for."""
    results = Results()
    case = {"name": name, "topic": topic, "target": target}
    messages = [{"source": source, "applied_tilt_x_deg": x, "applied_tilt_y_deg": y} for source, x, y in states]
    run_test.check_applied(results, case, messages, MAX_TILT_DEG, TOLERANCE_DEG)
    run_test.check_rejected(results, case, messages, TOLERANCE_DEG)
    return {**case, "states": states, "applied": results.checks[0], "rejected": results.checks[1]}


def main():
    golden = {"max_tilt_deg": MAX_TILT_DEG, "tolerance_deg": TOLERANCE_DEG, "cases": [run_case(*case) for case in CASES]}
    GOLDEN_FILE.write_text(json.dumps(golden, indent=1) + "\n", encoding="utf-8", newline="\n")
    print(f"{len(CASES)} cases written to {GOLDEN_FILE}")


if __name__ == "__main__":
    main()
