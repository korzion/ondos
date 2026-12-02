"""B-T1 (rate and delay, B-R1): the numbers of one capture, from the serial logs of the glove and the receiver.

Glove test build (firmware env esp32-c3-bt1, see firmware/src/Bt1Log.h):
    tx,<seq>,<t_us>  txfail,<seq>,<t_us>  echo,<seq>,<t_us>  err,<word>
Receiver board (receiver/src/LogFormat.h):
    rx,<seq>,<t_us>,<tilt_x_deg>,<tilt_y_deg>,<is_calibrated>  err,<word>  (other lines are ignored)

The glove and the receiver have their own micros() clocks (uint32_t, wrap after 71.6 minutes), so a time is only ever
compared with a time of the same board, as a difference modulo 2^32.

ASSUMPTION (#41): a capture holds fewer than 65 536 GloveData (21 minutes at 50 Hz), so the 16-bit seq identifies a
packet. Both logs come from one bench_session.py B-T1 run: they start and stop together and the glove is not reset, so
no seq of an earlier run is in them (a repeated seq fails the test). The first glove lines can be ones the glove had
buffered before its port was opened; their packets went out before the receiver log started and count as lost (1 packet
in the capture of 2026-12-01, far below the 2 % limit).
"""
from __future__ import annotations

import math
from dataclasses import dataclass, field

CLOCK_MODULO_US = 1 << 32
SEQ_MODULO = 1 << 16
US_PER_S = 1_000_000.0
US_PER_MS = 1000.0

ECHO_SEQ_DIVISOR = 10  # the receiver echoes every 10th GloveData (IF-01 Echo)
DELAY_PERCENTILE = 95.0


@dataclass
class GloveLog:
    """What the glove printed: every GloveData it sent or failed to send, and every Echo that came back."""
    sent_seqs: list[int] = field(default_factory=list)  # tx lines, in order
    failed_seqs: list[int] = field(default_factory=list)  # txfail lines: esp_now_send refused them
    tx_t_us_by_seq: dict[int, int] = field(default_factory=dict)  # the last tx time of each seq
    echoes: list[tuple[int, int]] = field(default_factory=list)  # (seq, t_us) of each echo line
    errors: list[str] = field(default_factory=list)  # the err,<word> lines


@dataclass
class ReceiverLog:
    """What the receiver printed: the first arrival of every seq."""
    first_rx_t_us_by_seq: dict[int, int] = field(default_factory=dict)
    arrival_t_us: list[int] = field(default_factory=list)  # of the first arrival of each seq, in order
    duplicate_count: int = 0
    errors: list[str] = field(default_factory=list)


@dataclass(frozen=True)
class Bt1Result:
    sent_count: int  # tx + txfail
    received_count: int  # sent packets that arrived
    loss_percent: float
    duration_s: float  # first to last arrival, on the receiver clock
    rate_hz: float | None  # arrivals per second; None with fewer than 2 arrivals
    delay_ms: tuple[float, ...]  # RTT/2 of every echo that matches a tx line
    delay_p95_ms: float | None  # None without any echo
    unmatched_echo_count: int  # echo lines whose seq has no tx line
    duplicate_count: int
    errors: tuple[str, ...]


def parse_glove_log(text: str) -> GloveLog:
    log = GloveLog()
    for line in _lines(text):
        fields = line.split(",")
        kind = fields[0]
        if kind == "err" and len(fields) >= 2:
            log.errors.append(f"glove: {fields[1]}")
        elif kind in ("tx", "txfail", "echo"):
            parsed = _seq_and_time(fields)
            if parsed is None:
                continue
            seq, t_us = parsed
            if kind == "tx":
                log.sent_seqs.append(seq)
                log.tx_t_us_by_seq[seq] = t_us
            elif kind == "txfail":
                log.failed_seqs.append(seq)
            else:
                log.echoes.append((seq, t_us))
    return log


def parse_receiver_log(text: str) -> ReceiverLog:
    log = ReceiverLog()
    for line in _lines(text):
        fields = line.split(",")
        if fields[0] == "err" and len(fields) >= 2:
            log.errors.append(f"receiver: {fields[1]}")
        elif fields[0] == "rx":
            parsed = _seq_and_time(fields)
            if parsed is None:
                continue
            seq, t_us = parsed
            if seq in log.first_rx_t_us_by_seq:
                log.duplicate_count += 1
                continue
            log.first_rx_t_us_by_seq[seq] = t_us
            log.arrival_t_us.append(t_us)
    return log


def analyse(glove: GloveLog, receiver: ReceiverLog) -> Bt1Result:
    sent_seqs = set(glove.sent_seqs)
    all_sent_seqs = sent_seqs | set(glove.failed_seqs)
    received_count = len(sent_seqs & receiver.first_rx_t_us_by_seq.keys())
    loss_percent = 100.0 * (len(all_sent_seqs) - received_count) / len(all_sent_seqs) if all_sent_seqs else 100.0
    duration_s = _duration_s(receiver.arrival_t_us)
    arrival_count = len(receiver.arrival_t_us)
    rate_hz = (arrival_count - 1) / duration_s if arrival_count >= 2 and duration_s > 0 else None
    delay_ms, unmatched_count = delays_ms(glove)
    return Bt1Result(
        sent_count=len(all_sent_seqs), received_count=received_count, loss_percent=loss_percent,
        duration_s=duration_s, rate_hz=rate_hz, delay_ms=tuple(delay_ms),
        delay_p95_ms=percentile(delay_ms, DELAY_PERCENTILE) if delay_ms else None,
        unmatched_echo_count=unmatched_count, duplicate_count=receiver.duplicate_count,
        errors=tuple(glove.errors + receiver.errors))


def delays_ms(glove: GloveLog) -> tuple[list[float], int]:
    """RTT/2 in ms of every echo (the glove clock twice: the time of the echo minus the time of its tx), and the
    number of echoes that have no tx line of their seq."""
    delays = []
    unmatched_count = 0
    for seq, echo_t_us in glove.echoes:
        tx_t_us = glove.tx_t_us_by_seq.get(seq)
        if tx_t_us is None:
            unmatched_count += 1
            continue
        delays.append(((echo_t_us - tx_t_us) % CLOCK_MODULO_US) / 2.0 / US_PER_MS)
    return delays, unmatched_count


def percentile(values: list[float], percent: float) -> float:
    """Nearest-rank percentile (the smallest value with at least `percent` % of the values at or below it).

    ASSUMPTION (#41): B-T1 says "95th percentile" without a method; the nearest rank never invents a value
    between two measured ones."""
    ordered = sorted(values)
    rank = max(1, math.ceil(percent / 100.0 * len(ordered)))
    return ordered[rank - 1]


def _duration_s(arrival_t_us: list[int]) -> float:
    if len(arrival_t_us) < 2:
        return 0.0
    return ((arrival_t_us[-1] - arrival_t_us[0]) % CLOCK_MODULO_US) / US_PER_S


def _lines(text: str):
    for line in text.splitlines():
        line = line.strip()
        if line:
            yield line


def _seq_and_time(fields: list[str]) -> tuple[int, int] | None:
    """(seq, t_us) of a "<kind>,<seq>,<t_us>[,...]" line; None for a line that is cut off or garbled (a serial line
    that starts in the middle is normal at the start of a capture)."""
    if len(fields) < 3:
        return None
    try:
        seq, t_us = int(fields[1]), int(fields[2])
    except ValueError:
        return None
    if not (0 <= seq < SEQ_MODULO and 0 <= t_us < CLOCK_MODULO_US):
        return None
    return seq, t_us
