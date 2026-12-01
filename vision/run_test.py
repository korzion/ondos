"""Tests of C · Vision (design document C.9).

    python run_test.py --list
    python run_test.py <TEST-ID> [--input DIR]

Inputs are in fixtures/<TEST-ID>/. Each test prints PASS or FAIL for every check;
see shared/testing/runner.py for the helpers (check, load_json, play_fixture, observe, checklist).
"""
import math
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))  # repo root, for `import shared`

from shared.testing import TestSuite  # noqa: E402

suite = TestSuite(__file__)


@suite.test("C-T1", "Position accuracy", requirement="C-R1")
def c_t1(t):
    t.not_implemented()


# ------------------------------------------------------------ C-T2 / C-T9: a recorded game (IF-09)
LIVE_VISION_WRITER = "vision"  # a replayed line has the writer replay (IF-09), it does not count
PERCENT_95 = 0.95


def _recording_path(t, name: str) -> Path:
    """A name in the input folder, or a path from the repository root such as shared/samples/<game_id>.jsonl."""
    path = t.fixture_dir / name
    return path if path.exists() else Path(__file__).resolve().parents[1] / name


def _recording_lines(t, name: str) -> list[dict]:
    """The message lines of an IF-09 recording (the header line has no topic)."""
    import json

    path = _recording_path(t, name)
    lines = [json.loads(raw) for raw in path.read_text(encoding="utf-8").splitlines() if raw.strip()]
    return [line for line in lines if "topic" in line]


def _span_s(lines: list[dict]) -> float:
    """Time from the first to the last of these lines, by the Recorder's t_recv_s."""
    return lines[-1]["t_recv_s"] - lines[0]["t_recv_s"] if len(lines) > 1 else 0.0


def _nearest_rank(values: list[float], share: float) -> float:
    ordered = sorted(values)
    return ordered[max(0, math.ceil(share * len(ordered)) - 1)]


@suite.test("C-T2", "Delay", requirement="C-R2")
def c_t2(t):
    from shared import topics as T

    params = t.load_json("params.json")
    balls = [line for line in _recording_lines(t, params["recording"]) if line["topic"] == T.VISION_BALL]
    ages_ms = [line["msg"]["frame_age_ms"] for line in balls]
    not_live = sum(1 for line in balls if line["msg"]["writer"] != LIVE_VISION_WRITER)
    duration_s = _span_s(balls)
    if ages_ms:
        print(f"  {len(ages_ms)} vision/ball samples in {duration_s:.1f} s ({len(ages_ms) / max(duration_s, 1e-9):.1f} "
              f"per s), frame_age_ms mean {sum(ages_ms) / len(ages_ms):.1f}, 95th percentile "
              f"{_nearest_rank(ages_ms, PERCENT_95):.1f}, max {max(ages_ms):.1f}")
    t.check("the recording holds live Vision output", ages_ms and not_live == 0,
            f"{not_live} of {len(ages_ms)} vision/ball lines not written by {LIVE_VISION_WRITER}")
    t.check(f"the recording is at least {params['min_duration_s']:g} s long", duration_s >= params["min_duration_s"],
            f"{duration_s:.1f} s")
    too_old = [age for age in ages_ms if age >= params["max_frame_age_ms"]]
    t.check(f"every frame_age_ms below {params['max_frame_age_ms']:g} ms", ages_ms and not too_old,
            f"{len(too_old)} of {len(ages_ms)} at or above it"
            + (f", the oldest {max(too_old):.1f} ms" if too_old else ""))


@suite.test("C-T3", "Maze scan", requirement="C-R3")
def c_t3(t):
    t.not_implemented()


# ------------------------------------------------------------ C-T4
C_T4_FULL_TURN_DEG = 360.0
C_T4_ROLL_SPEED_MM_S = 50.0  # the rolling ball moves slowly; the exit decision does not use the speed
C_T4_HALF = 0.5  # the maze centre is half the maze size from its origin corner


