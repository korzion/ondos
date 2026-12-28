"""Writes the golden file of the A-T4 checks: made-up arrivals and what run_test.py's checks say about them.

    python tilting-platform/cpp/tests/comparison/make_state_checks_golden.py     (from the repository root)

Goes away with run_test.py (#293). See ../golden/state_checks/README.md.
"""
import json
import sys
from pathlib import Path

MODULE_DIR = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(MODULE_DIR))

import run_test  # noqa: E402
from shared import topics as T  # noqa: E402

GOLDEN_FILE = Path(__file__).resolve().parents[1] / "golden" / "state_checks" / "python_state_checks_golden.json"
WINDOW = (100.0, 102.0)
MIN_RATE_HZ, MAX_GAP_MS = 48, 60
NOT_JSON = "not json"  # stands for a payload that is not JSON: bytes in Python, binary in C++

FIELDS = {
    T.PLATFORM_STATE: {
        "tilt_x_deg": 1.5, "tilt_y_deg": -2.0, "applied_tilt_x_deg": 1.0, "applied_tilt_y_deg": -2.0, "source": "ai",
        "mode": "ai", "mode_button_presses": 0, "is_e_stop": False, "is_laptop_connected": True,
        "is_glove_connected": True, "fault": "none"},
    T.GLOVE_STATE: {
        "hand_tilt_x_deg": 1.0, "hand_tilt_y_deg": 2.0, "ax_m_s2": 0.1, "ay_m_s2": 0.2, "az_m_s2": 9.8,
        "gx_deg_s": 0.0, "gy_deg_s": 0.0, "gz_deg_s": 0.0, "battery_pct": 80, "rssi_dbm": -50, "is_calibrated": True,
        "is_connected": True, "firmware_version": 1},
}


class Results:
    """Takes the place of the TestContext."""

    def __init__(self):
        self.checks = []

    def check(self, name, ok, detail=""):
        self.checks.append({"name": name, "ok": bool(ok), "detail": detail})


def stream(topic, rate_hz=50, seconds=2.0, delay_s=0.003):
    """[arrival time, message] at a steady rate from the start of the window."""
    arrivals = []
    for i in range(int(seconds * rate_hz)):
        sent_s = WINDOW[0] + (i + 0.5) / rate_hz
        message = {"timestamp_s": sent_s, "seq": i, "version": 1, "writer": "bridge", **FIELDS[topic]}
        arrivals.append([sent_s + delay_s, message])
    return arrivals


def short_stream():
    """For the cases with one wrong message, to keep the file small; its rate and gaps fail too."""
    return stream(T.PLATFORM_STATE, seconds=0.2)


def changed(arrivals, index, **fields):
    arrivals[index][1].update(fields)
    return arrivals


def without(arrivals, index, field):
    del arrivals[index][1][field]
    return arrivals


def make_cases():
    state = T.PLATFORM_STATE
    late = stream(state)
    late[40][0] += 0.055  # one message arrives late, with the next ones: the bridge itself had no gap
    for arrival in late[41:43]:
        arrival[0] = max(arrival[0], late[40][0])
    not_json = short_stream()
    not_json[7][1] = NOT_JSON
    not_object = short_stream()
    not_object[7][1] = [1, 2]
    restarted = stream(state)
    for i, (_, message) in enumerate(restarted[50:]):
        message["seq"] = i
    return [
        ("platform/state at 50 Hz", state, stream(state)),
        ("glove/state at 50 Hz", T.GLOVE_STATE, stream(T.GLOVE_STATE)),
        ("40 Hz", state, stream(state, rate_hz=40)),
        ("the board is silent for 80 ms", state, stream(state)[:40] + stream(state)[43:]),
        ("one message arrives late", state, late),
        ("three messages are lost", state, [a for i, a in enumerate(stream(state)) if i not in (10, 20, 30)]),
        ("stops after 1 s", state, stream(state, seconds=1.0)),
        ("starts after 0.5 s", state, stream(state)[25:]),
        ("no message", state, []),
        ("one message", state, stream(state)[:1]),
        ("a field is missing", state, without(short_stream(), 7, "source")),
        ("an unknown field", state, changed(short_stream(), 7, extra=1)),
        ("a wrong type", state, changed(short_stream(), 7, is_e_stop="no")),
        ("an unknown source", state, changed(short_stream(), 7, source="other")),
        ("another version", state, changed(short_stream(), 7, version=2)),
        ("another writer", state, changed(short_stream(), 7, writer="vision")),
        ("no timestamp_s", state, without(short_stream(), 7, "timestamp_s")),
        ("text in timestamp_s", state, changed(short_stream(), 7, timestamp_s="now")),
        ("a bool in seq", state, changed(short_stream(), 7, seq=True)),
        ("a payload that is not JSON", state, not_json),
        ("a payload that is not an object", state, not_object),
        ("the bridge restarts", state, restarted),
    ]


def run_case(name, topic, arrivals):
    results = Results()
    python_arrivals = [(t, b"{" if message == NOT_JSON else message) for t, message in arrivals]
    run_test.check_fields(results, topic, python_arrivals)
    run_test.check_rate(results, topic, python_arrivals, WINDOW, MIN_RATE_HZ)
    run_test.check_gaps(results, topic, python_arrivals, WINDOW, MAX_GAP_MS)
    return {"name": name, "topic": topic, "arrivals": arrivals, "checks": results.checks}


def main():
    golden = {"window": WINDOW, "min_rate_hz": MIN_RATE_HZ, "max_gap_ms": MAX_GAP_MS, "not_json": NOT_JSON,
              "cases": [run_case(*case) for case in make_cases()]}
    text = json.dumps(golden, separators=(",", ":")).replace('{"name":"', '\n{"name":"')  # a line per case and check
    GOLDEN_FILE.write_text(text + "\n", encoding="utf-8", newline="\n")
    print(f"{len(golden['cases'])} cases written to {GOLDEN_FILE}")


if __name__ == "__main__":
    main()
