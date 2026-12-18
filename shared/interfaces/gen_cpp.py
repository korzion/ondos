"""C++ output of gen.py (#258, PORTING.md section 5): topic constants, enums, message structs with
parse_message / message_fields, and the checks of the IF-07 Checks rule.

Called by gen.py with the loaded sources; never run on its own. A schema feature this file does not know
stops the generator with a message: add it here instead of hand-writing C++.

Checks (same verdict as the Python and TypeScript schema checks, so mixed systems agree):
- missing field, wrong type, null in a non-null field, unknown field, value outside its set (enum, numeric set,
  pattern, variable name), too many array items, unsupported version: the message is rejected;
- a number outside its range: rejected, except on the topics of CLAMP_TOPICS (receivers of cs/command and
  cs/variables, IF-07 Checks rule), where it is clamped and a warning is logged. A cell is a value from a set (the
  cells of the maze), so it is rejected there too: clamping would select another cell.
"""
from __future__ import annotations

import re
from dataclasses import dataclass, field

# Receivers of these topics clamp instead of rejecting (IF-07 Checks rule).
CLAMP_TOPICS = {"cs/command", "cs/variables/{key}"}
# Structs that are a value from a set: a number outside its range is rejected on every topic, also on CLAMP_TOPICS.
NEVER_CLAMPED_STRUCTS = {"Cell"}
# Names chosen by hand where the schema has none.
STRUCT_NAMES = {"variables_spec.schema.json:variables[]": "VariableSpecEntry"}
# Topic structs whose plain name is taken by an enum of common.schema.json.
TOPIC_STRUCT_NAMES = {"ai/status": "AiStatusMessage"}
# JSON names that are C++ keywords.
CPP_FIELD_NAMES = {"default": "default_value"}
# Topic families whose messages carry variable names of variables.json: topic -> how to reach the names.
VARIABLE_NAME_CHECKS = {
    "cs/variables/{key}": "for (const auto& [name, value] : m->values) {{ check_name(name); }}",
    "{key}/variables_spec": "for (const auto& entry : m->variables) {{ check_name(entry.name); }}",
}
ENVELOPE_FIELDS = ["timestamp_s", "seq", "version", "writer"]
NO_MAX_ITEMS = "kNoMaxItems"


def fail(where: str, what: str) -> None:
    raise SystemExit(f"gen_cpp: {where}: {what}")


def camel(name: str) -> str:
    return "".join(p[:1].upper() + p[1:] for p in re.split(r"[^A-Za-z0-9]+", name) if p)


def topic_ident(topic: str) -> str:
    return camel(re.sub(r"\{[^}]*\}", "", topic))


def constant_ident(name: str) -> str:
    return "k" + camel(name.lower())


def is_family(topic: str) -> bool:
    return "{" in topic


def family_parts(topic: str) -> tuple[str, str]:
    prefix, _, rest = topic.partition("{")
    return prefix, rest.partition("}")[2]


# ------------------------------------------------------------------ type model
@dataclass
class CppType:
    kind: str  # number integer boolean string scalar enum numset point array optional struct
    cpp: str
    rng: tuple | None = None  # (minimum, maximum, is_minimum_exclusive)
    pattern: str | None = None
    values: list | None = None
    item: "CppType | None" = None
    min_items: int = 0
    max_items: int | None = None
    struct: "Struct | None" = None


@dataclass
class Field:
    json: str
    cpp: str
    type: CppType
    required: bool


@dataclass
class Struct:
    name: str
    cpp: str  # qualified C++ type
    fields: list[Field]
    is_strict: bool
    is_external: bool = False  # declared by hand (Cell)
    known: list[str] = field(default_factory=list)


