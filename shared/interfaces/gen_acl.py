"""Mosquitto ACL output of gen.py (#263, PORTING.md "Bus fixes" 1): shared/bus/station.acl, the rule that only the
writer of a topic may publish it on the station broker.

Called by gen.py with the loaded sources; never run on its own. A topic whose writer is not a known program stops the
generator with a message, so a later change of topics.json can never silently give a topic to nobody or to everybody.

One username per program (the `writer` enum of common.schema.json), plus the launcher, which is not a bus program.
"""
from __future__ import annotations

from dataclasses import dataclass

LAUNCHER = "launcher"
REPLAY = "replay"
ACL_FILE = ("shared", "bus", "station.acl")
SYS_ONLINE = "sys/online/{program}"  # every program has its own; replay may not write the others

WHO_MAY_DO_WHAT = [
    "Everybody may read everything. Who may publish:",
    "- a program: the topics it is the writer of (topics.json), including its own sys/online/<program>",
    f"- {REPLAY}: every topic except the sys/online/<program> of the other programs (it plays recordings)",
    f"- {LAUNCHER}: every retained topic, to clear them when a program ends "
    "(Mosquitto cannot tell clearing from publishing)",
    "- a client without a username: nothing, it may only read",
]


@dataclass(frozen=True)
class AclTopic:
    name: str
    writer: str
    is_retained: bool
    is_online_flag: bool  # sys/online/<program>: every program has its own


def fail(where: str, what: str) -> None:
    raise SystemExit(f"gen_acl: {where}: {what}")


def placeholder_values(entry: dict, src: dict) -> list[dict[str, str]]:
    """The values of {key} or {program} for each concrete topic of one topics.json entry."""
    if "{key}" in entry["name"]:
        return [{"key": key} for key in src["enums"]["config_key"]]
    if "{program}" in entry["name"]:
        return [{"program": program} for program in src["enums"]["writer"]]
    return [{}]


def concrete_name(entry: dict, values: dict[str, str]) -> str:
    name = entry["name"]
    for placeholder, value in values.items():
        name = name.replace("{" + placeholder + "}", value)
    if "{" in name:
        fail(entry["name"], "has a placeholder this file cannot expand")
    return name


def resolve_writer(entry: dict, values: dict[str, str], src: dict) -> str:
    writer = entry["writer"]
    if writer == "{owner of key}" and "key" in values:
        writer = src["variables"][values["key"]]["owner"]
    elif writer == "{program}" and "program" in values:
        writer = values["program"]
    if writer not in src["enums"]["writer"]:
        fail(entry["name"], f"writer {entry['writer']!r} does not resolve to a known program")
    return writer


def concrete_topics(src: dict) -> list[AclTopic]:
    topics = []
    for entry in src["topics"]:
        for values in placeholder_values(entry, src):
            topics.append(AclTopic(concrete_name(entry, values), resolve_writer(entry, values, src),
                                   entry["retained"], entry["name"] == SYS_ONLINE))
    return topics


def topics_user_may_write(user: str, topics: list[AclTopic]) -> list[str]:
    if user == LAUNCHER:
        return [t.name for t in topics if t.is_retained]
    if user == REPLAY:
        return [t.name for t in topics if t.writer == REPLAY or not t.is_online_flag]
    return [t.name for t in topics if t.writer == user]


def user_rules(user: str, topics: list[AclTopic]) -> list[str]:
    rules = ["", f"user {user}", "topic read #"]
    rules += [f"topic write {name}" for name in topics_user_may_write(user, topics)]
    return rules


def gen_acl(src: dict) -> str:
    topics = concrete_topics(src)
    lines = [f"# {src['header']}", "#"] + [f"# {text}" for text in WHO_MAY_DO_WHAT]
    lines += ["", "# a client without a username", "topic read #"]
    for user in [*src["enums"]["writer"], LAUNCHER]:
        lines += user_rules(user, topics)
    return "\n".join(lines) + "\n"


def outputs(src: dict, root) -> dict:
    """The generated ACL file and its generator function, for gen.py's OUTPUTS."""
    return {root.joinpath(*ACL_FILE): lambda: gen_acl(src)}
