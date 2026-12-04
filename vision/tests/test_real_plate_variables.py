"""The variables file for the printed plate (vision/fixtures/real-plate/): a typo must show up here, not in the demo."""
from pathlib import Path

from shared import topics as T
from shared.interfaces import validate
from shared.tools.replay.replay import load_fixture
from vision.tests.message_helpers import with_envelope
from vision.vision_variables import CONFIG_KEY, VisionVariables

VARIABLES_FILE = Path(__file__).resolve().parents[1] / "fixtures" / "real-plate" / "variables.jsonl"
CS_APP_WRITER = "cs_app"  # the writer of cs/variables/<key> (topics.json); the replay tool stands in for it
# Written out from the measurements in vision/README.md, not taken from the file.
EXPECTED_VALUES = {"exit_s_min": 30, "edit_detection_enabled": False}


def test_real_plate_variables_file_is_one_valid_message_for_vision():
    lines = load_fixture(VARIABLES_FILE)

    assert len(lines) == 1
    line = lines[0]
    assert line["topic"] == T.cs_variables(CONFIG_KEY)
    assert line["msg"] == EXPECTED_VALUES
    validate(line["topic"], with_envelope(line["topic"], line["msg"], writer=CS_APP_WRITER))


def test_vision_takes_every_value_of_the_real_plate_variables_file():
    variables = VisionVariables.load()
    message = load_fixture(VARIABLES_FILE)[0]["msg"]

    assert sorted(variables.apply(message)) == sorted(EXPECTED_VALUES)
    assert {name: variables.get(name) for name in EXPECTED_VALUES} == EXPECTED_VALUES
