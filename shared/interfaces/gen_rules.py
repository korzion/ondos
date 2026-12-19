"""Shared rules (PORTING.md, bus fix 5), used by gen.py.

Sources: variables.json (type, default, range, step and live flag of every variable) and commands.json (the game
states in which each cs/command is accepted). Generated:
  shared/rules.py, shared/rules.ts            the rules as data
  shared/cpp/src/generated/rules.cpp          the tables behind ondos/variable_rules.h and ondos/command_rules.h
  shared/firmware/include/ondos_rules.h       defaults and limits of the variables in the Settings packet (IF-02)
"""
from __future__ import annotations

import json
import pprint

from gen_cpp import camel, cpp_string

ANY_STATE = "any"
RULE_FIELDS = {"name", "type", "default", "min", "max", "step", "is_live", "description"}
PYTHON_TYPES = {"float": float, "int": int, "bool": bool, "string": str}
NUMBER_TYPES = ("float", "int")
FIRMWARE_KEYS = ("platform", "glove")
FIRMWARE_TYPES = {"float": "float", "int": "int", "bool": "bool"}


def check_rules(variables: dict, commands: dict, enums: dict) -> list[str]:
    """Problems in variables.json and commands.json; an empty list when both are consistent."""
    errors = [f"variables.json {key}: {error}" for key, info in variables.items()
              for rule in info["variables"] for error in _check_variable(rule)]
    if set(commands) != set(enums["command"]):
        errors.append("commands.json differs from the command enum")
    for cmd, states in commands.items():
        if states != ANY_STATE and not (isinstance(states, list) and states and set(states) <= set(enums["state"])):
            errors.append(f"commands.json {cmd}: needs \"{ANY_STATE}\" or a list of game states, got {states}")
    return errors


def _check_variable(rule: dict) -> list[str]:
    name = rule.get("name")
    if set(rule) != RULE_FIELDS:
        return [f"{name}: the fields must be {sorted(RULE_FIELDS)}"]
    wanted = PYTHON_TYPES.get(rule["type"])
    if wanted is None:
        return [f"{name}: unknown type {rule['type']}"]
    limits = [rule["min"], rule["max"], rule["step"]]
    if rule["type"] not in NUMBER_TYPES:
        is_ok = type(rule["default"]) is wanted and limits == [None, None, None]
        return [] if is_ok else [f"{name}: needs a {rule['type']} default and null for min, max and step"]
    if any(type(number) is not wanted for number in [rule["default"], *limits]):
        return [f"{name}: default, min, max and step must be written as {rule['type']}"]
    if not (rule["min"] <= rule["default"] <= rule["max"] and rule["min"] < rule["max"] and rule["step"] > 0):
        return [f"{name}: needs min <= default <= max, min < max and step > 0"]
    return []


def command_states(src: dict) -> dict[str, list[str]]:
    """The accepted states per command, with "any" written out."""
    every_state = list(src["enums"]["state"])
    return {cmd: every_state if states == ANY_STATE else states for cmd, states in src["commands"].items()}


def variable_rules(src: dict) -> dict[str, list[dict]]:
    return {key: info["variables"] for key, info in src["variables"].items()}


def gen_rules_py(src: dict) -> str:
    states = {cmd: tuple(s) for cmd, s in command_states(src).items()}
    by_name = {key: {rule["name"]: rule for rule in rules} for key, rules in variable_rules(src).items()}
    return "\n".join([
        f'"""{src["header"]}\n\nShared rules: type, default, range and live flag of every variable (variables.json) and the game',
        'states in which each cs/command is accepted (commands.json)."""', "",
        "from __future__ import annotations", "",
        "# configuration key -> variable name -> rule; min, max and step are None for bool and string",
        "VARIABLE_RULES = " + pprint.pformat(by_name, sort_dicts=False, width=118), "",
        "COMMAND_STATES = " + pprint.pformat(states, sort_dicts=False, width=118), "", "",
        "def is_command_allowed(cmd: str, state: str) -> bool:",
        '    """Whether cs/command `cmd` is accepted in game state `state` (IF-07)."""',
        "    return state in COMMAND_STATES[cmd]", ""])


