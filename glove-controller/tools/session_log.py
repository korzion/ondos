"""The log of a bench session: the lines of the glove and of the receiver with the time of the PC.

The two boards have their own micros() clocks, so a test that needs both (B-T2, B-T3) reads one file in which every line
has the time of the PC when it arrived (the clock of the bench_session.py process, in seconds from its start):

    <t_s> TAB <source> TAB <text>

source is `glove` or `receiver` (a line of that board's serial port, as printed) or `pc` (what the script itself did:
a command it sent to the receiver, or a marker such as `case,3`).
"""
from __future__ import annotations

from dataclasses import dataclass

SOURCE_GLOVE = "glove"
SOURCE_RECEIVER = "receiver"
SOURCE_PC = "pc"
SOURCES = (SOURCE_GLOVE, SOURCE_RECEIVER, SOURCE_PC)
FIELD_SEPARATOR = "\t"


@dataclass(frozen=True)
class LogEntry:
    t_s: float
    source: str
    text: str


def format_entry(entry: LogEntry) -> str:
    return f"{entry.t_s:.4f}{FIELD_SEPARATOR}{entry.source}{FIELD_SEPARATOR}{entry.text}"


def parse_log(text: str) -> list[LogEntry]:
    """The entries of a log file, in the order of their time (two reader threads may write a line a moment after a later
    one); a line that is cut off or garbled is skipped."""
    entries = []
    for line in text.splitlines():
        fields = line.rstrip("\r\n").split(FIELD_SEPARATOR, 2)
        if len(fields) != 3 or fields[1] not in SOURCES:
            continue
        try:
            t_s = float(fields[0])
        except ValueError:
            continue
        entries.append(LogEntry(t_s, fields[1], fields[2].strip()))
    return sorted(entries, key=lambda entry: entry.t_s)  # a stable sort: lines of the same time keep their order


def split_by_source(text: str) -> dict[str, list[str]]:
    """The texts of the glove and of the receiver lines of a log, each in the order of the file (B-T1 reads them as
    glove.log and receiver.log). A line that is cut off or garbled is skipped."""
    texts: dict[str, list[str]] = {SOURCE_GLOVE: [], SOURCE_RECEIVER: []}
    for line in text.splitlines():
        fields = line.rstrip("\r\n").split(FIELD_SEPARATOR, 2)
        if len(fields) == 3 and fields[1] in texts:
            texts[fields[1]].append(fields[2])
    return texts