def _load_c_t4_maze(t, maze_file: str):
    """Maze file of C-T4: a name in the input folder, or a path from the repository root."""
    from shared.mazes import MazeGrid

    path = t.path(maze_file)
    if not path.exists():
        path = Path(__file__).resolve().parents[1] / maze_file
    return MazeGrid.load(str(path))


# ASSUMPTION (#56): the design document does not say how the ball is moved. The test gives EventDetector the ball
# samples BallTracker would give, so the result depends only on the exit decision, not on the camera.
def _c_t4_ball(maze, distance_mm: float, angle_deg: float, is_visible: bool = True, is_predicted: bool = False,
               is_rolling_in: bool = False):
    """A ball sample at this distance from the exit marker centre, in this direction.

    It moves away from the marker centre, or towards it when is_rolling_in."""
    from vision.ball_state import BallState

    dx, dy = math.cos(math.radians(angle_deg)), math.sin(math.radians(angle_deg))
    x_mm, y_mm = maze.exit_x_mm + distance_mm * dx, maze.exit_y_mm + distance_mm * dy
    speed_mm_s = -C_T4_ROLL_SPEED_MM_S if is_rolling_in else C_T4_ROLL_SPEED_MM_S
    is_measured = is_visible and not is_predicted
    return BallState(x_mm=x_mm, y_mm=y_mm, vx_mm_s=speed_mm_s * dx, vy_mm_s=speed_mm_s * dy,
                     is_visible=is_visible, is_predicted=is_predicted,
                     meas_x_mm=x_mm if is_measured else None, meas_y_mm=y_mm if is_measured else None)


def _c_t4_is_on_exit(maze, sample) -> bool:
    """is_on_exit of one sample, from a new EventDetector with the default variables of Vision."""
    from vision.event_detector import EventDetector
    from vision.vision_variables import VisionVariables

    return EventDetector(VisionVariables.load()).update(sample, maze)[0]


def _check_c_t4_distance(t, maze, distance_mm: float, angles_deg: list[float], label: str) -> None:
    """The ball at this distance from the marker centre, in every direction: true exactly when it is on the marker."""
    expected = distance_mm <= maze.exit_radius_mm
    results = [_c_t4_is_on_exit(maze, _c_t4_ball(maze, distance_mm, angle_deg)) for angle_deg in angles_deg]
    correct = sum(result == expected for result in results)
    t.check(f"{label} ({distance_mm:g} mm from the centre): is_on_exit {str(expected).lower()}",
            correct == len(results), f"{correct} of {len(results)} directions")


def _c_t4_roll_in_distances_mm(outside_distance_mm: float, step_mm: float) -> list[float]:
    """Distances from the marker centre on the way in: from outside_distance_mm exactly to 0, every step_mm."""
    steps_before_centre = math.ceil(outside_distance_mm / step_mm)
    return [outside_distance_mm - i * step_mm for i in range(steps_before_centre)] + [0.0]


def _check_c_t4_roll(t, maze, outside_distance_mm: float, step_mm: float) -> None:
    """Method of C-R4: the ball rolls from next to the marker (on the side of the maze centre) onto it and back."""
    centre_x_mm = maze.origin_x_mm + C_T4_HALF * maze.cols * maze.cell_size_mm
    centre_y_mm = maze.origin_y_mm + C_T4_HALF * maze.rows * maze.cell_size_mm
    angle_deg = math.degrees(math.atan2(centre_y_mm - maze.exit_y_mm, centre_x_mm - maze.exit_x_mm))
    distances_in_mm = _c_t4_roll_in_distances_mm(outside_distance_mm, step_mm)
    path = ([(d, True) for d in distances_in_mm] +                      # rolling in, towards the marker centre
            [(d, False) for d in reversed(distances_in_mm[:-1])])        # rolling out again, away from it
    wrong = [round(d, 3) for d, is_rolling_in in path
             if _c_t4_is_on_exit(maze, _c_t4_ball(maze, d, angle_deg, is_rolling_in=is_rolling_in))
             != (d <= maze.exit_radius_mm)]
    t.check("ball rolled onto the marker and off again: is_on_exit true exactly while on the marker", not wrong,
            f"{len(path)} samples every {step_mm:g} mm, from {outside_distance_mm:g} mm"
            + (f", wrong at {wrong} mm" if wrong else ""))