class Model:
    """Turns the schemas into C++ types. Structs are collected nested-first, so they can be emitted in order."""

    def __init__(self, schemas: dict, enums: dict) -> None:
        self.schemas = schemas
        self.enums = enums
        self.structs: list[Struct] = []
        self.patterns: list[str] = []

    def deref(self, node: dict, file: str) -> tuple[dict, str, str | None]:
        ref = node.get("$ref")
        if not ref:
            return node, file, None
        target_file, _, fragment = ref.partition("#")
        target_file = target_file or file
        target = self.schemas[target_file]
        name = None
        for part in [p for p in fragment.split("/") if p]:
            target = target[part]
            name = part
        return target, target_file, name

    def classify(self, node: dict, file: str, where: str, json_name: str) -> CppType:
        node, file, def_name = self.deref(node, file)
        if def_name == "point_mm":
            return CppType("point", "BoardPoint")
        if def_name == "cell":
            return CppType("struct", "Cell", struct=self.struct("Cell", node, file, where, external=True))
        allowed = {"type", "description", "minimum", "maximum", "exclusiveMinimum", "pattern", "items", "minItems",
                   "maxItems", "properties", "required", "additionalProperties", "enum", "anyOf"}
        unknown = set(node) - allowed
        if unknown:
            fail(where, f"unsupported keywords {sorted(unknown)}")
        if "anyOf" in node:
            alternatives = node["anyOf"]
            non_null = [a for a in alternatives if a.get("type") != "null"]
            if len(alternatives) != 2 or len(non_null) != 1:
                fail(where, "anyOf is supported only as [X, null]")
            inner = self.classify(non_null[0], file, where, json_name)
            return CppType("optional", f"std::optional<{inner.cpp}>", item=inner)
        if "enum" in node:
            values = node["enum"]
            if all(isinstance(v, str) for v in values):
                if def_name not in self.enums:
                    fail(where, "a string enum must be a $defs entry of common.schema.json")
                return CppType("enum", f"msg::{camel(def_name)}")
            if all(isinstance(v, (int, float)) and not isinstance(v, bool) for v in values):
                return CppType("numset", "double", values=values)
            fail(where, "mixed enum")
        kind = node.get("type")
        if isinstance(kind, list):
            if not set(kind) <= {"number", "boolean", "string"}:
                fail(where, f"unsupported type list {kind}")
            return CppType("scalar", "Json")
        rng = None
        if any(k in node for k in ("minimum", "maximum", "exclusiveMinimum")):
            if "minimum" in node and "exclusiveMinimum" in node:
                fail(where, "minimum and exclusiveMinimum together")
            low = node.get("minimum", node.get("exclusiveMinimum"))
            rng = (low, node.get("maximum"), "exclusiveMinimum" in node)
        if kind == "number":
            return CppType("number", "double", rng=rng)
        if kind == "integer":
            wide = json_name == "seq" or json_name.endswith("_seq")
            return CppType("integer", "std::int64_t" if wide else "int", rng=rng)
        if kind == "boolean":
            return CppType("boolean", "bool")
        if kind == "string":
            pattern = node.get("pattern")
            if pattern and not (pattern.startswith("^") and pattern.endswith("$")):
                fail(where, "a pattern must cover the whole string (^...$), see check_pattern()")
            if pattern and pattern not in self.patterns:
                self.patterns.append(pattern)
            return CppType("string", "std::string", pattern=pattern)
        if kind == "array":
            item = self.classify(node["items"], file, f"{where}[]", json_name)
            return CppType("array", f"std::vector<{item.cpp}>", item=item, min_items=node.get("minItems", 0),
                           max_items=node.get("maxItems"))
        if kind == "object":
            name = STRUCT_NAMES.get(where) or fail(where, "nested object without a name in STRUCT_NAMES")
            return CppType("struct", f"msg::{name}", struct=self.struct(name, node, file, where))
        fail(where, f"unsupported schema {node}")
        raise AssertionError

    def struct(self, name: str, node: dict, file: str, where: str, external: bool = False) -> Struct:
        for s in self.structs:
            if s.name == name:
                return s
        if node.get("additionalProperties", True) is not False:
            fail(where, "nested objects must set additionalProperties: false")
        required = set(node.get("required", []))
        fields = [self.field(n, s, required, file, f"{where}.{n}") for n, s in node["properties"].items()]
        missing = required - set(node["properties"])
        if missing:
            fail(where, f"required but not described: {sorted(missing)}")
        s = Struct(name, name if external else f"msg::{name}", fields, True, external, [f.json for f in fields])
        self.structs.append(s)
        return s

    def field(self, name: str, schema: dict, required: set, file: str, where: str) -> Field:
        t = self.classify(schema, file, where, name)
        return Field(name, CPP_FIELD_NAMES.get(name, name), t, name in required)


@dataclass
class TopicMessage:
    topic: dict
    struct: Struct
    name: str
    version: int
    conditions: list[tuple[str, str, str]]  # (field, enum value, required field)
    policy: str
    is_variables_map: bool  # cs/variables/<key>: every field the struct does not know is a variable


