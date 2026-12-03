"""The cases of a D-T4 input as a table for the command view: what each case tries, what is expected, what came.

The expected outcome of every case comes from the expected.json of the input folder, the file the test itself
checks against; the short text of a case comes from the numbered case list in the README of that folder, when it is
there. A case is judged by the rule of run_test.py D-T4: a command on the expected topic, or, for a blocked case,
no command and the expected ai/status among those from CASE_PRE_WINDOW_S before to CASE_POST_WINDOW_S after the later
of the ball sample and its route. Without a loaded model the test expects no_model for the AI cases, so an AI case is
also OK with no command and no_model. The table only shows: the PASS and FAIL lines of run_test.py D-T4 are the test.
"""
from __future__ import annotations

import json
import re
from dataclasses import dataclass
from pathlib import Path

from shared import topics as T

COMMAND_TOPIC_OF_MODE = {"ai": T.AI_TARGET_TILT, "simple": T.CONTROL_TARGET_TILT}  # D.5: the mode picks the topic
# "  9. `ball_seq=105` (`t=3.30s`): `e_stop` + `simple` -> **blocked** (`e_stop`)"
README_CASE = re.compile(r"^\s*\d+\.\s+`ball_seq=(\d+)`\s+\([^)]*\):\s+(.*?)\s+->")
DESCRIPTION_CHARS = 58
# The window of ai/status messages that D-T4 looks at for a case (_D_T4_CASE_PRE_WINDOW_S and
# _D_T4_CASE_POST_WINDOW_S in auto-controller/run_test.py); the same values, so the table and the test agree.
CASE_PRE_WINDOW_S = 0.04
CASE_POST_WINDOW_S = 0.25
NO_MODEL = "no_model"  # the ai/status of an AI case when no model is loaded
NOT_IN_README = "(an extra ball sample of the input, not in the README case list)"


@dataclass(frozen=True)
class Case:
    number: int
    seq: int
    description: str
    expected_topic: str | None  # None: no command may come
    expected_status: str | None  # the ai/status of a blocked case, when expected.json names one

    def expected_text(self) -> str:
        if self.expected_topic == T.AI_TARGET_TILT:
            return f"command on {self.expected_topic}, or {NO_MODEL}"
        if self.expected_topic is not None:
            return f"command on {self.expected_topic}"
        return "no command" + (f" ({self.expected_status})" if self.expected_status else "")


def load_cases(folder: Path) -> list[Case]:
    """The cases of expected.json in the order of the README list (the order they are played), else of the file."""
    expected = json.loads((folder / "expected.json").read_text(encoding="utf-8"))
    topics = {item["ball_seq"]: COMMAND_TOPIC_OF_MODE[item["mode"]] for item in expected["expected_commands"]}
    statuses = {item["ball_seq"]: item["status"] for item in expected["expected_case_statuses"]}
    descriptions = _readme_descriptions(folder / "README.md")
    seqs = [seq for seq in descriptions if seq in topics or seq in expected["blocked_ball_seqs"]]
    seqs += [seq for seq in [*topics, *expected["blocked_ball_seqs"]] if seq not in seqs]
    return [Case(number, seq, descriptions.get(seq, NOT_IN_README), topics.get(seq),
                 None if seq in topics else statuses.get(seq)) for number, seq in enumerate(seqs, start=1)]


def _readme_descriptions(readme: Path) -> dict[int, str]:
    if not readme.exists():
        return {}
    descriptions = {}
    for line in readme.read_text(encoding="utf-8").splitlines():
        match = README_CASE.match(line)
        if match:
            text = match.group(2).replace("`", "")
            descriptions[int(match.group(1))] = text if len(text) <= DESCRIPTION_CHARS else \
                text[:DESCRIPTION_CHARS - 3] + "..."
    return descriptions


def got_text(command_topic: str | None, reason: str | None) -> str:
    if command_topic is not None:
        return f"command on {command_topic}"
    return "no command" + (f" ({reason.removeprefix('ai/status ')})" if reason else "")


def is_ok(case: Case, command_topic: str | None, statuses_seen: tuple[str, ...]) -> bool:
    """Whether what came for the case is what expected.json expects, by the rule of D-T4."""
    if case.expected_topic is not None:
        if command_topic == case.expected_topic:
            return True
        return case.expected_topic == T.AI_TARGET_TILT and command_topic is None and NO_MODEL in statuses_seen
    if command_topic is not None:
        return False
    return case.expected_status is None or case.expected_status in statuses_seen
