"""Shared rules (#266): shared/interfaces/variables.json and commands.json and what gen_rules.py makes of them.

The tables in the modules stay until #280 moves them to the shared rules. Until then the tests at the end check that
both say the same.
"""
import ast
import copy
import json
import re
import runpy
import sys
from pathlib import Path

import pytest

from shared import rules
from shared import topics as T
from vision.command_rules import VISION_COMMAND_STATES

ROOT = Path(__file__).resolve().parents[2]
INTERFACES = ROOT / "shared/interfaces"
sys.path.insert(0, str(INTERFACES))
import gen_rules  # noqa: E402

VARIABLES = json.loads((INTERFACES / "variables.json").read_text(encoding="utf-8"))["keys"]
COMMANDS = json.loads((INTERFACES / "commands.json").read_text(encoding="utf-8"))["commands"]
ENUMS = {"command": T.COMMAND_VALUES, "state": T.STATE_VALUES}
EVERY_STATE = {"setup", "ready", "playing", "paused", "finished", "e_stop"}
NUMBERS = ("default", "min", "max", "step")

# IF-07 command table, column "Allowed in".
IF07_ALLOWED_IN = {
    "start": {"ready"},
    "pause": {"playing"},
    "resume": {"paused"},
    "stop": {"playing", "paused"},
    "new_game": {"finished"},
    "set_mode": {"setup", "ready"},
    "e_stop": EVERY_STATE,
    "clear_e_stop": {"e_stop"},
    "read_maze": {"setup", "ready", "paused"},
    "calibrate_camera": {"setup", "ready"},
    "set_target": {"setup", "ready"},
    "calibrate_glove": {"setup", "ready", "paused"},
    "replay": EVERY_STATE,
    "replay_pause": EVERY_STATE,
    "replay_resume": EVERY_STATE,
    "replay_stop": EVERY_STATE,
}


def typescript_table(name: str) -> dict:
    text = (ROOT / "shared/rules.ts").read_text(encoding="utf-8")
    return json.loads(re.search(rf"export const {name}: [^=]+ = (\{{.*?\n\}});", text, re.S).group(1))


def test_commands_follow_the_if07_table():
    assert set(IF07_ALLOWED_IN) == set(T.COMMAND_VALUES)
    for cmd, allowed in IF07_ALLOWED_IN.items():
        assert {state for state in EVERY_STATE if rules.is_command_allowed(cmd, state)} == allowed, cmd


def test_every_variable_name_has_a_rule():
    assert {key: list(by_name) for key, by_name in rules.VARIABLE_RULES.items()} == T.VARIABLES


def test_typescript_has_the_same_rules():
    assert typescript_table("VARIABLE_RULES") == {key: list(r.values()) for key, r in rules.VARIABLE_RULES.items()}
    assert typescript_table("COMMAND_STATES") == {cmd: list(states) for cmd, states in rules.COMMAND_STATES.items()}


def test_the_sources_are_consistent():
    assert gen_rules.check_rules(VARIABLES, COMMANDS, ENUMS) == []


@pytest.mark.parametrize("key,index,change", [
    ("platform", 0, {"default": 16.0}),
    ("platform", 0, {"min": 15.0}),
    ("platform", 0, {"step": 0.0}),
    ("platform", 0, {"max": 15}),
    ("platform", 0, {"type": "number"}),
    ("platform", 0, {"unit": "deg"}),
    ("glove", 0, {"default": 1}),
    ("glove", 0, {"max": 1}),
])
def test_a_wrong_variable_rule_stops_the_generator(key, index, change):
    variables = copy.deepcopy(VARIABLES)
    variables[key]["variables"][index].update(change)
    assert len(gen_rules.check_rules(variables, COMMANDS, ENUMS)) == 1


@pytest.mark.parametrize("change", [{"start": ["running"]}, {"start": []}, {"start": "all"}, {"jump": ["ready"]}])
def test_a_wrong_command_rule_stops_the_generator(change):
    assert len(gen_rules.check_rules(VARIABLES, {**COMMANDS, **change}, ENUMS)) == 1


# ---- the tables that the modules still have (until #280)

def numbers(rule: dict) -> tuple:
    return tuple(rule[field] for field in NUMBERS)


def test_the_bridge_has_the_same_rules():
    table = runpy.run_path(str(ROOT / "tilting-platform/bridge/variables.py"))["VARIABLES_range"]
    shared = {**rules.VARIABLE_RULES["platform"], **rules.VARIABLE_RULES["glove"]}
    assert {n: (v["type"].__name__, v["is_live"], numbers(v)) for n, v in table.items()} \
        == {n: (r["type"], r["is_live"], numbers(r)) for n, r in shared.items()}


def test_vision_has_the_same_rules():
    table = json.loads((ROOT / "vision/config/variables.json").read_text(encoding="utf-8"))["variables"]
    assert {v["name"]: (type(v["default"]).__name__, v["is_live"], numbers(v)) for v in table} \
        == {n: (r["type"], r["is_live"], numbers(r)) for n, r in rules.VARIABLE_RULES["vision"].items()}


def test_vision_accepts_its_commands_in_the_same_states():
    for cmd, states in VISION_COMMAND_STATES.items():
        assert states == set(rules.COMMAND_STATES[cmd]), cmd


def test_game_manager_has_the_same_rules():
    text = (ROOT / "control-station/game-manager/game_variables.ts").read_text(encoding="utf-8")
    rows = re.findall(r'\{ name: "(\w+)", default: ([\d.]+), min: ([\d.]+), max: ([\d.]+), step: ([\d.]+), '
                      r"is_live: (\w+), is_integer: (\w+),", text)
    assert {name: ("int" if is_integer == "true" else "float", is_live == "true", tuple(map(float, values)))
            for name, *values, is_live, is_integer in rows} \
        == {n: (r["type"], r["is_live"], numbers(r)) for n, r in rules.VARIABLE_RULES["game"].items()}


def test_auto_controller_has_the_same_rules():
    """Read from the source text: importing the app needs the AI packages."""
    tree = ast.parse((ROOT / "auto-controller/auto_controller_app.py").read_text(encoding="utf-8"))
    tables = {node.target.id: node.value for node in tree.body
              if isinstance(node, ast.AnnAssign) and isinstance(node.target, ast.Name)}
    for key in ("ai", "pid"):
        bounds = ast.literal_eval(tables[f"{key.upper()}_NUMERIC_BOUNDS"])
        settings = tables[f"DEFAULT_{key.upper()}_SETTINGS"]
        defaults = {name.value: value.value for name, value in zip(settings.keys, settings.values)
                    if isinstance(value, ast.Constant)}
        assert {name: (defaults[name], low, high, step) for name, (low, high, step, _) in bounds.items()} \
            == {n: numbers(r) for n, r in rules.VARIABLE_RULES[key].items() if r["type"] == "float"}


def test_the_firmware_has_the_same_limits():
    text = (ROOT / "tilting-platform/firmware/src/PlatformController.h").read_text(encoding="utf-8")
    values = {name: float(value) for name, value in re.findall(r"(\w+) = (\d+\.\d+)f;", text)}
    tilt, speed = (rules.VARIABLE_RULES["platform"][n] for n in ("max_tilt_deg", "max_tilt_speed_deg_s"))
    assert (values["max_tilt_deg"], values["HW_MAX_TILT_DEG"]) == (tilt["default"], tilt["max"])
    assert (values["max_tilt_speed_deg_s"], values["MIN_TILT_SPEED_DEG_S"], values["HW_MAX_TILT_SPEED_DEG_S"]) \
        == (speed["default"], speed["min"], speed["max"])