def build_messages(model: Model, topics: list[dict]) -> list[TopicMessage]:
    envelope = model.schemas["envelope.schema.json"]
    if list(envelope["properties"]) != ENVELOPE_FIELDS:
        fail("envelope.schema.json", f"fields changed; update ENVELOPE_FIELDS and envelope_reader(): "
                                     f"{list(envelope['properties'])}")
    messages = []
    for t in topics:
        if not t["schema"]:
            continue
        file = t["schema"]
        schema = model.schemas[file]
        where = f"{file}"
        name = TOPIC_STRUCT_NAMES.get(t["name"], topic_ident(t["name"]))
        own = {k: v for k, v in schema["properties"].items() if k != "version"}
        if schema["properties"].get("version", {}).get("const") != t["version"]:
            fail(where, "version const differs from topics.json")
        conditions = []
        for part in schema.get("allOf", []):
            if part.get("$ref") == "envelope.schema.json":
                continue
            if set(part) != {"if", "then"}:
                fail(where, f"unsupported allOf entry {part}")
            (cond_field, cond), = part["if"]["properties"].items()
            for then_field, then_schema in part["then"]["properties"].items():
                base = model.classify(own[then_field], file, where, then_field)
                narrowed = model.classify(then_schema, file, where, then_field)
                if base.kind != "optional" or base.item.cpp != narrowed.cpp:
                    fail(where, f"if/then on {then_field} must only forbid null")
                conditions.append((cond_field, cond["const"], then_field))
        policy = "Clamp" if t["name"] in CLAMP_TOPICS else "Reject"
        is_variables_map = schema.get("additionalProperties", False) is not False
        if not is_variables_map and schema.get("unevaluatedProperties") is not False:
            fail(where, "messages must set unevaluatedProperties: false")
        required = set(schema.get("required", []))
        fields = [model.field(n, s, required, file, f"{file}:{n}") for n, s in own.items()]
        struct = Struct(name, f"msg::{name}", fields, not is_variables_map, False,
                        ENVELOPE_FIELDS + [f.json for f in fields])
        messages.append(TopicMessage(t, struct, name, t["version"], conditions, policy, is_variables_map))
    return messages


# ------------------------------------------------------------------ emitting
def number_literal(value) -> str:
    return "std::nullopt" if value is None else repr(float(value))


def cpp_string(text: str) -> str:
    return '"' + text.replace("\\", "\\\\").replace('"', '\\"') + '"'


class ReadEmitter:
    """C++ statements that read one value with its checks into an lvalue."""

    def __init__(self, model: Model) -> None:
        self.model = model
        self.counter = 0

    def next_id(self) -> int:
        self.counter += 1
        return self.counter

    def read(self, t: CppType, src: str, dst: str, path: str, ind: str) -> list[str]:
        k = t.kind
        if k in ("number", "integer"):
            after = [f"check_range(c, {path}, {dst}, Range{{{number_literal(t.rng[0])}, "
                     f"{number_literal(t.rng[1])}, {str(t.rng[2]).lower()}}});"] if t.rng else []
            return self.guarded(f"read_value(c, {src}, {path}, {dst})", after, ind)
        if k == "string":
            after = [f"check_pattern(c, {path}, {dst}, kPattern{self.model.patterns.index(t.pattern)});"] \
                if t.pattern else []
            return self.guarded(f"read_value(c, {src}, {path}, {dst})", after, ind)
        if k == "numset":
            values = ", ".join(number_literal(v) for v in t.values)
            after = [f"check_in_set(c, {path}, {dst}, std::array<double, {len(t.values)}>{{{values}}});"]
            return self.guarded(f"read_value(c, {src}, {path}, {dst})", after, ind)
        if k in ("boolean", "enum"):
            return [f"{ind}read_value(c, {src}, {path}, {dst});"]
        if k == "scalar":
            return [f"{ind}read_scalar(c, {src}, {path}, {dst});"]
        if k == "point":
            return [f"{ind}if (expect_array(c, {src}, {path}, 2, 2)) {{",
                    f"{ind}  read_value(c, {src}[std::size_t{{0}}], {path}.index(0), {dst}.x_mm);",
                    f"{ind}  read_value(c, {src}[std::size_t{{1}}], {path}.index(1), {dst}.y_mm);",
                    f"{ind}}}"]
        if k == "optional":
            return ([f"{ind}if (!{src}.is_null()) {{", f"{ind}  {dst}.emplace();"]
                    + self.read(t.item, src, f"(*{dst})", path, ind + "  ") + [f"{ind}}}"])
        if k == "array":
            n = self.next_id()
            max_items = NO_MAX_ITEMS if t.max_items is None else str(t.max_items)
            return ([f"{ind}if (expect_array(c, {src}, {path}, {t.min_items}, {max_items})) {{",
                     f"{ind}  {dst}.resize({src}.size());",
                     f"{ind}  for (std::size_t i{n} = 0; i{n} < {src}.size(); ++i{n}) {{",
                     f"{ind}    const Path p{n} = {path}.index(i{n});"]
                    + self.read(t.item, f"{src}[i{n}]", f"{dst}[i{n}]", f"p{n}", ind + "    ")
                    + [f"{ind}  }}", f"{ind}}}"])
        if k == "struct":
            return [f"{ind}read_{t.struct.name}(c, {src}, {path}, {dst});"]
        fail(k, "no reader")
        raise AssertionError

    @staticmethod
    def guarded(condition: str, after: list[str], ind: str) -> list[str]:
        if not after:
            return [f"{ind}{condition};"]
        return [f"{ind}if ({condition}) {{"] + [f"{ind}  {a}" for a in after] + [f"{ind}}}"]

    def fields(self, fields: list[Field], obj: str, out: str, ind: str) -> list[str]:
        lines = []
        for f in fields:
            getter = (f'required_field(c, {obj}, path, "{f.json}")' if f.required
                      else f'optional_field({obj}, "{f.json}")')
            lines += [f"{ind}if (const Json* f = {getter}) {{", f'{ind}  const Path p = path.field("{f.json}");']
            lines += self.read(f.type, "(*f)", f"{out}.{f.cpp}", "p", ind + "  ")
            lines.append(f"{ind}}}")
        return lines