@suite.test("C-T4", "Exit detection", requirement="C-R4")
def c_t4(t):
    params = t.load_json("params.json")
    maze = _load_c_t4_maze(t, params["maze_file"])
    print(f"  maze {maze.maze_id}: exit marker at ({maze.exit_x_mm:g}, {maze.exit_y_mm:g}) mm, "
          f"radius {maze.exit_radius_mm:g} mm")
    angles_deg = [i * C_T4_FULL_TURN_DEG / params["directions"] for i in range(params["directions"])]
    for distance_mm in params["distances_mm"]:
        _check_c_t4_distance(t, maze, distance_mm, angles_deg, "ball placed")
    outside_distance_mm = maze.exit_radius_mm + params["outside_mm"]
    outside_label = f"ball {params['outside_mm']:g} mm outside the marker"
    _check_c_t4_distance(t, maze, outside_distance_mm, angles_deg, outside_label)
    _check_c_t4_roll(t, maze, outside_distance_mm, params["roll_step_mm"])
    # IF-04: is_on_exit is false while the ball is predicted or not visible, even on the marker
    t.check("predicted ball on the marker: is_on_exit false",
            _c_t4_is_on_exit(maze, _c_t4_ball(maze, 0.0, 0.0, is_predicted=True)) is False)
    t.check("lost ball on the marker: is_on_exit false",
            _c_t4_is_on_exit(maze, _c_t4_ball(maze, 0.0, 0.0, is_visible=False)) is False)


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


HAND_PRESENT = "hand_present"  # the edit_state that pauses the game for a hand (IF-04)


def _largest_gap_s(times_s: list[float], start_s: float, end_s: float) -> float:
    """The longest time without one of these lines between start_s and end_s (the ends count too)."""
    edges = [start_s, *times_s, end_s]
    return max(later - earlier for earlier, later in zip(edges, edges[1:]))


@suite.test("C-T9", "False pauses", requirement="C-R9")
def c_t9(t):
    from collections import Counter

    from shared import topics as T

    params = t.load_json("params.json")
    lines = _recording_lines(t, params["recording"])
    edit_lines = [line for line in lines if line["topic"] == T.VISION_EDIT_STATE]
    duration_s = _span_s(lines)
    counts = Counter((line["msg"]["state"], line["msg"]["reason"]) for line in edit_lines)
    print(f"  {duration_s / 60:.1f} min recorded, {len(edit_lines)} vision/edit_state lines: "
          + ", ".join(f"{state}/{reason} {count}" for (state, reason), count in sorted(counts.items(), key=str)))
    t.check(f"the recording is at least {params['min_duration_s']:g} s long", duration_s >= params["min_duration_s"],
            f"{duration_s:.1f} s")
    gap_s = _largest_gap_s([line["t_recv_s"] for line in edit_lines], lines[0]["t_recv_s"], lines[-1]["t_recv_s"]) \
        if lines else float("inf")
    t.check("Vision published vision/edit_state the whole time", gap_s <= params["max_edit_state_gap_s"],
            f"longest gap {gap_s:.1f} s, at most {params['max_edit_state_gap_s']:g} s")
    hands = [line for line in edit_lines if line["msg"]["state"] == HAND_PRESENT]
    start_s = lines[0]["t_recv_s"] if lines else 0.0
    t.check("no hand_present", edit_lines and not hands,
            f"{len(hands)} hand_present lines" + (", first at " + ", ".join(
                f"{line['t_recv_s'] - start_s:.1f} s" for line in hands[:5]) if hands else ""))


if __name__ == "__main__":
    suite.main()
