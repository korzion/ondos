"""The command files of the Dec 4 demo (vision/fixtures/demo/, #230): a typo must show up here, not in the demo."""
from pathlib import Path

import pytest

from shared import topics as T
from shared.interfaces import validate
from shared.tools.replay.replay import load_fixture
from vision.command_rules import is_vision_command
from vision.tests.message_helpers import with_envelope

DEMO_DIR = Path(__file__).resolve().parents[1] / "fixtures" / "demo"
CS_APP_WRITER = "cs_app"  # the writer of cs/command (topics.json); the replay tool stands in for it

# Written out from C.9, not taken from the files: the demo needs exactly these commands.
EXPECTED_COMMAND_FILES = {
    "calibrate_camera.jsonl": "calibrate_camera",
    "read_maze.jsonl": "read_maze",
}


def test_demo_folder_holds_exactly_the_expected_command_files():
    assert sorted(path.name for path in DEMO_DIR.glob("*.jsonl")) == sorted(EXPECTED_COMMAND_FILES)


@pytest.mark.parametrize("file_name, cmd", EXPECTED_COMMAND_FILES.items())
def test_demo_file_is_one_valid_command_that_vision_acts_on(file_name, cmd):
    lines = load_fixture(DEMO_DIR / file_name)

    assert len(lines) == 1
    line = lines[0]
    assert line["topic"] == T.CS_COMMAND
    assert line["msg"]["cmd"] == cmd
    assert is_vision_command(line["msg"]["cmd"])
    validate(T.CS_COMMAND, with_envelope(T.CS_COMMAND, line["msg"], writer=CS_APP_WRITER))