def default_value(t: CppType, enums: dict) -> str:
    if t.kind == "number":
        return " = 0.0"
    if t.kind == "integer":
        return " = 0"
    if t.kind == "boolean":
        return " = false"
    if t.kind == "enum":
        name = t.cpp.removeprefix("msg::")
        return f" = {name}::k{camel(enums[snake_of(name, enums)][0])}"
    if t.kind == "numset":
        return f" = {number_literal(t.values[0])}"
    return ""


def snake_of(cpp_name: str, enums: dict) -> str:
    return next(n for n in enums if camel(n) == cpp_name)


def string_enums(enums: dict) -> dict:
    return {n: v for n, v in enums.items() if all(isinstance(x, str) for x in v)}


def struct_fields(s: Struct, enums: dict) -> list[str]:
    return [f"  {f.type.cpp.replace('msg::', '')} {f.cpp}{default_value(f.type, enums)};" for f in s.fields]


def struct_definition(s: Struct, enums: dict, comment: str) -> list[str]:
    return [f"// {comment}", f"struct {s.name} {{"] + struct_fields(s, enums) + ["};", ""]


def variables_map_definition(s: Struct, enums: dict, comment: str) -> list[str]:
    return ([f"// {comment}", f"struct {s.name} {{"] + struct_fields(s, enums)
            + ["  // The changed variables, by name; names are checked against variables.json for the key in the topic.",
               "  std::map<std::string, Json> values;", "};", ""])


def topic_comment(t: dict) -> str:
    retained = "retained" if t["retained"] else "not retained"
    return f"{t['name']} ({t['interface']}): writer {t['writer']}, {retained}, QoS {t['qos']}, version {t['version']}"


def gen_topics_h(src: dict) -> str:
    out = [f"// {src['header']}", "// Topic names (topics.json), fixed constants (constants.json) and configuration keys",
           "// (variables.json). Nobody types a topic string by hand (CONTRIBUTING rule 6).", "#pragma once", "",
           "#include <string>", "#include <string_view>", "#include <vector>", "", "namespace ondos::topics {", ""]
    for t in src["topics"]:
        if not is_family(t["name"]):
            out.append(f"inline constexpr std::string_view k{topic_ident(t['name'])} = {cpp_string(t['name'])};")
    out += ["", "// Topic families: subscription patterns and concrete names. The functions throw std::invalid_argument",
            "// for an unknown configuration key or program id."]
    for t in src["topics"]:
        if is_family(t["name"]):
            prefix, suffix = family_parts(t["name"])
            arg = re.search(r"\{([^}]*)\}", t["name"]).group(1)
            fn = re.sub(r"[^a-z0-9]+", "_", (prefix + suffix).lower()).strip("_")
            out.append(f"inline constexpr std::string_view k{topic_ident(t['name'])}All = "
                       f"{cpp_string(prefix + '+' + suffix)};")
            out.append(f"std::string {fn}(std::string_view {arg});")
    out += ["", "}  // namespace ondos::topics", "", "namespace ondos::constants {", ""]
    for name, value in src["constants"].items():
        if isinstance(value, bool) or not isinstance(value, (int, float, str)):
            fail("constants.json", f"unsupported constant {name}")
        if isinstance(value, str):
            out.append(f"inline constexpr std::string_view {constant_ident(name)} = {cpp_string(value)};")
        else:
            out.append(f"inline constexpr {'int' if isinstance(value, int) else 'double'} "
                       f"{constant_ident(name)} = {value};")
    out += ["", "}  // namespace ondos::constants", "", "namespace ondos {", "",
            "// Configuration keys and variable names (variables.json, IF-03).",
            "bool is_config_key(std::string_view key);",
            "// Program id of the owner of a key; empty for an unknown key.",
            "std::string_view config_key_owner(std::string_view key);",
            "bool is_variable_name(std::string_view key, std::string_view name);",
            "// Empty for an unknown key.",
            "std::vector<std::string_view> variable_names(std::string_view key);", "",
            "}  // namespace ondos", ""]
    return "\n".join(out)