def gen_rules_ts(src: dict) -> str:
    return "\n".join([
        f"// {src['header']}",
        "// Shared rules: type, default, range and live flag of every variable (variables.json) and the game states in",
        "// which each cs/command is accepted (commands.json).", "",
        'import type { Command, ConfigKey, State } from "./topics";', "",
        "/** min, max and step are null for bool and string. */",
        "export interface VariableRule {", "  name: string;", '  type: "float" | "int" | "bool" | "string";',
        "  default: number | boolean | string;", "  min: number | null;", "  max: number | null;",
        "  step: number | null;", "  is_live: boolean;", "  description: string;", "}", "",
        "export const VARIABLE_RULES: Record<ConfigKey, readonly VariableRule[]> = "
        + json.dumps(variable_rules(src), indent=2, ensure_ascii=False) + ";", "",
        "export const COMMAND_STATES: Record<Command, readonly State[]> = "
        + json.dumps(command_states(src), indent=2) + ";", "",
        "/** Whether cs/command `cmd` is accepted in game state `state` (IF-07). */",
        "export function isCommandAllowed(cmd: Command, state: State): boolean {",
        "  return COMMAND_STATES[cmd].includes(state);", "}", ""])


def cpp_value(value) -> str:
    """A default as the alternative of VariableValue with the same type."""
    if isinstance(value, bool):
        return "true" if value else "false"
    if isinstance(value, int):
        return f"std::int64_t{{{value}}}"
    return cpp_string(value) + "sv" if isinstance(value, str) else repr(value)


def cpp_rule(rule: dict) -> str:
    limits = ", ".join(repr(float(rule[field] or 0)) for field in ("min", "max", "step"))
    return (f"        {{{cpp_string(rule['name'])}, VariableType::k{camel(rule['type'])}, "
            f"{cpp_value(rule['default'])}, {limits}, {cpp_value(rule['is_live'])},\n"
            f"         {cpp_string(rule['description'])}}},")


def gen_rules_cpp(src: dict) -> str:
    out = [f"// {src['header']}", "#include <cstdint>", "#include <stdexcept>", "#include <string>",
           "#include <string_view>", "#include <vector>", "", '#include "ondos/command_rules.h"',
           '#include "ondos/variable_rules.h"', "", "namespace ondos {", "",
           "using namespace std::string_view_literals;", "",
           "const std::vector<VariableRule>& variable_rules(std::string_view key) {"]
    for key, rules in variable_rules(src).items():
        out += [f"  if (key == {cpp_string(key)}) {{", "    static const std::vector<VariableRule> rules = {",
                *[cpp_rule(rule) for rule in rules], "    };", "    return rules;", "  }"]
    out += ["  throw std::invalid_argument(\"unknown key '\" + std::string(key) + \"'\");", "}", "",
            "bool is_command_allowed(msg::Command cmd, msg::State state) {", "  switch (cmd) {"]
    for cmd, states in src["commands"].items():
        allowed = "true" if states == ANY_STATE else " || ".join(f"state == msg::State::k{camel(s)}" for s in states)
        out += [f"    case msg::Command::k{camel(cmd)}:", f"      return {allowed};"]
    out += ["  }", "  return false;", "}", "", "}  // namespace ondos", ""]
    return "\n".join(out)


def gen_rules_h(src: dict) -> str:
    out = [f"// {src['header']}",
           "// Defaults and limits of the variables in the Settings packet (IF-02), from variables.json.",
           "#pragma once", "", "namespace ondos {", "namespace rules {", ""]
    for key in FIRMWARE_KEYS:
        for rule in variable_rules(src)[key]:
            name, cpp_type = rule["name"].upper(), FIRMWARE_TYPES[rule["type"]]
            suffix = "f" if rule["type"] == "float" else ""
            for field in ("default", "min", "max"):
                if rule[field] is not None:
                    value = cpp_value(rule[field]) if rule["type"] == "bool" else f"{rule[field]}{suffix}"
                    out.append(f"constexpr {cpp_type} {name}_{field.upper()} = {value};")
    return "\n".join(out + ["", "}  // namespace rules", "}  // namespace ondos", ""])


def outputs(src: dict, root) -> dict:
    """Generated files and their generator functions, for gen.py's OUTPUTS."""
    shared = root / "shared"
    return {
        shared / "rules.py": lambda: gen_rules_py(src),
        shared / "rules.ts": lambda: gen_rules_ts(src),
        shared / "cpp" / "src" / "generated" / "rules.cpp": lambda: gen_rules_cpp(src),
        shared / "firmware" / "include" / "ondos_rules.h": lambda: gen_rules_h(src),
    }
