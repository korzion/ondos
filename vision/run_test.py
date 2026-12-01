"""Tests of C · Vision (design document C.9).

    python run_test.py --list
    python run_test.py <TEST-ID> [--input DIR]

Inputs are in fixtures/<TEST-ID>/. Each test prints PASS or FAIL for every check;
see shared/testing/runner.py for the helpers (check, load_json, play_fixture, observe, checklist).
"""
import math
import operator
import sys
from pathlib import Path
from typing import Any, NamedTuple

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))  # repo root, for `import shared`

from shared.testing import TestSuite  # noqa: E402

suite = TestSuite(__file__)


# ------------------------------------------------------------ C-T1
C_T1_FIXTURE_DIR = Path(__file__).resolve().parent / "fixtures" / "C-T1"
C_T1_FIRST_RUN = 1
C_T1_MIN_POSITIONS = 9  # C-T1 names 9 known positions


class _CT1Inputs(NamedTuple):
    """Everything the runs share: the inputs, the sheet and the one calibrator and tracker."""

    params: dict
    sheet: dict
    positions_mm: dict[str, tuple[float, float]]
    simulate_clips: Any
    config: Any
    calibrator: Any
    tracker: Any


class _CT1Sample(NamedTuple):
    """One frame: its number, the time the test took the sample, the markers seen and the BallState."""

    frame_index: int
    t_s: float
    markers_found: int
    ball: Any


def _c_t1_input_errors() -> tuple:
    """Errors that a wrong or unreadable input, a value of the wrong type, an extreme value or a clip that cannot be
    played gives (ConfigError and JSONDecodeError are ValueErrors; OverflowError is an ArithmeticError)."""
    import cv2

    return KeyError, TypeError, ValueError, ArithmeticError, OSError, cv2.error


def _c_t1_error_text(error: Exception) -> str:
    return f"{type(error).__name__}: {' '.join(str(error).split())}"  # one line, so a long message stays readable


def _c_t1_is_number(value: object) -> bool:
    return isinstance(value, (int, float)) and not isinstance(value, bool) and math.isfinite(value)