def concrete_topics(src: dict) -> list[tuple[str, dict, str]]:
    """Every concrete topic: (name, topics.json entry, writer). Families are expanded over their keys."""
    rows = []
    for t in src["topics"]:
        if "{key}" in t["name"]:
            for key, info in src["variables"].items():
                writer = info["owner"] if t["writer"] == "{owner of key}" else t["writer"]
                rows.append((t["name"].replace("{key}", key), t, writer))
        elif "{program}" in t["name"]:
            for program in src["enums"]["writer"]:
                rows.append((t["name"].replace("{program}", program), t, program))
        else:
            rows.append((t["name"], t, t["writer"]))
    return rows


def gen_topics_cpp(src: dict) -> str:
    payload = {"json": "Json", "jpeg": "Jpeg", "bool": "Bool"}
    out = [f"// {src['header']}", '#include "ondos/generated/topics.h"', "", "#include <array>",
           "#include <stdexcept>", "", '#include "ondos/topic_info.h"', "", "namespace ondos {", "namespace {", "",
           "constexpr std::array kTopics = {"]
    for name, t, writer in concrete_topics(src):
        out.append(f"    TopicInfo{{{cpp_string(name)}, {cpp_string(t['interface'])}, {cpp_string(writer)}, "
                   f"{str(t['retained']).lower()}, {t['qos']}, Payload::{payload[t['payload']]}, "
                   f"{t['version'] or 0}}},")
    out += ["};", "", "struct ConfigKey {", "  std::string_view key;", "  std::string_view owner;",
            "  std::vector<std::string_view> names;", "};", "", "const std::vector<ConfigKey>& config_keys() {",
            "  static const std::vector<ConfigKey> keys = {"]
    for key, info in src["variables"].items():
        names = ", ".join(cpp_string(n) for n in info["names"])
        out.append(f"      {{{cpp_string(key)}, {cpp_string(info['owner'])}, {{{names}}}}},")
    out += ["  };", "  return keys;", "}", "", "const ConfigKey* find_key(std::string_view key) {",
            "  for (const auto& k : config_keys()) {", "    if (k.key == key) {", "      return &k;", "    }", "  }",
            "  return nullptr;", "}", "", "}  // namespace", "",
            "const TopicInfo* find_topic(std::string_view topic) {", "  for (const auto& info : kTopics) {",
            "    if (info.name == topic) {", "      return &info;", "    }", "  }", "  return nullptr;", "}", "",
            "bool is_program_id(std::string_view program) {", "  constexpr std::array kPrograms = {"]
    out.append("      " + ", ".join(f"std::string_view{{{cpp_string(p)}}}" for p in src["enums"]["writer"]) + "};")
    out += ["  for (const auto p : kPrograms) {", "    if (p == program) {", "      return true;", "    }", "  }",
            "  return false;", "}", "",
            "bool is_config_key(std::string_view key) { return find_key(key) != nullptr; }", "",
            "std::string_view config_key_owner(std::string_view key) {", "  const ConfigKey* k = find_key(key);",
            "  return k == nullptr ? std::string_view{} : k->owner;", "}", "",
            "bool is_variable_name(std::string_view key, std::string_view name) {",
            "  const ConfigKey* k = find_key(key);", "  if (k == nullptr) {", "    return false;", "  }",
            "  for (const auto n : k->names) {", "    if (n == name) {", "      return true;", "    }", "  }",
            "  return false;", "}", "", "std::vector<std::string_view> variable_names(std::string_view key) {",
            "  const ConfigKey* k = find_key(key);", "  return k == nullptr ? std::vector<std::string_view>{} : k->names;",
            "}", "", "namespace topics {", ""]
    for t in src["topics"]:
        if not is_family(t["name"]):
            continue
        prefix, suffix = family_parts(t["name"])
        arg = re.search(r"\{([^}]*)\}", t["name"]).group(1)
        fn = re.sub(r"[^a-z0-9]+", "_", (prefix + suffix).lower()).strip("_")
        check = "is_config_key" if arg == "key" else "is_program_id"
        out += [f"std::string {fn}(std::string_view {arg}) {{", f"  if (!{check}({arg})) {{",
                f'    throw std::invalid_argument("unknown {arg} \'" + std::string({arg}) + "\'");', "  }",
                f"  return {cpp_string(prefix)} + std::string({arg}) + {cpp_string(suffix)};", "}", ""]
    out += ["}  // namespace topics", "}  // namespace ondos", ""]
    return "\n".join(out)


def model_and_messages(src: dict) -> tuple[Model, list[TopicMessage]]:
    model = Model(src["schemas"], string_enums(src["enums"]))
    messages = build_messages(model, src["topics"])
    names = [camel(n) for n in string_enums(src["enums"])] + [s.name for s in model.structs] + \
        [m.name for m in messages]
    if len(names) != len(set(names)):
        fail("names", f"two C++ types share a name: {sorted(n for n in names if names.count(n) > 1)}")
    return model, messages


