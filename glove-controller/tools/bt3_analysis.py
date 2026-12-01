"""B-T3 (disconnect, B-R4): the time from `gameinfo off` to the glove's "disconnected" pattern, and GloveData still
arriving.

Input: capture.log (see session_log.py) made by `bench_session.py B-T3`. It holds the commands the script sent
(`pc gameinfo on`, `pc gameinfo off`), the receiver lines (`rx,...`, `ok,...`) and the glove lines, each with the time
of the PC. The glove prints `motor_on,0,<t_us>` when it plays its own "disconnected" pattern (pattern id 0).

ASSUMPTION (#43): the time starts when the script writes `gameinfo off` to the receiver, which is earlier than the
moment the receiver really stops (a few ms of USB), so the measured time is a little longer than the real one. The glove
plays the pattern 1 s after the LAST GameInfo (B.8), and the last GameInfo is at most one GameInfo period (200 ms)
before `gameinfo off`, so from `gameinfo off` the time is at most 1.0 s. The limit is 1.0 s + 0.02 s for the time the PC
needs to see a line.
"""
from __future__ import annotations

from dataclasses import dataclass, field

from session_log import SOURCE_GLOVE, SOURCE_PC, SOURCE_RECEIVER, LogEntry

COMMAND_GAMEINFO_OFF = "gameinfo off"
DISCONNECTED_PATTERN_ID = "0"
DISCONNECT_LIMIT_S = 1.0  # B-R4 / B.8
MEASUREMENT_MARGIN_S = 0.02
MAX_GLOVE_DATA_GAP_S = 0.3  # GLOVE_DATA_LOSS_MS of the platform: a longer gap and the platform sees the glove lost
MIN_TIME_AFTER_PATTERN_S = 1.0  # the capture goes on this long after the pattern, to see that GloveData keeps arriving
QUIET_BEFORE_OFF_S = 1.5  # the glove must not have played the pattern while GameInfo was still flowing


@dataclass
class DisconnectResult:
    has_gameinfo_off: bool = False
    off_t_s: float = 0.0
    pattern_delay_s: float | None = None  # from `gameinfo off` to the first motor_on,0 after it
    is_pattern_played_before_off: bool = False  # a motor_on,0 in the QUIET_BEFORE_OFF_S before `gameinfo off`
    has_ok_for_off: bool = False  # the receiver confirmed the command
    max_gap_s: float | None = None  # the longest time between two rx lines from `gameinfo off` to the end
    rx_after_pattern_count: int = 0
    time_after_pattern_s: float = 0.0  # from the pattern to the last line of the capture
    errors: list[str] = field(default_factory=list)


def analyse(entries: list[LogEntry]) -> DisconnectResult:
    result = DisconnectResult()
    off = next((entry for entry in entries if entry.source == SOURCE_PC and entry.text == COMMAND_GAMEINFO_OFF), None)
    result.errors = [f"{entry.source}: {entry.text}" for entry in entries
                     if entry.source in (SOURCE_GLOVE, SOURCE_RECEIVER) and entry.text.startswith("err,")]
    if off is None:
        return result
    result.has_gameinfo_off = True
    result.off_t_s = off.t_s
    pattern_t_s = None
    rx_times_s = []
    for entry in entries:
        if entry.source == SOURCE_RECEIVER and entry.text.startswith("rx,") and entry.t_s >= off.t_s:
            rx_times_s.append(entry.t_s)
        elif entry.source == SOURCE_RECEIVER and entry.text.startswith("ok,gameinfo_off"):
            result.has_ok_for_off = result.has_ok_for_off or entry.t_s >= off.t_s
        elif entry.source == SOURCE_GLOVE and _is_disconnected_pattern(entry.text):
            if off.t_s - QUIET_BEFORE_OFF_S <= entry.t_s < off.t_s:
                result.is_pattern_played_before_off = True
            elif entry.t_s >= off.t_s and pattern_t_s is None:
                pattern_t_s = entry.t_s
    if pattern_t_s is not None:
        result.pattern_delay_s = pattern_t_s - off.t_s
        result.rx_after_pattern_count = sum(1 for t_s in rx_times_s if t_s >= pattern_t_s)
        result.time_after_pattern_s = max((e.t_s for e in entries), default=pattern_t_s) - pattern_t_s
    result.max_gap_s = _max_gap_s(off.t_s, rx_times_s, max((e.t_s for e in entries), default=off.t_s))
    return result


def _max_gap_s(off_t_s: float, rx_times_s: list[float], end_t_s: float) -> float | None:
    """The longest time without an rx line from `gameinfo off` to the end of the capture (the ends count too)."""
    if not rx_times_s:
        return None
    points = [off_t_s] + sorted(rx_times_s) + [end_t_s]
    return max(later - earlier for earlier, later in zip(points, points[1:]))


def _is_disconnected_pattern(text: str) -> bool:
    fields = text.split(",")
    return len(fields) >= 2 and fields[0] == "motor_on" and fields[1] == DISCONNECTED_PATTERN_ID
