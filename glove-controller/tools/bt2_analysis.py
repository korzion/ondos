"""B-T2 (vibration patterns, B-R2): the delay from arrival to motor-on of every Haptic of haptic_cases.csv.

Inputs: haptic_cases.csv (one case per row) and capture.log (see session_log.py) made by `bench_session.py B-T2`.
For every case the script wrote `pc case,<index>`, then `vibration on|off`, then `haptic,<id>,<pct>,<ms>` to the
receiver; the glove printed (its own micros(), uint32_t, wraps after 71.6 minutes: differences modulo 2^32):

    haptic_rx,<pattern_id>,<t_us>   the Haptic packet arrived
    motor_on,<pattern_id>,<t_us>    the motor was switched on

Expected result of a case (computed here, not read from the file): the motor starts only when vibration is enabled, the
intensity is above 0 and the pattern is one of IF-01 (1-4). Pattern 0 is the glove's own "disconnected" pattern: the
platform never sends it, so a case file must not use it.
"""
from __future__ import annotations

import csv
import io
from dataclasses import dataclass, field

from session_log import SOURCE_GLOVE, SOURCE_PC, SOURCE_RECEIVER, LogEntry

CLOCK_MODULO_US = 1 << 32
US_PER_MS = 1000.0
KNOWN_PATTERN_IDS = (1, 2, 3, 4)  # HapticPattern in IF-01: NotMoving, AwayFromExit, ModeChanged, Calibrated
CASE_MARKER = "case"
CSV_COLUMNS = ("pattern_id", "intensity_pct", "duration_ms", "vibration_enabled")


@dataclass(frozen=True)
class HapticCase:
    pattern_id: int
    intensity_pct: int
    duration_ms: int
    is_vibration_enabled: bool

    @property
    def expects_motor(self) -> bool:
        return self.is_vibration_enabled and self.intensity_pct > 0 and self.pattern_id in KNOWN_PATTERN_IDS


@dataclass
class CaseResult:
    index: int
    case: HapticCase
    haptic_rx_count: int = 0
    motor_on_count: int = 0
    delay_ms: float | None = None  # the first motor_on of this pattern after its haptic_rx
    error_lines: list[str] = field(default_factory=list)


def parse_cases(text: str) -> list[HapticCase]:
    """The rows of haptic_cases.csv. Raises ValueError for a missing column, a bad value or pattern 0."""
    reader = csv.DictReader(io.StringIO(text))
    missing = [column for column in CSV_COLUMNS if column not in (reader.fieldnames or [])]
    if missing:
        raise ValueError(f"haptic_cases.csv has no column {', '.join(missing)}")
    cases = []
    for row_number, row in enumerate(reader, start=2):
        try:
            case = HapticCase(int(row["pattern_id"]), int(row["intensity_pct"]), int(row["duration_ms"]),
                              _parse_bool(row["vibration_enabled"]))
        except ValueError as error:
            raise ValueError(f"haptic_cases.csv line {row_number}: {error}") from None
        if case.pattern_id == 0 or not 0 <= case.pattern_id <= 255:
            raise ValueError(f"haptic_cases.csv line {row_number}: pattern_id {case.pattern_id} is not for the "
                             "platform (0 is the glove's own disconnected pattern)")
        if not 0 <= case.intensity_pct <= 100 or not 0 <= case.duration_ms <= 65535:
            raise ValueError(f"haptic_cases.csv line {row_number}: intensity_pct 0-100, duration_ms 0-65535")
        cases.append(case)
    return cases


def analyse(cases: list[HapticCase], entries: list[LogEntry]) -> list[CaseResult]:
    """One result per case; a case with no marker in the capture has haptic_rx_count 0."""
    results = [CaseResult(index, case) for index, case in enumerate(cases)]
    current: CaseResult | None = None
    first_haptic_rx_us: dict[int, int] = {}
    for entry in entries:
        marker_index = _case_marker_index(entry)
        if marker_index is not None:
            current = results[marker_index] if 0 <= marker_index < len(results) else None
            first_haptic_rx_us = {}
            continue
        if current is None or entry.source not in (SOURCE_GLOVE, SOURCE_RECEIVER):
            continue
        fields = entry.text.split(",")
        if fields[0] == "err":
            current.error_lines.append(f"{entry.source}: {entry.text}")  # e.g. the receiver's err,haptic_send
            continue
        if entry.source != SOURCE_GLOVE:
            continue
        parsed = _pattern_and_time(fields)
        if parsed is None:
            continue
        pattern_id, t_us = parsed
        if fields[0] == "haptic_rx" and pattern_id == current.case.pattern_id:
            current.haptic_rx_count += 1
            first_haptic_rx_us.setdefault(pattern_id, t_us)
        elif fields[0] == "motor_on":
            current.motor_on_count += 1
            if pattern_id in first_haptic_rx_us and current.delay_ms is None:  # only the pattern of the case has an rx
                current.delay_ms = ((t_us - first_haptic_rx_us[pattern_id]) % CLOCK_MODULO_US) / US_PER_MS
    return results


def _case_marker_index(entry: LogEntry) -> int | None:
    if entry.source != SOURCE_PC:
        return None
    fields = entry.text.split(",")
    if fields[0] != CASE_MARKER or len(fields) < 2:
        return None
    try:
        return int(fields[1])
    except ValueError:
        return None


def _pattern_and_time(fields: list[str]) -> tuple[int, int] | None:
    if len(fields) < 3:
        return None
    try:
        return int(fields[1]), int(fields[2])
    except ValueError:
        return None


def _parse_bool(value: str) -> bool:
    word = value.strip().lower()
    if word in ("1", "true", "yes"):
        return True
    if word in ("0", "false", "no"):
        return False
    raise ValueError(f"vibration_enabled must be 0 or 1, not {value!r}")