def gen_messages_h(src: dict) -> str:
    model, messages = model_and_messages(src)
    enums = string_enums(src["enums"])
    out = [f"// {src['header']}",
           "// Enums of common.schema.json and one struct per JSON topic, with the checks of the IF-07 Checks rule",
           "// (parse_message, message_fields, check_message). Envelope fields are not in the structs; see message.h.",
           "#pragma once", "", "#include <cstdint>", "#include <map>", "#include <optional>", "#include <string>",
           "#include <string_view>", "#include <vector>", "", '#include "ondos/board_point.h"', '#include "ondos/cell.h"',
           '#include "ondos/generated/topics.h"', '#include "ondos/json.h"', '#include "ondos/message.h"', "",
           "namespace ondos::msg {", "", "// ---- enums (common.schema.json); text form with to_string / from_string", ""]
    for name, values in enums.items():
        out.append(f"enum class {camel(name)} {{ {', '.join('k' + camel(v) for v in values)} }};")
        out.append(f"std::string_view to_string({camel(name)} value);")
        out.append(f"bool from_string(std::string_view text, {camel(name)}& out);")
        out.append("")
    out += ["// ---- nested objects", ""]
    for s in model.structs:
        if not s.is_external:
            out += struct_definition(s, enums, "item of a message array")
    out += ["// ---- messages (own fields only; the Bus adds and checks the envelope)", ""]
    for m in messages:
        definition = variables_map_definition if m.is_variables_map else struct_definition
        out += definition(m.struct, enums, topic_comment(m.topic))
    out += ["}  // namespace ondos::msg", "", "namespace ondos {", ""]
    for m in messages:
        family = is_family(m.topic["name"])
        ident = topic_ident(m.topic["name"])
        topic = f"topics::k{ident}All" if family else f"topics::k{ident}"
        out += [f"template <>", f"struct MessageTraits<msg::{m.name}> {{",
                f"  static constexpr std::string_view topic = {topic};  // a pattern when is_family",
                f"  static constexpr int version = {m.version};",
                f"  static constexpr bool is_family = {str(family).lower()};", "};",
                f"template <>",
                f"std::optional<msg::{m.name}> parse_message<msg::{m.name}>(const Json& message, CheckLog& log);",
                f"template <>", f"Json message_fields<msg::{m.name}>(const msg::{m.name}& message);", ""]
    out += ["// The envelope of a message (IF-03); always strict: a bad envelope is never clamped.",
            "std::optional<Envelope> parse_envelope(const Json& message, CheckLog& log);", "",
            "// Checks a JSON message received on a concrete topic (the C++ form of Python's validate()), including the",
            "// envelope and, for cs/variables/<key> and <key>/variables_spec, the variable names of the key. Clamped",
            "// values are written back into message. False when rejected; an unknown topic or a topic without a JSON",
            "// payload is rejected.",
            "bool check_message(std::string_view topic, Json& message, CheckLog& log);", "",
            "}  // namespace ondos", ""]
    return "\n".join(out)


def envelope_reader() -> list[str]:
    return ["void read_envelope(const Checker& c, const Json& j, const Path& path, Envelope& out) {",
            "  if (const Json* f = required_field(c, j, path, \"timestamp_s\")) {",
            "    read_value(c, *f, path.field(\"timestamp_s\"), out.timestamp_s);", "  }",
            "  if (const Json* f = required_field(c, j, path, \"seq\")) {",
            "    read_value(c, *f, path.field(\"seq\"), out.seq);  // unsigned: minimum 0", "  }",
            "  if (const Json* f = required_field(c, j, path, \"version\")) {",
            "    const Path p = path.field(\"version\");",
            "    if (read_value(c, *f, p, out.version)) {",
            "      check_range(c, p, out.version, Range{1.0, std::nullopt, false});", "    }", "  }",
            "  if (const Json* f = required_field(c, j, path, \"writer\")) {", "    msg::Writer writer{};",
            "    if (read_value(c, *f, path.field(\"writer\"), writer)) {",
            "      out.writer = std::string(msg::to_string(writer));", "    }", "  }", "}", "",
            "void check_envelope(CheckLog& log, const Json& j, const Path& path, int version) {",
            "  const Checker strict{log, RangePolicy::Reject};", "  Envelope envelope;",
            "  read_envelope(strict, j, path, envelope);",
            "  if (!log.is_rejected() && envelope.version != version) {",
            "    strict.reject(path.field(\"version\"), \"unsupported version \" + std::to_string(envelope.version));",
            "  }", "}", ""]