def _c_t1_load_fixture_module(name: str) -> Any:
    """A script of C-T1 in the repository, loaded by its path. It is never taken from --input, so an edited input
    folder cannot run code."""
    import importlib.util

    spec = importlib.util.spec_from_file_location(name, C_T1_FIXTURE_DIR / f"{name}.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def _c_t1_check_params(params: object) -> None:
    """Raises ValueError (KeyError for a missing field) when params.json cannot be used."""
    if not isinstance(params, dict):
        raise ValueError("params.json must be a JSON object")
    for name in ("max_error_mm", "min_rate_hz", "ball_diameter_mm"):
        if not _c_t1_is_number(params[name]) or params[name] <= 0:
            raise ValueError(f"{name} must be a number above 0, got {params[name]!r}")
    if not isinstance(params["variables"], dict):
        raise ValueError("variables must be a JSON object")
    if not isinstance(params["runs"], list) or not params["runs"]:
        raise ValueError("runs must be a list with at least one run")


def _c_t1_positions_mm(sheet: dict) -> dict[str, tuple[float, float]]:
    """Known ball positions of the sheet by name; these are the expected values of the test."""
    positions_mm = {}
    for position in sheet["positions"]:
        name, x_mm, y_mm = position["name"], position["x_mm"], position["y_mm"]
        if name in positions_mm:
            raise ValueError(f"position name {name!r} is used twice in sheet.json")
        if not (_c_t1_is_number(x_mm) and _c_t1_is_number(y_mm)):
            raise ValueError(f"position {name!r} needs numbers for x_mm and y_mm")
        positions_mm[name] = (x_mm, y_mm)
    if len(positions_mm) < C_T1_MIN_POSITIONS:
        raise ValueError(f"C-T1 needs at least {C_T1_MIN_POSITIONS} known positions, "
                         f"sheet.json has {len(positions_mm)}")
    return positions_mm


def _c_t1_page_config(sheet: dict) -> Any:
    """Vision configuration with the plate of the sheet: the page and its 4 markers."""
    import dataclasses

    from vision.vision_config import MarkerConfig, load_vision_config

    markers = tuple(MarkerConfig(marker["id"], marker["centre_x_mm"], marker["centre_y_mm"])
                    for marker in sheet["markers"])
    return dataclasses.replace(
        load_vision_config(), plate_width_mm=sheet["page_width_mm"], plate_height_mm=sheet["page_height_mm"],
        marker_dictionary=sheet["marker_dictionary"], marker_size_mm=sheet["marker_size_mm"], markers=markers)


def _c_t1_variables(changes: dict) -> Any:
    """Vision variables: the defaults with the given ones changed. apply() skips a name or value it does not accept
    without an error, so the test reads every value back."""
    from vision.vision_variables import VisionVariables

    # The test gives the diameter with set_ball_diameter_mm, so a value in variables would be ignored.
    if "ball_diameter_mm" in changes:
        raise ValueError("ball_diameter_mm is set by the field of that name, not in variables")
    variables = VisionVariables.load()
    variables.apply(changes)
    for name, requested in changes.items():
        try:
            is_set = variables.get(name) == requested
        except KeyError:
            is_set = False
        if not is_set:
            raise ValueError(f"variable {name!r} cannot be set to {requested!r}")
    return variables


def _c_t1_read_inputs(t) -> _CT1Inputs:
    """Reads params.json and sheet.json into the inputs that all runs share."""
    from vision.ball_tracker import BallTracker
    from vision.board_calibrator import BoardCalibrator

    params = t.load_json("params.json")
    _c_t1_check_params(params)
    sheet = _c_t1_load_fixture_module("make_sheet").load_sheet(t.path("sheet.json"))
    positions_mm = _c_t1_positions_mm(sheet)
    config = _c_t1_page_config(sheet)
    variables = _c_t1_variables(params["variables"])
    calibrator = BoardCalibrator(config)
    tracker = BallTracker(variables, calibrator)
    tracker.set_ball_diameter_mm(params["ball_diameter_mm"])
    return _CT1Inputs(params, sheet, positions_mm, _c_t1_load_fixture_module("simulate_clips"), config, calibrator,
                      tracker)


def _c_t1_clip_path(t, name: object) -> Path:
    """A clip folder: a name in the input folder, a path from the repository root, or an absolute path."""
    if not isinstance(name, str):
        raise ValueError(f"clip must be a folder name or path, got {name!r}")
    path = t.fixture_dir / name
    return path if path.exists() else Path(__file__).resolve().parents[1] / name


def _c_t1_check_coverage(placements: list[dict], positions_mm: dict) -> None:
    """Raises ValueError unless the placements name every known position exactly once."""
    names = [placement["position"] for placement in placements]
    missing = [name for name in positions_mm if name not in names]
    repeated = sorted({name for name in names if names.count(name) > 1})
    if missing or repeated:
        raise ValueError(f"a run needs one placement for every position; missing: {', '.join(missing) or 'none'}; "
                         f"used more than once: {', '.join(repeated) or 'none'}")


def _c_t1_check_placements(placements: object, positions_mm: dict) -> None:
    """Raises ValueError when the placements are not a list of known positions with a valid frame range."""
    if not isinstance(placements, list) or not placements:
        raise ValueError("placements must be a list with at least one placement")
    for placement in placements:
        if not isinstance(placement, dict):
            raise ValueError(f"a placement must be a JSON object, got {placement!r}")
        if placement["position"] not in positions_mm:
            raise ValueError(f"position {placement['position']!r} is not in sheet.json")
        first_frame, last_frame = placement["first_frame"], placement["last_frame"]
        if not all(isinstance(frame, int) and not isinstance(frame, bool) and frame >= 0
                   for frame in (first_frame, last_frame)):
            raise ValueError(f"{placement['position']}: first_frame and last_frame must be integers of 0 or more")
        if first_frame > last_frame:
            raise ValueError(f"{placement['position']}: first_frame {first_frame} is after last_frame {last_frame}")
    _c_t1_check_coverage(placements, positions_mm)


# ASSUMPTION (#53): the design document does not say how a clip is given or how the known positions are told. A run
# is one clip folder and a list of placements (position name, first and last frame of the ball at rest). Until a clip
# is recorded on the real plate, a run is simulated: simulate_clips.py writes the clip and gives the placements.
def _c_t1_run_clip(t, inputs: _CT1Inputs, run: object, clip_dir: Path, is_first_run: bool
                   ) -> tuple[Path, list[dict]]:
    """Clip folder and placements of a run: a simulated clip written to clip_dir, or a recorded one."""
    if not isinstance(run, dict):
        raise ValueError(f"a run must be a JSON object, got {run!r}")
    if ("simulation" in run) == ("clip" in run):
        raise ValueError("a run needs exactly one of 'simulation' and 'clip'")
    if "clip" in run:
        placements = run["placements"]
        _c_t1_check_placements(placements, inputs.positions_mm)
        return _c_t1_clip_path(t, run["clip"]), placements
    simulation = run["simulation"]
    if not isinstance(simulation, dict):
        raise ValueError("simulation must be a JSON object")
    inputs.simulate_clips.check_simulation(simulation)
    if is_first_run and (simulation["tilt_x_deg"] != 0 or simulation["tilt_y_deg"] != 0):
        raise ValueError("the first run must be the flat plate: calibrate_camera runs on its first frame")
    placements = inputs.simulate_clips.simulate_clip(inputs.sheet, simulation, inputs.params["ball_diameter_mm"],
                                                     clip_dir)
    _c_t1_check_placements(placements, inputs.positions_mm)
    return clip_dir, placements


def _c_t1_calibrate(calibrator: Any, frame: Any) -> tuple[bool, str]:
    """calibrate_camera on a frame: whether it worked and the detail text."""
    from vision.board_calibrator import NotCalibratedError

    try:
        reprojection_error_mm, camera_height_mm = calibrator.calibrate(frame)
    except NotCalibratedError as error:
        return False, str(error)
    return True, f"reprojection error {reprojection_error_mm:.2f} mm, camera height {camera_height_mm:.0f} mm"


# ASSUMPTION (#53): calibrate_camera runs on the first frame of the first run, so the first run must be the flat plate.
# ASSUMPTION (#53): the test does not start VisionNode or a broker. It gives each frame to BoardCalibrator and
# BallTracker in the order of VisionNode._process_frame, like the other C tests that need no other module.
def _c_t1_play(inputs: _CT1Inputs, clip_dir: Path, is_first_run: bool
               ) -> tuple[list[_CT1Sample], tuple[bool, str] | None] | None:
    """Plays a clip through the calibrator and the tracker: its samples and, for the first run, the result of
    calibrate_camera; None if the clip cannot be opened."""
    from shared.bus import now_s
    from vision.frame_grabber import FrameGrabber

    config = inputs.config
    grabber = FrameGrabber(config.frame_width_px, config.frame_height_px, config.camera_fps_hz)
    samples, calibration = [], None
    try:
        if not grabber.open_clip(clip_dir):
            return None
        while (frame_and_time := grabber.read()) is not None:
            frame, t_arrival_s = frame_and_time
            if is_first_run and not samples:
                calibration = _c_t1_calibrate(inputs.calibrator, frame)
            inputs.calibrator.update(frame)
            ball = inputs.tracker.update(frame, t_arrival_s)
            samples.append(_CT1Sample(len(samples), now_s(), inputs.calibrator.markers_found, ball))
    finally:
        grabber.close()
    return samples, calibration


def _c_t1_in_range(samples: list[_CT1Sample], placement: dict) -> list[_CT1Sample]:
    return [sample for sample in samples if placement["first_frame"] <= sample.frame_index <= placement["last_frame"]]


# ASSUMPTION (#53): edit_state is not looked at. A hand that places the ball makes it hand_present, which C-T1 expects;
# only the frames in which the ball rests count, and in them only the samples that are visible and not predicted.
def _c_t1_seen_samples(samples: list[_CT1Sample]) -> list[_CT1Sample]:
    return [sample for sample in samples if sample.ball.is_visible and not sample.ball.is_predicted]


# ASSUMPTION (#53): the position compared is the filtered x_mm, y_mm that Vision publishes on vision/ball; the error of
# a position is the largest error of its samples.
def _c_t1_error_mm(seen: list[_CT1Sample], position_mm: tuple[float, float]) -> float:
    """Largest distance of the reported ball position from the known one; infinity if the ball was not seen."""
    if not seen:
        return math.inf
    return max(math.hypot(sample.ball.x_mm - position_mm[0], sample.ball.y_mm - position_mm[1]) for sample in seen)


# ASSUMPTION (#53): the rate is measured from the moments the test takes the samples (the clip plays in real time):
# the samples seen, minus one, over the time from the first to the last frame of the placement. Lost frames count in
# the time, so they lower the rate, and so does processing that is slower than the frames.
def _c_t1_rate_hz(in_range: list[_CT1Sample]) -> float:
    """Seen samples per second over a placement; 0 for fewer than 2 frames, fewer than 2 seen samples or no time."""
    if len(in_range) < 2:
        return 0.0
    seen_count = len(_c_t1_seen_samples(in_range))
    if seen_count < 2:
        return 0.0
    duration_s = in_range[-1].t_s - in_range[0].t_s
    if duration_s <= 0:
        return 0.0
    return (seen_count - 1) / duration_s


def _c_t1_error_text_mm(error_mm: float) -> str:
    return "not seen" if math.isinf(error_mm) else f"{error_mm:.2f}"


def _c_t1_error_detail(errors_mm: list[tuple[str, float]], max_error_mm: float) -> str:
    """Worst position first with the limit, then the other positions."""
    worst_name, worst_error_mm = max(errors_mm, key=operator.itemgetter(1))
    if math.isinf(worst_error_mm):
        head = f"not seen at {worst_name}"
    else:
        head = f"worst {worst_error_mm:.2f} mm at {worst_name}"
    others = ", ".join(f"{name} {_c_t1_error_text_mm(error_mm)}" for name, error_mm in errors_mm if name != worst_name)
    if not others:
        return f"{head} (at most {max_error_mm:g} mm)"
    return f"{head} (at most {max_error_mm:g} mm); {others}"


def _check_c_t1_markers(t, run_name: str, in_range: list[list[_CT1Sample]], marker_count: int) -> None:
    frames = [sample for samples in in_range for sample in samples]
    complete = sum(sample.markers_found == marker_count for sample in frames)
    t.check(f"{run_name}: the {marker_count} markers are seen while the ball rests",
            bool(frames) and complete == len(frames), f"{complete} of {len(frames)} frames")


def _check_c_t1_error(t, run_name: str, errors_mm: list[tuple[str, float]], max_error_mm: float) -> None:
    is_ok = all(error_mm <= max_error_mm for _, error_mm in errors_mm)
    t.check(f"{run_name}: position error at the {len(errors_mm)} positions", is_ok,
            _c_t1_error_detail(errors_mm, max_error_mm))


def _check_c_t1_rate(t, run_name: str, rates_hz: list[tuple[str, float]], min_rate_hz: float) -> None:
    lowest_name, lowest_hz = min(rates_hz, key=operator.itemgetter(1))
    t.check(f"{run_name}: ball samples per second", lowest_hz >= min_rate_hz,
            f"lowest {lowest_hz:.1f} Hz at {lowest_name} (at least {min_rate_hz:g} Hz)")


def _c_t1_run_name(run: object, number: int) -> str:
    return str(run["name"]) if isinstance(run, dict) and "name" in run else f"run {number}"


def _check_c_t1_run(t, inputs: _CT1Inputs, run: object, number: int, clip_dir: Path) -> None:
    """The checks of one run; a run that cannot be read, opened or played gives one failed check."""
    run_name = _c_t1_run_name(run, number)
    is_first_run = number == C_T1_FIRST_RUN
    try:
        clip_path, placements = _c_t1_run_clip(t, inputs, run, clip_dir, is_first_run)
    except _c_t1_input_errors() as error:
        t.check(f"{run_name}: the run can be read", False, _c_t1_error_text(error))
        return
    try:
        played = _c_t1_play(inputs, clip_path, is_first_run)
    except _c_t1_input_errors() as error:
        t.check(f"{run_name}: the clip can be played", False, _c_t1_error_text(error))
        return
    if played is None:
        t.check(f"{run_name}: the clip can be opened", False, f"cannot read the clip in {clip_path}")
        return
    samples, calibration = played
    if calibration is not None:
        t.check(f"{run_name}: calibrate_camera on the first frame", *calibration)
    in_range = [_c_t1_in_range(samples, placement) for placement in placements]
    names = [placement["position"] for placement in placements]
    _check_c_t1_markers(t, run_name, in_range, len(inputs.config.markers))
    _check_c_t1_error(t, run_name, [(name, _c_t1_error_mm(_c_t1_seen_samples(frames), inputs.positions_mm[name]))
                                    for name, frames in zip(names, in_range)], inputs.params["max_error_mm"])
    _check_c_t1_rate(t, run_name, [(name, _c_t1_rate_hz(frames)) for name, frames in zip(names, in_range)],
                     inputs.params["min_rate_hz"])


@suite.test("C-T1", "Position accuracy", requirement="C-R1")
def c_t1(t):
    import tempfile

    try:
        inputs = _c_t1_read_inputs(t)
    except _c_t1_input_errors() as error:
        t.check("params.json and sheet.json can be read", False, _c_t1_error_text(error))
        return
    if inputs.params["variables"]:
        print(f"  Vision variables changed from their defaults: {inputs.params['variables']}")
    with tempfile.TemporaryDirectory() as folder:
        for number, run in enumerate(inputs.params["runs"], start=C_T1_FIRST_RUN):
            _check_c_t1_run(t, inputs, run, number, Path(folder) / inputs.simulate_clips.RUN_FOLDER.format(number))


@suite.test("C-T2", "Delay", requirement="C-R2")
def c_t2(t):
    t.not_implemented()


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


# ------------------------------------------------------------ C-T7
C_T7_AT_REST_MM_S = 0.0  # the route does not use the speed of the ball
C_T7_POSITION_TOLERANCE_MM = 1e-6  # the expected points are written with a few decimals
# The wall flags of the maze file format, written here so that the fit check does not depend on the planning code.
# Each entry is (wall flag, row step, col step), in the order N, E, S, W.
C_T7_NEIGHBOURS = ((1, 1, 0), (2, 0, 1), (4, -1, 0), (8, 0, -1))
C_T7_NO_PATH_STEPS = -1  # plan/distance_map: no path from this cell to the exit
C_T7_STATUS_VALID = "valid"  # plan/route
C_T7_STATUS_NO_PATH = "no_path"
C_T7_STATUS_INVALID = "invalid"


# ASSUMPTION (#59): the design document does not give the format of an expected file. `steps` is written with the
# values of plan/distance_map and every route with the fields of plan/route, for a ball at a given position.
def _c_t7_parse_expected(expected: dict) -> dict:
    """The expected file with its routes in the shape of _c_t7_route_fields; a missing field raises KeyError."""
    routes = []
    for route in expected["routes"]:
        cell = route["ball_cell"]
        routes.append({"x_mm": _c_t7_mm(route["x_mm"]), "y_mm": _c_t7_mm(route["y_mm"]), "status": route["status"],
                       "ball_cell": None if cell is None else (cell["row"], cell["col"]),
                       "target_points_mm": [(_c_t7_mm(x_mm), _c_t7_mm(y_mm))
                                            for x_mm, y_mm in route["target_points_mm"]],
                       "distance_to_exit_cells": route["distance_to_exit_cells"]})
    return {"maze_id": expected["maze_id"], "steps": expected["steps"], "routes": routes}


def _c_t7_mm(value) -> float:
    """A coordinate of an expected file; TypeError when it is not a finite number (the planner would raise on it)."""
    if isinstance(value, bool) or not isinstance(value, (int, float)) or not math.isfinite(value):
        raise TypeError(f"{value!r} is not a coordinate in mm")
    return float(value)


def _c_t7_read(t, entry: dict):
    """The maze and the parsed expected file of one params entry."""
    from shared.mazes import MazeGrid

    maze = MazeGrid.load(str(t.path(entry["maze_file"])))
    return maze, _c_t7_parse_expected(t.load_json(entry["expected_file"]))


def _c_t7_open_neighbours(maze, cell: tuple[int, int]) -> list[tuple[int, int]]:
    """The cells next to this one with no wall between them; the maze is valid, so its outer borders are closed."""
    row, col = cell
    return [(row + row_step, col + col_step) for flag, row_step, col_step in C_T7_NEIGHBOURS
            if not maze.walls[row][col] & flag]


def _c_t7_cell_problem(maze, steps: list[list[int]], cell: tuple[int, int]) -> str | None:
    """The first rule of a distance map that this cell breaks, or None."""
    row, col = cell
    value = steps[row][col]
    neighbour_values = [steps[r][c] for r, c in _c_t7_open_neighbours(maze, cell)]
    reachable_values = [n for n in neighbour_values if n >= 0]
    if value < C_T7_NO_PATH_STEPS:
        return f"cell ({row}, {col}) is {value}, less than {C_T7_NO_PATH_STEPS}"
    if (cell == maze.exit_cell) != (value == 0):
        return f"cell ({row}, {col}) is {value}; only the exit cell {maze.exit_cell} is 0"
    if value > 0 and (not reachable_values or min(reachable_values) != value - 1):
        nearest = min(reachable_values) if reachable_values else "none with a path"
        return f"cell ({row}, {col}) is {value}, but its nearest open neighbour is {nearest}, not {value - 1}"
    if value == C_T7_NO_PATH_STEPS and reachable_values:
        return f"cell ({row}, {col}) is {C_T7_NO_PATH_STEPS}, but an open neighbour has a path"
    return None


def _c_t7_is_whole_number(value) -> bool:
    return isinstance(value, int) and not isinstance(value, bool)


def _c_t7_is_steps_grid(maze, steps) -> bool:
    return (isinstance(steps, list) and len(steps) == maze.rows
            and all(isinstance(row, list) and len(row) == maze.cols and all(map(_c_t7_is_whole_number, row))
                    for row in steps))


def _c_t7_is_cell_in_grid(maze, cell: tuple) -> bool:
    row, col = cell
    return _c_t7_is_whole_number(row) and _c_t7_is_whole_number(col) and 0 <= row < maze.rows and 0 <= col < maze.cols


def _c_t7_same_point(got: tuple[float, float], expected: tuple[float, float]) -> bool:
    return all(math.isclose(g, e, rel_tol=0.0, abs_tol=C_T7_POSITION_TOLERANCE_MM) for g, e in zip(got, expected))


def _c_t7_first_points(maze, steps: list[list[int]], cell: tuple[int, int]) -> list[tuple[float, float]]:
    """Where a route from this cell may start: the exit marker, or the centre of an open neighbour one step nearer."""
    row, col = cell
    if steps[row][col] == 0:
        return [(maze.exit_x_mm, maze.exit_y_mm)]
    nearer = steps[row][col] - 1
    return [maze.cell_centre_mm(r, c) for r, c in _c_t7_open_neighbours(maze, cell) if steps[r][c] == nearer]


def _c_t7_no_points_problem(route: dict, status: str) -> str | None:
    """The first way a route without target points breaks its rules, or None."""
    if route["status"] != status:
        return f"status is {route['status']!r}, but it must be {status!r}"
    if route["target_points_mm"]:
        return f"status is {status!r}, but there are target points"
    if route["distance_to_exit_cells"] is not None:
        return f"status is {status!r}, but distance_to_exit_cells is {route['distance_to_exit_cells']}"
    return None


# Which of two equally near neighbours comes first (N, E, S, W) is the rule of the planner: the "routes" check has it.
def _c_t7_valid_route_problem(maze, steps: list[list[int]], route: dict, cell: tuple[int, int]) -> str | None:
    """The first way a route from a cell with a path breaks its rules, or None; only the first point is checked."""
    row, col = cell
    value = steps[row][col]
    if route["status"] != C_T7_STATUS_VALID:
        return f"status is {route['status']!r}, but steps[{row}][{col}] is {value}"
    if route["distance_to_exit_cells"] != value:
        return f"distance_to_exit_cells is {route['distance_to_exit_cells']!r}, but steps[{row}][{col}] is {value}"
    points = route["target_points_mm"]
    if not points:
        return "there is no target point"
    if not any(_c_t7_same_point(points[0], first) for first in _c_t7_first_points(maze, steps, cell)):
        return f"the first target point {points[0]} is not the next point towards the exit from steps[{row}][{col}]"
    return None


def _c_t7_route_cell_problem(maze, steps: list[list[int]], route: dict) -> str | None:
    cell = route["ball_cell"]
    if cell is None:
        return _c_t7_no_points_problem(route, C_T7_STATUS_INVALID)
    if not _c_t7_is_cell_in_grid(maze, cell):
        return f"ball_cell {cell} is not a cell of the grid"
    if steps[cell[0]][cell[1]] == C_T7_NO_PATH_STEPS:
        return _c_t7_no_points_problem(route, C_T7_STATUS_NO_PATH)
    return _c_t7_valid_route_problem(maze, steps, route, cell)


def _c_t7_route_problem(maze, steps: list[list[int]], route: dict) -> str | None:
    """Why an expected route does not belong to the distance map, or None."""
    problem = _c_t7_route_cell_problem(maze, steps, route)
    return f"route at ({route['x_mm']:g}, {route['y_mm']:g}) mm: {problem}" if problem else None


# The rules below are checked here and not by the planning helper of shared/mazes, so the test decides itself
# whether an expected file belongs to its maze (shared/testing/README.md: the expected result is not the module's).
# They cover the distance map and, against it, the distance and the first point of every route.
def _c_t7_fit_problem(maze, expected: dict) -> str | None:
    """Why the expected file does not belong to the maze file, or None when it fits."""
    if expected["maze_id"] != maze.maze_id:
        return f"the expected file is for maze {expected['maze_id']!r}"
    steps = expected["steps"]
    if not _c_t7_is_steps_grid(maze, steps):
        return f"steps is not a {maze.rows} x {maze.cols} grid of whole numbers"
    for row in range(maze.rows):
        for col in range(maze.cols):
            problem = _c_t7_cell_problem(maze, steps, (row, col))
            if problem:
                return problem
    for route in expected["routes"]:
        problem = _c_t7_route_problem(maze, steps, route)
        if problem:
            return problem
    return None


def _c_t7_distance_map_detail(planner_steps, expected_steps: list[list[int]]) -> str:
    cells = [(row, col) for row in range(len(expected_steps)) for col in range(len(expected_steps[row]))]
    if planner_steps is None:
        return "the planner gave no distance map"
    different = [(row, col) for row, col in cells if planner_steps[row][col] != expected_steps[row][col]]
    if different:
        row, col = different[0]
        return (f"{len(different)} cells differ; first ({row}, {col}): expected {expected_steps[row][col]}, "
                f"got {planner_steps[row][col]}")
    unreachable = sum(expected_steps[row][col] == C_T7_NO_PATH_STEPS for row, col in cells)
    return f"{len(cells)} cells, {unreachable} cannot reach the exit"


def _c_t7_ball_at(x_mm: float, y_mm: float):
    """A visible ball at rest, measured at this position."""
    from vision.ball_state import BallState

    return BallState(x_mm, y_mm, C_T7_AT_REST_MM_S, C_T7_AT_REST_MM_S, True, False, x_mm, y_mm)


def _c_t7_route_fields(route) -> dict:
    """The fields of a Route that the expected file gives."""
    return {"status": route.status, "ball_cell": route.ball_cell,
            "target_points_mm": [tuple(point) for point in route.target_points_mm],
            "distance_to_exit_cells": route.distance_to_exit_cells}


def _c_t7_same_route(got: dict, expected: dict) -> bool:
    if any(got[name] != expected[name] for name in ("status", "ball_cell", "distance_to_exit_cells")):
        return False
    if len(got["target_points_mm"]) != len(expected["target_points_mm"]):
        return False
    return all(math.isclose(g, e, rel_tol=0.0, abs_tol=C_T7_POSITION_TOLERANCE_MM)
               for got_point, expected_point in zip(got["target_points_mm"], expected["target_points_mm"])
               for g, e in zip(got_point, expected_point))


def _check_c_t7_routes(t, planner, maze, expected_routes: list[dict]) -> None:
    """The planner's route for a ball at every expected position."""
    if not expected_routes:  # nothing to compare would pass without trying the planner
        t.check(f"maze {maze.maze_id}: routes", False, "the expected file has no routes")
        return
    fields = ("status", "ball_cell", "target_points_mm", "distance_to_exit_cells")
    wrong = []
    for expected in expected_routes:
        got = _c_t7_route_fields(planner.route(_c_t7_ball_at(expected["x_mm"], expected["y_mm"])))
        if not _c_t7_same_route(got, expected):
            wrong.append((expected, got))
    statuses = ", ".join(f"{sum(r['status'] == status for r in expected_routes)} {status}"
                         for status in (C_T7_STATUS_VALID, C_T7_STATUS_NO_PATH, C_T7_STATUS_INVALID))
    detail = f"{len(expected_routes) - len(wrong)} of {len(expected_routes)} routes match ({statuses})"
    if wrong:
        expected, got = wrong[0]
        detail += (f"; first at ({expected['x_mm']:g}, {expected['y_mm']:g}) mm: expected "
                   f"{ {name: expected[name] for name in fields} }, got {got}")
    t.check(f"maze {maze.maze_id}: routes", not wrong, detail)


def _check_c_t7_no_path(t, planner, maze, expected_steps: list[list[int]]) -> bool:
    """A ball on the start cell of a maze whose start cannot reach the exit gets no_path; False when not checked."""
    if maze.start_cell is None or expected_steps[maze.start_cell[0]][maze.start_cell[1]] != C_T7_NO_PATH_STEPS:
        return False
    route = planner.route(_c_t7_ball_at(*maze.cell_centre_mm(*maze.start_cell)))
    t.check(f"maze {maze.maze_id} has no path from the start cell: status {C_T7_STATUS_NO_PATH}",
            route.status == C_T7_STATUS_NO_PATH, f"got {route.status}")
    return True


# ASSUMPTION (#59): the design document does not say which ball positions are tried. Every position in the expected
# file is tried: the centre of every cell and a few special points (off centre, on a cell border, outside the grid).
# The ball is visible and at rest, and a route point matches within C_T7_POSITION_TOLERANCE_MM.
def _check_c_t7_maze(t, entry: dict) -> bool:
    """All checks of one maze; True when the no-path check was made."""
    from shared.interfaces import ValidationError
    from vision.path_planner import PathPlanner

    try:
        maze, expected = _c_t7_read(t, entry)
    except (OSError, ValidationError, KeyError, TypeError, ValueError) as error:  # a bad file is one failed check
        name = entry.get("maze_file", entry) if isinstance(entry, dict) else entry
        t.check(f"{name} and its expected file can be read", False, f"{type(error).__name__}: {error}")
        return False
    if not maze.validate():
        t.check(f"maze {maze.maze_id} is a valid maze", False, "see the warning above")
        return False
    problem = _c_t7_fit_problem(maze, expected)
    t.check(f"maze {maze.maze_id}: the expected file fits the maze file", problem is None, problem or "")
    if problem:
        return False  # the planner is not judged with a file that does not belong to this maze
    planner = PathPlanner()
    steps = planner.build(maze)
    t.check(f"maze {maze.maze_id}: distance map", steps == expected["steps"],
            _c_t7_distance_map_detail(steps, expected["steps"]))
    _check_c_t7_routes(t, planner, maze, expected["routes"])
    return _check_c_t7_no_path(t, planner, maze, expected["steps"])


@suite.test("C-T7", "Route", requirement="C-R7")
def c_t7(t):
    try:
        entries = list(t.load_json("params.json")["mazes"])
    except (KeyError, TypeError, ValueError) as error:  # broken JSON or no list of mazes
        t.check("params.json can be read", False, f"{type(error).__name__}: {error}")
        return
    no_path_mazes = 0
    for entry in entries:
        no_path_mazes += _check_c_t7_maze(t, entry)
    detail = (f"{no_path_mazes} in the list" if no_path_mazes
              else "none: add a maze whose start cell has -1 in steps (C-R7: one maze without a path)")
    t.check("the list has a maze without a path from its start cell", no_path_mazes > 0, detail)


@suite.test("C-T8", "Maze change", requirement="C-R8")
def c_t8(t):
    t.not_implemented()


@suite.test("C-T9", "False pauses", requirement="C-R9")
def c_t9(t):
    t.not_implemented()


if __name__ == "__main__":
    suite.main()
