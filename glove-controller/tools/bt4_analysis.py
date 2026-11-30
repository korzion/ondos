"""B-T4 (calibration and signs, B-R3): what the hand tilt reads while the hand is held in each position of the test.

Input: capture.log (see session_log.py) made by `bench_session.py B-T4`. The script wrote `pc phase,<name>` when a
position started and `pc phase_end` when it ended; the receiver printed `rx,<seq>,<t_us>,<tilt_x_deg>,<tilt_y_deg>,
<is_calibrated>` for every GloveData (the lines between the two markers are the position).

Phases, in this order:  hold_a (after the first calibrate), right, left, forward, back (each tilted from position A),
position_b (another position, before the second calibrate), hold_b (after it).

Signs (D4, IF-01): hand_tilt_x_deg > 0 and hand_tilt_y_deg > 0 roll the ball to +x and +y.
ASSUMPTION (#44): "right" is the right side of the hand down (tilt_x_deg > 0), "left" the left side down (< 0),
"forward" the fingers down (tilt_y_deg > 0) and "back" the fingers up (< 0), as found at the bench on 2026-12-01.
"""
from __future__ import annotations

from dataclasses import dataclass, field

from session_log import SOURCE_GLOVE, SOURCE_PC, SOURCE_RECEIVER, LogEntry

PHASE_MARKER = "phase"
PHASE_END_MARKER = "phase_end"

PHASE_HOLD_A = "hold_a"
PHASE_RIGHT = "right"
PHASE_LEFT = "left"
PHASE_FORWARD = "forward"
PHASE_BACK = "back"
PHASE_POSITION_B = "position_b"
PHASE_HOLD_B = "hold_b"
PHASES = (PHASE_HOLD_A, PHASE_RIGHT, PHASE_LEFT, PHASE_FORWARD, PHASE_BACK, PHASE_POSITION_B, PHASE_HOLD_B)

AXIS_X = "x"
AXIS_Y = "y"
# phase -> (the axis that must change, its sign)
TILT_PHASES = {PHASE_RIGHT: (AXIS_X, +1), PHASE_LEFT: (AXIS_X, -1),
               PHASE_FORWARD: (AXIS_Y, +1), PHASE_BACK: (AXIS_Y, -1)}

HELD_LIMIT_DEG = 1.0  # B-R3: the held position reads 0 ± 1°
# ASSUMPTION (#44): B-T4 gives no size for "tilt" and for "another position". A tilt must read at least 10° on its axis
# (a clear hand movement, well above the 1° of the zero) and position B must read at least 5° away from A before the
# second calibration, so that "calibrated again in another position" is true. Both are STARTING VALUES.
MIN_TILT_DEG = 10.0
MIN_POSITION_B_DIFFERENCE_DEG = 5.0
# ASSUMPTION (#44): at 50 Hz a window of 0.4 s has 20 samples, enough for a mean; a shorter window is not a measurement.
MIN_SAMPLES = 20


@dataclass
class PhaseReading:
    sample_count: int = 0
    mean_x_deg: float = 0.0
    mean_y_deg: float = 0.0
    max_abs_x_deg: float = 0.0
    max_abs_y_deg: float = 0.0
    is_calibrated_always: bool = False  # every rx line of the phase had is_calibrated = 1


@dataclass
class Bt4Result:
    readings: dict[str, PhaseReading] = field(default_factory=dict)  # only the phases that are in the capture
    calibrate_ack_count: int = 0  # ok,calibrate lines of the receiver
    errors: list[str] = field(default_factory=list)


def analyse(entries: list[LogEntry]) -> Bt4Result:
    result = Bt4Result()
    result.errors = [f"{entry.source}: {entry.text}" for entry in entries
                     if entry.source in (SOURCE_GLOVE, SOURCE_RECEIVER) and entry.text.startswith("err,")]
    result.calibrate_ack_count = sum(1 for entry in entries
                                     if entry.source == SOURCE_RECEIVER and entry.text.startswith("ok,calibrate"))
    samples: dict[str, list[tuple[float, float, bool]]] = {}
    phase = None
    for entry in entries:
        if entry.source == SOURCE_PC:
            fields = entry.text.split(",")
            if fields[0] == PHASE_MARKER and len(fields) >= 2:
                phase = fields[1]
                samples.setdefault(phase, [])
            elif fields[0] == PHASE_END_MARKER:
                phase = None
        elif phase is not None and entry.source == SOURCE_RECEIVER:
            sample = _rx_sample(entry.text)
            if sample is not None:
                samples[phase].append(sample)
    for name, values in samples.items():
        result.readings[name] = _reading(values)
    return result


def tilt_change_deg(reading: PhaseReading, axis: str) -> float:
    return reading.mean_x_deg if axis == AXIS_X else reading.mean_y_deg


def position_b_difference_deg(reading: PhaseReading) -> float:
    """How far position B reads from the zero of the first calibration (the larger of the two axes)."""
    return max(abs(reading.mean_x_deg), abs(reading.mean_y_deg))


def _reading(values: list[tuple[float, float, bool]]) -> PhaseReading:
    if not values:
        return PhaseReading()
    count = len(values)
    return PhaseReading(
        sample_count=count,
        mean_x_deg=sum(x for x, _, _ in values) / count,
        mean_y_deg=sum(y for _, y, _ in values) / count,
        max_abs_x_deg=max(abs(x) for x, _, _ in values),
        max_abs_y_deg=max(abs(y) for _, y, _ in values),
        is_calibrated_always=all(is_calibrated for _, _, is_calibrated in values))


def _rx_sample(text: str) -> tuple[float, float, bool] | None:
    fields = text.split(",")
    if len(fields) < 6 or fields[0] != "rx":
        return None
    try:
        return float(fields[3]), float(fields[4]), int(fields[5]) != 0
    except ValueError:
        return None