def known_fields(name: str, known: list[str]) -> str:
    items = ", ".join(f"std::string_view{{{cpp_string(k)}}}" for k in known)
    return f"constexpr std::array<std::string_view, {len(known)}> kFields{name} = {{{items}}};"


def gen_messages_cpp(src: dict) -> str:
    model, messages = model_and_messages(src)
    emit = ReadEmitter(model)
    enums = string_enums(src["enums"])
    out = [f"// {src['header']}", '#include "ondos/generated/messages.h"', "", "#include <array>", "#include <regex>",
           "", '#include "../message_checks.h"', '#include "ondos/topic_info.h"', "", "namespace ondos {", "",
           "// ---- enums", "namespace msg {", ""]
    for name, values in enums.items():
        e = camel(name)
        out += [f"namespace {{", f"constexpr std::array<std::string_view, {len(values)}> k{e}Text = {{"
                + ", ".join(f"std::string_view{{{cpp_string(v)}}}" for v in values) + "};", "}  // namespace", "",
                f"std::string_view to_string({e} value) {{ return k{e}Text.at(static_cast<std::size_t>(value)); }}", "",
                f"bool from_string(std::string_view text, {e}& out) {{",
                f"  for (std::size_t i = 0; i < k{e}Text.size(); ++i) {{",
                f"    if (k{e}Text[i] == text) {{", f"      out = static_cast<{e}>(i);", "      return true;", "    }",
                "  }", "  return false;", "}", ""]
    out += ["}  // namespace msg", "", "namespace {", "", "using namespace detail;", ""]
    out += [f"const std::regex kPattern{i}({cpp_string(p)});" for i, p in enumerate(model.patterns)]
    out += [""] + envelope_reader()
    for s in model.structs:
        out.append(known_fields(s.name, s.known))
        is_never_clamped = s.name in NEVER_CLAMPED_STRUCTS
        out.append(f"void read_{s.name}(const Checker& {'caller' if is_never_clamped else 'c'}, const Json& j, "
                   f"const Path& path, {s.cpp}& out) {{")
        if is_never_clamped:
            out += ["  // A cell outside the maze is rejected on every topic, never clamped to another cell (IF-07 Checks).",
                    "  const Checker c{caller.log, RangePolicy::Reject};"]
        out += ["  if (!expect_object(c, j, path)) {", "    return;", "  }",
                f"  reject_unknown_fields(c, j, path, kFields{s.name});"]
        out += emit.fields(s.fields, "j", "out", "  ")
        out += ["}", ""]
    for m in messages:
        if not m.is_variables_map:
            out.append(known_fields(m.name, m.struct.known))
    out += ["", "}  // namespace", "",
            "// Writers of nested objects; in msg itself (not an unnamed namespace), so the writer templates of",
            "// message_checks.h find them by argument-dependent lookup.", "namespace msg {", ""]
    for s in model.structs:
        if s.is_external:
            continue
        out += [f"Json to_json_value(const {s.name}& value);", f"Json to_json_value(const {s.name}& value) {{",
                "  using detail::to_json_value;",
                "  Json out = Json::object();"]
        out += write_fields(s.fields, "value")
        out += ["  return out;", "}", ""]
    out += ["}  // namespace msg", ""]
    for m in messages:
        out += parse_function(m, emit) + fields_function(m)
    out += ["std::optional<Envelope> parse_envelope(const Json& message, CheckLog& log) {",
            "  const Checker c{log, RangePolicy::Reject};", "  const Path path = Path::root();",
            "  if (!expect_object(c, message, path)) {", "    return std::nullopt;", "  }", "  Envelope envelope;",
            "  read_envelope(c, message, path, envelope);",
            "  return log.is_rejected() ? std::nullopt : std::optional<Envelope>(envelope);", "}", ""]
    out += check_message_function(messages)
    out += ["}  // namespace ondos", ""]
    return "\n".join(out)


def write_fields(fields: list[Field], obj: str) -> list[str]:
    lines = []
    for f in fields:
        if f.required or f.type.kind != "optional":
            lines.append(f'  out["{f.json}"] = to_json_value({obj}.{f.cpp});')
        else:
            lines += [f"  if ({obj}.{f.cpp}) {{", f'    out["{f.json}"] = to_json_value(*{obj}.{f.cpp});', "  }"]
    return lines


