"""Tests of C · Vision (design document C.9).

    python run_test.py --list
    python run_test.py <TEST-ID> [--input DIR]

Inputs are in fixtures/<TEST-ID>/. Each test prints PASS or FAIL for every check;
see shared/testing/runner.py for the helpers (check, load_json, play_fixture, observe, checklist).
"""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))  # repo root, for `import shared`

from shared.testing import TestSuite  # noqa: E402

suite = TestSuite(__file__)


@suite.test("C-T1", "Position accuracy", requirement="C-R1")
def c_t1(t):
    t.not_implemented()


@suite.test("C-T2", "Delay", requirement="C-R2")
def c_t2(t):
    t.not_implemented()


@suite.test("C-T3", "Maze scan", requirement="C-R3")
def c_t3(t):
    t.not_implemented()


@suite.test("C-T4", "Exit detection", requirement="C-R4")
def c_t4(t):
    t.not_implemented()


@suite.test("C-T5", "Lost ball", requirement="C-R5")
def c_t5(t):
    t.not_implemented()


# ------------------------------------------------------------ C-T6
C_T6_S_PER_MIN = 60.0
C_T6_PERCENT = 100.0


def _c_t6_input_path(t, name: str) -> Path:
    """A name in the input folder, or a path from the repository root such as shared/samples/<game_id>.jsonl."""
    path = t.path(name)
    return path if path.exists() else Path(__file__).resolve().parents[1] / name


def _c_t6_maze(msg: dict):
    """MazeGrid of a recorded vision/maze message: its maze file fields, read the way a maze file is read."""
    import dataclasses
    import json
    import tempfile

    from shared.mazes import MazeGrid

    names = {field.name for field in dataclasses.fields(MazeGrid)}
    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder) / "maze.json"
        path.write_text(json.dumps({key: value for key, value in msg.items() if key in names}), encoding="utf-8")
        return MazeGrid.load(str(path))


def _c_t6_detected_hits(recording: list[dict], variables: dict) -> tuple[list[dict], float]:
    """Wall hits EventDetector finds in a recording, and the minutes of ball samples. The Vision variables are the
    defaults with the given ones changed. A hit's t_s is the Recorder's t_recv_s of its vision/ball message, from the
    start_time_s of the header."""
    from vision.ball_state import BallState
    from vision.event_detector import EventDetector
    from vision.vision_variables import VisionVariables

    vision_variables = VisionVariables.load()
    vision_variables.apply(variables)
    start_s = recording[0]["start_time_s"]
    detector, maze, hits, ball_times_s = EventDetector(vision_variables), None, [], []
    for line in recording[1:]:
        msg = line["msg"]
        if line["topic"] == "vision/maze":
            maze = _c_t6_maze(msg)
        elif line["topic"] == "vision/ball" and maze is not None:
            ball_times_s.append(line["t_recv_s"])
            state = BallState(msg["x_mm"], msg["y_mm"], msg["vx_mm_s"], msg["vy_mm_s"], msg["is_visible"],
                              msg["is_predicted"], msg["meas_x_mm"], msg["meas_y_mm"])
            t_s = line["t_recv_s"] - start_s
            hits += [{"t_s": t_s, "wall_side": hit["wall_side"]} for hit in detector.update(state, maze)[1]]
    minutes = (ball_times_s[-1] - ball_times_s[0]) / C_T6_S_PER_MIN if len(ball_times_s) > 1 else 0.0
    return hits, minutes


def _c_t6_match(labelled: list[dict], detected: list[dict], window_s: float) -> tuple[int, list[dict], list[dict]]:
    """Pairs each labelled hit with the nearest unpaired detected hit on the same wall side within window_s.
    Returns the number found, the labelled hits that were missed and the detected hits that match no label."""
    unpaired = list(detected)
    missed = []
    for label in sorted(labelled, key=lambda hit: hit["t_s"]):
        candidates = [hit for hit in unpaired if hit["wall_side"] == label["wall_side"]
                      and abs(hit["t_s"] - label["t_s"]) <= window_s]
        if candidates:
            unpaired.remove(min(candidates, key=lambda hit: abs(hit["t_s"] - label["t_s"])))
        else:
            missed.append(label)
    return len(labelled) - len(missed), missed, unpaired


def _c_t6_times(hits: list[dict]) -> str:
    return ", ".join(f"{hit['t_s']:.2f} s {hit['wall_side']}" for hit in hits)


@suite.test("C-T6", "Wall hits", requirement="C-R6")
def c_t6(t):
    import json

    params = t.load_json("params.json")
    if params["variables"]:
        print(f"  Vision variables changed from their defaults: {params['variables']}")
    labelled_total = found_total = false_total = 0
    minutes_total = 0.0
    for game in params["games"]:
        recording = t.load_jsonl(str(_c_t6_input_path(t, game["recording"])))
        labels = json.loads(_c_t6_input_path(t, game["hits"]).read_text(encoding="utf-8"))
        detected, minutes = _c_t6_detected_hits(recording, params["variables"])
        found, missed, false_hits = _c_t6_match(labels["hits"], detected, params["match_window_s"])
        print(f"  {game['recording']}: {minutes:.1f} min, {len(labels['hits'])} labelled hits "
              f"({labels['labelled_by']}), {len(detected)} detected")
        if missed:
            print(f"    missed: {_c_t6_times(missed)}")
        if false_hits:
            print(f"    false: {_c_t6_times(false_hits)}")
        labelled_total, found_total = labelled_total + len(labels["hits"]), found_total + found
        false_total, minutes_total = false_total + len(false_hits), minutes_total + minutes
    found_share = found_total / labelled_total if labelled_total else 0.0
    t.check("labelled hits found", found_share >= params["min_found_fraction"],
            f"{found_total} of {labelled_total} ({C_T6_PERCENT * found_share:.0f} %), "
            f"at least {C_T6_PERCENT * params['min_found_fraction']:.0f} %")
    false_per_min = false_total / minutes_total if minutes_total else float("inf")
    t.check("false hits per minute", false_per_min <= params["max_false_hits_per_min"],
            f"{false_total} in {minutes_total:.1f} min = {false_per_min:.2f}, at most "
            f"{params['max_false_hits_per_min']:g}")


@suite.test("C-T7", "Route", requirement="C-R7")
def c_t7(t):
    t.not_implemented()


@suite.test("C-T8", "Maze change", requirement="C-R8")
def c_t8(t):
    t.not_implemented()


@suite.test("C-T9", "False pauses", requirement="C-R9")
def c_t9(t):
    t.not_implemented()


if __name__ == "__main__":
    suite.main()