def parse_function(m: TopicMessage, emit: ReadEmitter) -> list[str]:
    lines = ["template <>", f"std::optional<msg::{m.name}> parse_message<msg::{m.name}>(const Json& message, "
             "CheckLog& log) {", f"  const Checker c{{log, RangePolicy::{m.policy}}};",
             "  const Path path = Path::root();", "  if (!expect_object(c, message, path)) {", "    return std::nullopt;",
             "  }", f"  check_envelope(log, message, path, {m.version});", f"  msg::{m.name} out;"]
    if not m.is_variables_map:
        lines.append(f"  reject_unknown_fields(c, message, path, kFields{m.name});")
    lines += emit.fields(m.struct.fields, "message", "out", "  ")
    if m.is_variables_map:
        lines += read_variables(m.struct.known)
    for cond_field, value, needed in m.conditions:
        cond_type = next(f.type for f in m.struct.fields if f.json == cond_field)
        lines += [f"  if (out.{cond_field} == {cond_type.cpp}::k{camel(value)} && !out.{needed}) {{",
                  f'    c.reject(path.field("{needed}"), "required when {cond_field} is {value}");', "  }"]
    lines += ["  if (log.is_rejected()) {", "    return std::nullopt;", "  }", "  return out;", "}", ""]
    return lines


def read_variables(known: list[str]) -> list[str]:
    is_known = " || ".join(f'name == "{k}"' for k in known)
    return ["  for (const auto& item : message.items()) {", "    const std::string& name = item.key();",
            f"    if ({is_known}) {{", "      continue;", "    }", "    Json value;",
            "    if (read_scalar(c, item.value(), path.field(name), value)) {",
            "      out.values[name] = value;", "    }", "  }"]


def fields_function(m: TopicMessage) -> list[str]:
    start = "to_json_value(message.values)" if m.is_variables_map else "Json::object()"
    return (["template <>", f"Json message_fields<msg::{m.name}>(const msg::{m.name}& message) {{",
             "  using detail::to_json_value;", f"  Json out = {start};"]
            + write_fields(m.struct.fields, "message") + ["  return out;", "}", ""])


def check_message_function(messages: list[TopicMessage]) -> list[str]:
    lines = ["namespace {", "", "template <typename Message>",
             "bool check_as(Json& message, CheckLog& log, const std::optional<Message>& parsed) {",
             "  if (!parsed) {", "    return false;", "  }", "  if (!log.warnings.empty()) {",
             "    // items() only refers to the Json, so the fields need a name that outlives the loop.",
             "    const Json fields = message_fields<Message>(*parsed);",
             "    for (const auto& item : fields.items()) {",
             "      message[item.key()] = item.value();", "    }", "  }", "  return true;", "}", "",
             "}  // namespace", "", "bool check_message(std::string_view topic, Json& message, CheckLog& log) {",
             "  const TopicInfo* info = find_topic(topic);", "  if (info == nullptr) {",
             "    log.rejection = \"unknown topic \" + std::string(topic);", "    return false;", "  }",
             "  if (info->payload != Payload::Json) {",
             "    log.rejection = std::string(topic) + \" has no JSON payload\";", "    return false;", "  }"]
    for m in messages:
        name = m.topic["name"]
        if not is_family(name):
            lines += [f"  if (topic == topics::k{topic_ident(name)}) {{",
                      f"    return check_as(message, log, parse_message<msg::{m.name}>(message, log));", "  }"]
            continue
        prefix, suffix = family_parts(name)
        lines += [f"  if (topic.size() > {len(prefix) + len(suffix)} && topic.substr(0, {len(prefix)}) == "
                  f"{cpp_string(prefix)} && topic.substr(topic.size() - {len(suffix)}) == {cpp_string(suffix)}) {{",
                  f"    const auto m = parse_message<msg::{m.name}>(message, log);"]
        # find_topic() above has already checked the key or program id; only the variable names remain.
        if name in VARIABLE_NAME_CHECKS:
            lines += ["    if (m) {",
                      f"      const std::string_view key = topic.substr({len(prefix)}, topic.size() - "
                      f"{len(prefix) + len(suffix)});",
                      "      const auto check_name = [&](const std::string& name) {",
                      "        if (!is_variable_name(key, name) && log.rejection.empty()) {",
                      "          log.rejection = \"unknown variable '\" + name + \"' for key '\" + std::string(key) + "
                      "\"'\";", "        }", "      };",
                      "      " + VARIABLE_NAME_CHECKS[name].replace("{{", "{").replace("}}", "}"),
                      "      if (log.is_rejected()) {", "        return false;", "      }", "    }"]
        lines += ["    return check_as(message, log, m);", "  }"]
    lines += ["  log.rejection = std::string(topic) + \": no check generated\";", "  return false;", "}", ""]
    return lines


def outputs(src: dict, root) -> dict:
    """Generated C++ files and their generator functions, for gen.py's OUTPUTS."""
    include = root / "shared" / "cpp" / "include" / "ondos" / "generated"
    source = root / "shared" / "cpp" / "src" / "generated"
    return {
        include / "topics.h": lambda: gen_topics_h(src),
        source / "topics.cpp": lambda: gen_topics_cpp(src),
        include / "messages.h": lambda: gen_messages_h(src),
        source / "messages.cpp": lambda: gen_messages_cpp(src),
    }
