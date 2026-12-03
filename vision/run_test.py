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
from vision.tests.input_fields import (InputError, is_number, number, number_range, numbers, whole_number,  # noqa: E402
                                       whole_numbers)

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
        if not is_number(params[name]) or params[name] <= 0:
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
        if not (is_number(x_mm) and is_number(y_mm)):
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
    """Vision variables: the defaults with the given ones changed; every change must be taken as given."""
    # The test gives the diameter with set_ball_diameter_mm, so a value in variables would be ignored.
    if "ball_diameter_mm" in changes:
        raise ValueError("ball_diameter_mm is set by the field of that name, not in variables")
    return _vision_variables(changes)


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
        if not isinstance(run["clip"], str):
            raise ValueError(f"clip must be a folder name or path, got {run['clip']!r}")
        return _input_path(t, run["clip"]), placements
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


# ------------------------------------------------------------ C-T2: a recorded game (IF-09)
LIVE_VISION_WRITER = "vision"  # a replayed line has the writer replay (IF-09), it does not count
PERCENT_95 = 0.95
C_T2_RECORDING_START_S = 1796155200.0  # Unix time of the first line of the synthetic recording
C_T2_BALL_STEP_MM = 0.5  # the synthetic ball wanders this much per frame


def _c_t2_recording_lines(t, name: str) -> list[dict]:
    """The message lines of an IF-09 recording (the header line has no topic)."""
    import json

    raw_lines = _input_path(t, name).read_text(encoding="utf-8").splitlines()
    return [line for line in (json.loads(raw) for raw in raw_lines if raw.strip()) if "topic" in line]


# ASSUMPTION (#54): until a game is recorded with the camera, the recording is synthetic: vision/ball at fps_hz for
# duration_s with frame_age_ms drawn from frame_age_ms (a range), made at test time from the seed.
def _c_t2_synthetic_lines(synthetic: dict) -> list[dict]:
    import random

    from shared import topics as T
    from shared.interfaces import validate

    rng = random.Random(synthetic["seed"])
    low_ms, high_ms = synthetic["frame_age_ms"]
    lines, x_mm, y_mm = [], 0.0, 0.0
    for seq in range(round(synthetic["duration_s"] * synthetic["fps_hz"]) + 1):
        x_mm += rng.uniform(-C_T2_BALL_STEP_MM, C_T2_BALL_STEP_MM)
        y_mm += rng.uniform(-C_T2_BALL_STEP_MM, C_T2_BALL_STEP_MM)
        t_s = C_T2_RECORDING_START_S + seq / synthetic["fps_hz"]
        msg = {"timestamp_s": t_s, "seq": seq, "version": 1, "writer": LIVE_VISION_WRITER, "x_mm": x_mm, "y_mm": y_mm,
               "vx_mm_s": 0.0, "vy_mm_s": 0.0, "is_visible": True, "is_predicted": False, "is_on_exit": False,
               "frame_age_ms": rng.uniform(low_ms, high_ms), "meas_x_mm": x_mm, "meas_y_mm": y_mm}
        validate(T.VISION_BALL, msg)
        lines.append({"t_recv_s": t_s, "topic": T.VISION_BALL, "msg": msg})
    return lines


def _c_t2_read_inputs(t) -> dict:
    from shared import topics as T

    params = t.load_json("params.json")
    max_age_ms = number(params, "max_frame_age_ms", minimum=0.0)
    min_duration_s = number(params, "min_duration_s", minimum=0.0)
    synthetic = params["synthetic"]
    if params["recording"] is None:
        if synthetic is None:
            raise InputError("recording and synthetic are both null: there is nothing to check")
        whole_number(synthetic, "seed", 0)
        number(synthetic, "duration_s", minimum=0.0)
        number(synthetic, "fps_hz", minimum=1.0)
        number_range(synthetic, "frame_age_ms")
        lines, source = _c_t2_synthetic_lines(synthetic), "synthetic recording"
    else:
        lines, source = _c_t2_recording_lines(t, params["recording"]), params["recording"]
    balls = [line for line in lines if line["topic"] == T.VISION_BALL]
    return {"balls": balls, "source": source, "max_frame_age_ms": max_age_ms, "min_duration_s": min_duration_s}


@suite.test("C-T2", "Delay", requirement="C-R2")
def c_t2(t):
    inputs = _checked_inputs(t, lambda: _c_t2_read_inputs(t), lambda inputs: inputs["source"])
    if inputs is None:
        return
    balls = inputs["balls"]
    ages_ms = [line["msg"]["frame_age_ms"] for line in balls]
    not_live = sum(1 for line in balls if line["msg"]["writer"] != LIVE_VISION_WRITER)
    duration_s = balls[-1]["t_recv_s"] - balls[0]["t_recv_s"] if balls else 0.0
    if ages_ms:
        rate = f", {len(ages_ms) / duration_s:.1f} per s" if duration_s > 0 else ""
        ordered = sorted(ages_ms)
        p95 = ordered[max(0, math.ceil(PERCENT_95 * len(ordered)) - 1)]  # nearest rank
        print(f"  {len(ages_ms)} vision/ball samples in {duration_s:.1f} s{rate}, frame_age_ms mean "
              f"{sum(ages_ms) / len(ages_ms):.1f}, 95th percentile {p95:.1f}, max {max(ages_ms):.1f}")
    t.check("the recording holds live Vision output", bool(ages_ms) and not_live == 0,
            f"{not_live} of {len(ages_ms)} vision/ball lines not written by {LIVE_VISION_WRITER}")
    t.check(f"the recording is at least {inputs['min_duration_s']:g} s long", duration_s >= inputs["min_duration_s"],
            f"{duration_s:.1f} s")
    too_old = [age for age in ages_ms if age >= inputs["max_frame_age_ms"]]
    t.check(f"every frame_age_ms below {inputs['max_frame_age_ms']:g} ms", bool(ages_ms) and not too_old,
            f"{len(too_old)} of {len(ages_ms)} at or above it"
            + (f", the oldest {max(too_old):.1f} ms" if too_old else ""))


# ------------------------------------------------------------ inputs of the clip tests (C-T3, C-T4, C-T5, C-T6)
INPUTS_CHECK = "inputs: params.json and the files it names can be used"
READ_MAZE_COMMAND = {"cmd": "read_maze", "mode": None, "file": None, "speed": None}  # cs/command fields
PATH_SEPARATORS = ("/", "\\")  # both, so a name is checked the same way on Windows and Linux
NOT_FOLDER_NAMES = ("", ".", "..")


def _input_path(t, name: str) -> Path:
    """A name in the input folder, or a path from the repository root such as shared/mazes/demo.json."""
    path = t.fixture_dir / name
    return path if path.exists() else Path(__file__).resolve().parents[1] / name


def _is_folder_name(name) -> bool:
    """A clip name is a folder in the input (or the temporary) folder, never a path out of it ("../x")."""
    return (isinstance(name, str) and name not in NOT_FOLDER_NAMES
            and not any(separator in name for separator in PATH_SEPARATORS))


# The synthetic clips are drawn on the team's maze sheet from before the plate was printed (markers outside the maze,
# the exit in a corner cell), not on the real plate of vision/config/vision_config.json, which has a marker there.
SYNTHETIC_PLATE_CONFIG = Path(__file__).resolve().parent / "tests" / "synthetic_plate_config.json"


def _synthetic_plate_config():
    """The Vision configuration of the plate that the synthetic clips are drawn on."""
    from vision.vision_config import load_vision_config

    return load_vision_config(SYNTHETIC_PLATE_CONFIG)


def _vision_config(t, name: str | None):
    """The Vision configuration of the input: vision/config/vision_config.json for null."""
    from vision.vision_config import load_vision_config

    if name is None:
        return load_vision_config()
    if not isinstance(name, str):
        raise InputError(f"vision_config must be a file name or null, got {name!r}")
    return load_vision_config(_input_path(t, name))


def _vision_variables(changes: dict):
    """Vision's control variables with the changes of the input. Every change must be taken as given: VisionVariables
    ignores an unknown name and clamps a value, so a typo or a value out of range would go unseen."""
    from vision.vision_variables import VisionVariables

    if not isinstance(changes, dict):
        raise InputError(f"variables must be an object of Vision variables, got {changes!r}")
    variables = VisionVariables.load()
    variables.apply(changes)
    for name, requested in changes.items():
        try:
            used = variables.get(name)
        except KeyError:
            raise InputError(f"variables: {name!r} is not a Vision variable") from None
        if used != requested:
            raise InputError(f"variables: {name} = {requested!r} is not taken, Vision uses {used!r}")
    return variables


def _checked_inputs(t, read, summary):
    """read(); one passed check with summary(inputs), or one failed check (and None) for an input that cannot be
    used: broken JSON, a missing field, a wrong type, a file that cannot be read."""
    from shared.interfaces import ValidationError

    try:
        inputs = read()
    except (InputError, KeyError, TypeError, ValueError, IndexError, OSError, ValidationError) as exc:
        problem = f"missing field {exc}" if isinstance(exc, KeyError) else f"{type(exc).__name__}: {exc}"
        t.check(INPUTS_CHECK, False, problem)
        return None
    t.check(INPUTS_CHECK, True, summary(inputs))
    return inputs


class _FrameBus:
    """The bus of VisionNode while a clip plays: keeps what it publishes, each with the index of the frame that was
    being processed (the frames the grabber has given so far, minus one). EditMonitor publishes from its own thread,
    so each message and its frame are kept in one list append, which is atomic."""

    def __init__(self, grabber) -> None:
        from vision.tests.clip_helpers import RecordingBus

        self._bus = RecordingBus()
        self._grabber = grabber
        self._published: list[tuple[str, dict | bytes, int]] = []  # (topic, message, frame)

    def __getattr__(self, name: str):
        return getattr(self._bus, name)

    def publish(self, topic: str, fields):
        msg = self._bus.publish(topic, fields)
        self._published.append((topic, msg, len(self._grabber.arrival_times_s) - 1))
        return msg

    def messages_with_frames(self, topic: str) -> list[tuple[int, dict]]:
        return [(frame, msg) for published_topic, msg, frame in self._published if published_topic == topic]


# ASSUMPTION (#242): a clip has no commands in it. As in C-T3, the test sends read_maze after the first frames, while
# the plate is still and level at the start of the clip (Vision calibrates by itself at start-up, IF-04).
def _play_clip_with_read_maze(clip_dir: Path, maze_files_dir: Path, setup: dict) -> tuple[_FrameBus, list[float]]:
    """Plays a clip through Vision as `python -m vision --clip` does, with read_maze before frame
    setup["read_maze_after_frames"]. Returns what Vision published (with frames) and the time of every frame from the
    first one."""
    from vision.board_calibrator import BoardCalibrator
    from vision.frame_grabber import FrameGrabber
    from vision.maze_reader import MazeReader
    from vision.maze_scan_path import MazeScanPath
    from vision.tests.clip_helpers import CommandGrabber
    from vision.vision_node import VisionNode

    config, variables = setup["config"], setup["variables"]
    calibrator = BoardCalibrator(config)
    scan_path = MazeScanPath(MazeReader(config.maze_grid, variables, calibrator),
                             is_plate_level=lambda: calibrator.is_plate_level, maze_files_dir=maze_files_dir)
    grabber = CommandGrabber(FrameGrabber(config.frame_width_px, config.frame_height_px, config.camera_fps_hz),
                             {setup["read_maze_after_frames"]: READ_MAZE_COMMAND})
    bus = _FrameBus(grabber)
    grabber.node = VisionNode(variables, grabber, bus, calibrator, clip_dir=clip_dir, maze_scan_path=scan_path)
    grabber.node.run()
    return bus, [t_s - grabber.arrival_times_s[0] for t_s in grabber.arrival_times_s]


def _clip_frame_count(clip_dir: Path) -> int:
    """The number of frames of a clip folder: the rows of its arrival_times.csv."""
    import csv

    from vision.clip_format import ARRIVAL_TIMES_FILE_NAME

    with open(clip_dir / ARRIVAL_TIMES_FILE_NAME, newline="", encoding="utf-8") as times_file:
        return sum(1 for _ in csv.DictReader(times_file))


def _maze_files_dir_with(maze, work_dir: Path) -> Path:
    """A folder with only this maze file, which a scan of a synthetic clip is matched with."""
    maze_files_dir = work_dir / "maze_files"
    maze_files_dir.mkdir()
    maze.save(str(maze_files_dir / f"{maze.maze_id}.json"))
    return maze_files_dir


# ------------------------------------------------------------ C-T3
C_T3_SCAN_CLIP_PREFIX = "scan-"
C_T3_EXIT_HIDDEN_CLIP = "exit-hidden"
C_T3_UNSTABLE_CLIP = "unstable"
C_T3_DIFFERS_CLIP = "differs"
C_T3_REASON_EXIT_HIDDEN = "exit_hidden"  # IF-04 edit_state reasons
C_T3_REASON_SCAN_DIFFERS = "scan_differs"
C_T3_SOURCE_FILE_CHECKED = "file_checked"  # IF-04 vision/maze source: a maze file confirmed by the scan
C_T3_SOURCE_SCAN = "scan"  # IF-04 vision/maze source: a scan that is no maze file
C_T3_CHANGED_WALL_CELL = (3, 3)  # the unstable and differs clips move the E wall of this inner cell
C_T3_NOISE_SEEDS = 2**31  # each synthetic clip draws the seed of its camera noise from this range
C_T3_FRAMES_PER_SCAN = 2  # IF-04: two scans in a row must agree, one per frame
# D4 wall flags, written out here so that the test's validity rule does not come from the code it checks.
C_T3_WALL_N, C_T3_WALL_E, C_T3_WALL_S, C_T3_WALL_W = 1, 2, 4, 8


class _CT3OutcomeRecorder:
    """The MazeScanPath of VisionNode, which also keeps the outcome of every scan (its reason when nothing is
    published; IF-04 sends it in vision/edit_state)."""

    def __init__(self, scan_path) -> None:
        self.outcomes = []
        self._scan_path = scan_path

    def start(self) -> None:
        self._scan_path.start()

    def cancel(self) -> None:
        self._scan_path.cancel()

    def feed(self, frame):
        outcome = self._scan_path.feed(frame)
        if outcome is not None:
            self.outcomes.append(outcome)
        return outcome


def _c_t3_scan_clip(clip_dir: Path, setup: dict) -> tuple[list[dict], list]:
    """Play one clip through Vision as `python -m vision --clip` does, with read_maze after the first frames.
    Returns the vision/maze messages and the scan outcomes."""
    from shared import topics as T
    from vision.board_calibrator import BoardCalibrator
    from vision.frame_grabber import FrameGrabber
    from vision.maze_reader import MazeReader
    from vision.maze_scan_path import MazeScanPath
    from vision.tests.clip_helpers import CommandGrabber, RecordingBus
    from vision.vision_node import VisionNode

    config, variables = setup["config"], setup["variables"]
    calibrator = BoardCalibrator(config)
    scan_path = _CT3OutcomeRecorder(MazeScanPath(MazeReader(config.maze_grid, variables, calibrator),
                                                   is_plate_level=lambda: calibrator.is_plate_level,
                                                   maze_files_dir=setup["maze_files_dir"]))
    grabber = CommandGrabber(FrameGrabber(config.frame_width_px, config.frame_height_px, config.camera_fps_hz),
                             {setup["read_maze_after_frames"]: READ_MAZE_COMMAND})
    bus = RecordingBus()
    grabber.node = VisionNode(variables, grabber, bus, calibrator, clip_dir=clip_dir, maze_scan_path=scan_path)
    grabber.node.run()
    return bus.messages(T.VISION_MAZE), scan_path.outcomes


def _c_t3_cell(cell) -> dict | None:
    return None if cell is None else {"row": cell[0], "col": cell[1]}


def _c_t3_is_fully_correct(fields: dict, maze) -> bool:
    """C-R3 "all walls, start and exit correct". ASSUMPTION (#55): the plate has no start marker (IF-04), so the
    start is correct when it is the start cell of the maze file the scan was matched with."""
    return (fields["walls"] == [list(row) for row in maze.walls]
            and fields["exit_cell"] == _c_t3_cell(maze.exit_cell)
            and fields["start_cell"] == _c_t3_cell(maze.start_cell))


def _c_t3_layout_problems(fields: dict) -> list[str]:
    """What makes a published maze invalid, by the test's own rule (D4): the outer borders are closed and every
    inner wall is on both of its cells."""
    walls, rows, cols = fields["walls"], fields["rows"], fields["cols"]
    problems = []
    for row in range(rows):
        for col in range(cols):
            flags = walls[row][col]
            border = ((row == 0, C_T3_WALL_S), (row == rows - 1, C_T3_WALL_N), (col == 0, C_T3_WALL_W),
                      (col == cols - 1, C_T3_WALL_E))
            if any(is_on_border and not flags & side for is_on_border, side in border):
                problems.append(f"open border at {row},{col}")
            if col + 1 < cols and bool(flags & C_T3_WALL_E) != bool(walls[row][col + 1] & C_T3_WALL_W):
                problems.append(f"E/W walls disagree at {row},{col}")
            if row + 1 < rows and bool(flags & C_T3_WALL_N) != bool(walls[row + 1][col] & C_T3_WALL_S):
                problems.append(f"N/S walls disagree at {row},{col}")
    return problems


def _c_t3_marking_problem(fields: dict, mazes: list) -> str | None:
    """C-R3: a scan is published as a maze file (source file_checked, its maze_id) only when it is that file;
    a scan that differs is marked (source scan, an id of its own)."""
    same_id = [maze for maze in mazes if maze.maze_id == fields["maze_id"]]
    if fields["source"] == C_T3_SOURCE_FILE_CHECKED:
        if not same_id or not _c_t3_is_fully_correct(fields, same_id[0]):
            return f"{fields['maze_id']} published as a file it does not equal"
    elif same_id:
        return f"a scan published under the id of the file {fields['maze_id']}"
    return None


def _c_t3_outcome_text(published: list[dict], outcomes: list) -> str:
    if published:
        return f"published {published[0]['maze_id']} ({published[0]['source']})"
    reasons = [outcome.reason for outcome in outcomes]
    return f"not published ({', '.join(reasons) if reasons else 'no scan ran'})"


def _check_c_t3_maze(t, maze, clips_dir: Path, setup: dict, published_all: list[dict]) -> None:
    """The scans of one test maze: at least min_correct_scans of them fully correct."""
    clips = sorted(clips_dir.glob(f"{C_T3_SCAN_CLIP_PREFIX}*"))
    correct, failed = 0, []
    for clip in clips:
        published, outcomes = _c_t3_scan_clip(clip, setup)
        published_all.extend(published)
        if len(published) == 1 and _c_t3_is_fully_correct(published[0], maze):
            correct += 1
        else:
            failed.append(f"{clip.name}: {_c_t3_outcome_text(published, outcomes)}")
    min_correct = setup["min_correct_scans"]
    t.check(f"{maze.maze_id}: at least {min_correct} of {setup['scans_per_maze']} scans fully correct",
            len(clips) == setup["scans_per_maze"] and correct >= min_correct,
            f"{correct} of {len(clips)} correct" + (f"; {'; '.join(failed)}" if failed else ""))


def _check_c_t3_not_published(t, name: str, clip_dir: Path, setup: dict, reason: str) -> None:
    """A scan that must not be published: nothing on vision/maze, and the reason of IF-04."""
    if not clip_dir.is_dir():
        t.check(f"{name}: {reason}, nothing published", False, f"no {clip_dir.name}/ clip in the input")
        return
    published, outcomes = _c_t3_scan_clip(clip_dir, setup)
    reasons = [outcome.reason for outcome in outcomes]
    t.check(f"{name}: {reason}, nothing published", not published and reasons == [reason],
            _c_t3_outcome_text(published, outcomes))


def _check_c_t3_differs(t, clip_dir: Path, setup: dict, mazes: list, published_all: list[dict]) -> None:
    """C-R3: a scan that differs from every maze file is published, marked as a scan with an id of its own."""
    published, outcomes = _c_t3_scan_clip(clip_dir, setup)
    published_all.extend(published)
    file_ids = {maze.maze_id for maze in mazes}
    is_marked = (len(published) == 1 and published[0]["source"] == C_T3_SOURCE_SCAN
                 and published[0]["maze_id"] not in file_ids)
    t.check("a scan that is no maze file: published as a scan with an id of its own", is_marked,
            _c_t3_outcome_text(published, outcomes))


def _check_c_t3_published_mazes(t, published: list[dict], mazes: list) -> None:
    """C-R3: an invalid scan is never published, and a scan that differs from the maze file is marked."""
    problems = []
    for fields in published:
        problems += [f"{fields['maze_id']}: {problem}" for problem in _c_t3_layout_problems(fields)]
        marking = _c_t3_marking_problem(fields, mazes)
        if marking:
            problems.append(marking)
    t.check("every published maze is valid, and published as a maze file only when it is that file", not problems,
            f"{len(published)} published" + (f"; {'; '.join(problems)}" if problems else ""))


# ASSUMPTION (#55): until the plate is recorded under lab light, the scans are synthetic camera frames of the maze
# files (vision/tests/camera_frames.py): every clip has its own light and plate pose, drawn from the ranges in
# params.json, and every frame its own camera noise. Recorded clips of the real plate are checked the same way.
def _c_t3_uniform(rng, value_range: list[float]) -> float:
    return rng.uniform(value_range[0], value_range[1])


def _c_t3_pose_and_light(rng, synthetic: dict):
    """One clip's plate pose and light, drawn from the ranges of params.json."""
    from vision.tests.camera_frames import CameraPose, Lighting

    shift_px, rotation_deg, perspective = (synthetic["shift_px"], synthetic["rotation_deg"],
                                           synthetic["perspective_per_mm"])
    pose = CameraPose(shift_x_px=rng.uniform(-shift_px, shift_px), shift_y_px=rng.uniform(-shift_px, shift_px),
                      rotation_deg=rng.uniform(-rotation_deg, rotation_deg),
                      perspective_per_mm=rng.uniform(-perspective, perspective))
    light = Lighting(gain=_c_t3_uniform(rng, synthetic["gain"]), offset=_c_t3_uniform(rng, synthetic["offset"]),
                     noise_sigma=_c_t3_uniform(rng, synthetic["noise_sigma"]),
                     blur_sigma_px=_c_t3_uniform(rng, synthetic["blur_sigma_px"]),
                     seed=rng.randrange(C_T3_NOISE_SEEDS))
    return pose, light


def _c_t3_frames(mazes: list, config, pose, light, ball_mm=None) -> list:
    """One frame per maze in turn, each with its own camera noise."""
    import dataclasses

    from vision.tests.camera_frames import camera_frame

    return [camera_frame(maze, config, pose, dataclasses.replace(light, seed=light.seed + index), ball_mm)
            for index, maze in enumerate(mazes)]


def _c_t3_with_moved_wall(maze):
    """The maze with the E wall of C_T3_CHANGED_WALL_CELL (and so the W wall of its neighbour) toggled."""
    import dataclasses

    row, col = C_T3_CHANGED_WALL_CELL
    walls = [list(cells) for cells in maze.walls]
    walls[row][col] ^= C_T3_WALL_E
    walls[row][col + 1] ^= C_T3_WALL_W
    return dataclasses.replace(maze, walls=tuple(tuple(cells) for cells in walls))


def _c_t3_write_synthetic_clips(inputs: dict, clips_dir: Path) -> None:
    """The clips of the input folder layout, from the maze files: <maze_id>/scan-NN for every maze; with the first
    maze: exit-hidden (the ball on the exit marker), unstable (a wall that moves between two frames) and differs
    (that wall moved in every frame, a layout that is in no maze file)."""
    import random

    from vision.tests.camera_frames import CameraPose, Lighting
    from vision.tests.clip_helpers import write_clip

    mazes, config, synthetic = inputs["mazes"], inputs["config"], inputs["synthetic"]
    rng = random.Random(synthetic["seed"])
    frame_count, fps_hz = synthetic["frames_per_clip"], synthetic["fps_hz"]
    for maze in mazes:
        for number in range(1, inputs["scans_per_maze"] + 1):
            pose, light = _c_t3_pose_and_light(rng, synthetic)
            write_clip(clips_dir / maze.maze_id / f"{C_T3_SCAN_CLIP_PREFIX}{number:02d}",
                       _c_t3_frames([maze] * frame_count, config, pose, light), fps_hz)
    first, moved = mazes[0], _c_t3_with_moved_wall(mazes[0])
    write_clip(clips_dir / C_T3_EXIT_HIDDEN_CLIP,
               _c_t3_frames([first] * frame_count, config, CameraPose(), Lighting(),
                            (first.exit_x_mm, first.exit_y_mm)), fps_hz)
    alternating = [first if index % 2 == 0 else moved for index in range(frame_count)]
    write_clip(clips_dir / C_T3_UNSTABLE_CLIP, _c_t3_frames(alternating, config, CameraPose(), Lighting()), fps_hz)
    write_clip(clips_dir / C_T3_DIFFERS_CLIP, _c_t3_frames([moved] * frame_count, config, CameraPose(), Lighting()),
               fps_hz)


def _c_t3_maze_files(t, names) -> list:
    """The test mazes: at least one, each valid, each with its own maze_id."""
    from shared.mazes import MazeGrid

    if not isinstance(names, list) or not names or not all(isinstance(name, str) for name in names):
        raise InputError(f"maze_files must be a list of at least one maze file name, got {names!r}")
    mazes = [MazeGrid.load(str(_input_path(t, name))) for name in names]
    invalid = [name for name, maze in zip(names, mazes) if not maze.validate()]
    if invalid:
        raise InputError(f"maze files that are not valid: {invalid}")
    if len({maze.maze_id for maze in mazes}) != len(mazes):
        raise InputError("two maze files have the same maze_id")
    return mazes


def _c_t3_check_synthetic(synthetic: dict, read_maze_after_frames: int) -> None:
    """The fields of `synthetic`: every clip must reach the two frames of the scan after read_maze."""
    whole_number(synthetic, "frames_per_clip", read_maze_after_frames + C_T3_FRAMES_PER_SCAN)
    number(synthetic, "fps_hz", minimum=1.0)
    whole_number(synthetic, "seed", 0)
    for name in ("gain", "offset", "noise_sigma", "blur_sigma_px"):
        number_range(synthetic, name)
    for name in ("shift_px", "rotation_deg", "perspective_per_mm"):
        number(synthetic, name, minimum=0.0)


def _c_t3_read_inputs(t) -> dict:
    params = t.load_json("params.json")
    scans_per_maze = whole_number(params, "scans_per_maze", 1)
    min_correct_scans = whole_number(params, "min_correct_scans", 1)
    if min_correct_scans > scans_per_maze:
        raise InputError(f"min_correct_scans {min_correct_scans} is more than scans_per_maze {scans_per_maze}")
    read_maze_after_frames = whole_number(params, "read_maze_after_frames", 0)
    synthetic = params["synthetic"]
    if synthetic is not None:
        _c_t3_check_synthetic(synthetic, read_maze_after_frames)
    return {"mazes": _c_t3_maze_files(t, params["maze_files"]), "config": _vision_config(t, params["vision_config"]),
            "variables": _vision_variables(params["variables"]), "synthetic": synthetic,
            "scans_per_maze": scans_per_maze, "min_correct_scans": min_correct_scans,
            "read_maze_after_frames": read_maze_after_frames}


def _c_t3_summary(inputs: dict) -> str:
    return (f"{', '.join(maze.maze_id for maze in inputs['mazes'])}; {inputs['min_correct_scans']} of "
            f"{inputs['scans_per_maze']} scans")


def _c_t3_maze_files_dir(mazes: list, work_dir: Path) -> Path:
    """A folder with the maze files of the input, which a scan is matched with (as shared/mazes/ in a game)."""
    maze_files_dir = work_dir / "maze_files"
    maze_files_dir.mkdir()
    for maze in mazes:
        maze.save(str(maze_files_dir / f"{maze.maze_id}.json"))
    return maze_files_dir


def _c_t3_has_optional_clip(clip_dir: Path) -> bool:
    """unstable/ and differs/ may be left out of recorded inputs (the pass criterion of C-T3 does not name them)."""
    if clip_dir.is_dir():
        return True
    print(f"  no {clip_dir.name}/ clip in the input (optional): not checked")
    return False


@suite.test("C-T3", "Maze scan", requirement="C-R3")
def c_t3(t):
    import logging
    import tempfile

    inputs = _checked_inputs(t, lambda: _c_t3_read_inputs(t), _c_t3_summary)
    if inputs is None:
        return
    mazes = inputs["mazes"]
    # VisionNode logs every failed scan as a warning; the checks below report them.
    logging.getLogger("vision").setLevel(logging.ERROR)
    with tempfile.TemporaryDirectory() as work:
        setup = {**inputs, "maze_files_dir": _c_t3_maze_files_dir(mazes, Path(work))}
        clips_dir = t.fixture_dir
        if inputs["synthetic"] is not None:
            clips_dir = Path(work) / "clips"
            _c_t3_write_synthetic_clips(inputs, clips_dir)
            print(f"  synthetic clips of the maze files (seed {inputs['synthetic']['seed']})")
        published = []
        for maze in mazes:
            _check_c_t3_maze(t, maze, clips_dir / maze.maze_id, setup, published)
        _check_c_t3_not_published(t, "ball on the exit marker", clips_dir / C_T3_EXIT_HIDDEN_CLIP, setup,
                                  C_T3_REASON_EXIT_HIDDEN)
        unstable_clip, differs_clip = clips_dir / C_T3_UNSTABLE_CLIP, clips_dir / C_T3_DIFFERS_CLIP
        if _c_t3_has_optional_clip(unstable_clip):
            _check_c_t3_not_published(t, "a wall moves between the two frames of a scan", unstable_clip, setup,
                                      C_T3_REASON_SCAN_DIFFERS)
        if _c_t3_has_optional_clip(differs_clip):
            _check_c_t3_differs(t, differs_clip, setup, mazes, published)
        _check_c_t3_published_mazes(t, published, mazes)


# ------------------------------------------------------------ C-T4
C_T4_FULL_TURN_DEG = 360.0
C_T4_ROLL_SPEED_MM_S = 50.0  # the rolling ball moves slowly; the exit decision does not use the speed
C_T4_HALF = 0.5  # the maze centre is half the maze size from its origin corner
C_T4_CLIP_KINDS = ("clip", "synthetic_clip")
C_T4_SYNTHETIC_CLIP_FOLDER = "synthetic-clip"
C_T4_SYNTHETIC_SPEED_MM_S = 200.0  # how fast the synthetic ball moves from one placement to the next


def _load_c_t4_maze(t, maze_file: str):
    """Maze file of C-T4: a name in the input folder, or a path from the repository root."""
    from shared.mazes import MazeGrid

    return MazeGrid.load(str(_input_path(t, maze_file)))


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


# ASSUMPTION (#244): a clip of C-T4 comes with its placements, as the runs of C-T1 do: for each one its name, its
# distance and direction from the marker centre, and the first and last frame in which the ball rests there (the
# frames with the hand that places it are left out). The test computes the expected is_on_exit from the distance and
# the radius of the marker it is given: exit_radius_mm of maze_file for the synthetic clip, exit_radius_mm of the
# placements file (the printed marker) for a recorded clip. The ball can lie 5 mm outside the marker only where no
# wall of the exit cell is in the way; the other directions are in the direct checks above.
def _c_t4_placements(placements: object, needs_frames: bool) -> list[dict]:
    """The placements of a clip; InputError when they cannot be used."""
    if not isinstance(placements, list) or not placements:
        raise InputError(f"placements must be a list of at least one placement, got {placements!r}")
    for placement in placements:
        if not isinstance(placement, dict) or not isinstance(placement.get("name"), str):
            raise InputError(f"each placement needs a name, got {placement!r}")
        number(placement, "distance_mm", 0.0)
        number(placement, "direction_deg")
        if needs_frames:
            first = whole_number(placement, "first_frame", 0)
            whole_number(placement, "last_frame", first)
    return placements


def _c_t4_read_clip(t, clip: object) -> dict:
    """One clip of params.json: a clip folder with its placements file, or a synthetic clip that the test writes."""
    import json

    kinds = [kind for kind in C_T4_CLIP_KINDS if isinstance(clip, dict) and kind in clip]
    if len(kinds) != 1:
        raise InputError(f"a clip needs exactly one of {', '.join(C_T4_CLIP_KINDS)}, got {clip!r}")
    if kinds[0] == "synthetic_clip":
        synthetic = clip["synthetic_clip"]
        if not isinstance(synthetic, dict):
            raise InputError(f"synthetic_clip must be an object, got {synthetic!r}")
        for name in ("still_s", "rest_s", "noise_sigma"):
            number(synthetic, name, 0.0)
        whole_number(synthetic, "seed", 0)
        _c_t4_placements(synthetic.get("placements"), needs_frames=False)
        return {"kind": "synthetic_clip", "name": f"synthetic clip (seed {synthetic['seed']})",
                "synthetic": synthetic}
    if not isinstance(clip["clip"], str) or not isinstance(clip.get("placements"), str):
        raise InputError(f"clip and placements must be folder and file names, got {clip!r}")
    clip_dir = _input_path(t, clip["clip"])
    if not clip_dir.is_dir():
        raise InputError(f"clip folder {clip['clip']} not found")
    placed = json.loads(_input_path(t, clip["placements"]).read_text(encoding="utf-8"))
    if not isinstance(placed, dict):
        raise InputError("a placements file must be an object with a list of placements")
    placements = _c_t4_placements(placed.get("placements"), needs_frames=True)
    frames = _clip_frame_count(clip_dir)
    if any(placement["last_frame"] >= frames for placement in placements):
        raise InputError(f"{clip['clip']}: a placement ends past the last frame of the clip ({frames - 1})")
    return {"kind": "clip", "name": clip["clip"], "clip_dir": clip_dir, "placements": placements,
            "exit_radius_mm": number(placed, "exit_radius_mm", 0.0)}


def _c_t4_clip_inputs(t, params: dict) -> dict:
    """The clips of params.json and what playing them needs; InputError when they cannot be used."""
    from vision.vision_config import load_vision_config

    if not isinstance(params["clips"], list):
        raise InputError(f"clips must be a list, got {params['clips']!r}")
    return {"clips": [_c_t4_read_clip(t, clip) for clip in params["clips"]],
            "read_maze_after_frames": whole_number(params, "read_maze_after_frames", 0),
            "min_seen_fraction": _c_t4_fraction(params, "min_seen_fraction"),
            "variables": _vision_variables({}), "config": load_vision_config(),
            "synthetic_config": _synthetic_plate_config()}


def _c_t4_fraction(fields: dict, name: str) -> float:
    """fields[name], a share from 0 to 1."""
    value = number(fields, name, 0.0)
    if value > 1.0:
        raise InputError(f"{name} must be a share from 0 to 1, got {value!r}")
    return value


def _c_t4_placement_mm(maze, placement: dict) -> tuple[float, float]:
    """Where a placement is on the board: its distance and direction from the exit marker centre."""
    angle_rad = math.radians(placement["direction_deg"])
    return (maze.exit_x_mm + placement["distance_mm"] * math.cos(angle_rad),
            maze.exit_y_mm + placement["distance_mm"] * math.sin(angle_rad))


# ASSUMPTION (#244): until the clip is recorded with the camera, a synthetic clip: the plate of maze.json with its
# markers and camera noise, the ball still in the start cell for still_s (Vision calibrates and reads the maze), then
# moving to each placement and resting there for rest_s. No hand places it. The ball is drawn where the camera sees
# it: its centre is half a diameter above the plate.
def _c_t4_write_synthetic_clip(maze, config, synthetic: dict, clip_dir: Path) -> list[dict]:
    """Writes the clip folder and returns its placements with the first and last frame of each rest."""
    from vision.board_calibrator import BoardCalibrator
    from vision.tests.camera_frames import Lighting, apply_lighting, camera_frame, outline_mm, polygon_mask
    from vision.tests.clip_helpers import write_clip
    from vision.tests.maze_layouts import BALL_HSV, bgr_of

    plate = camera_frame(maze, config)  # the frame without the ball; the ball is drawn on a copy of it
    _, camera_height_mm = BoardCalibrator(config).calibrate(plate)
    seen_further_out = camera_height_mm / (camera_height_mm - C_T4_HALF * maze.ball_diameter_mm)
    fps_hz = config.camera_fps_hz
    position_mm = maze.cell_centre_mm(*maze.start_cell)
    positions_mm = [position_mm] * round(synthetic["still_s"] * fps_hz)
    placements = []
    for placement in synthetic["placements"]:
        target_mm = _c_t4_placement_mm(maze, placement)
        steps = max(1, math.ceil(math.dist(position_mm, target_mm) / C_T4_SYNTHETIC_SPEED_MM_S * fps_hz))
        positions_mm += [(position_mm[0] + (target_mm[0] - position_mm[0]) * step / steps,
                          position_mm[1] + (target_mm[1] - position_mm[1]) * step / steps)
                         for step in range(1, steps + 1)]
        first_frame = len(positions_mm)
        positions_mm += [target_mm] * round(synthetic["rest_s"] * fps_hz)
        placements.append({**placement, "first_frame": first_frame, "last_frame": len(positions_mm) - 1})
        position_mm = target_mm
    ball_bgr, ball_radius_mm = bgr_of(BALL_HSV), C_T4_HALF * maze.ball_diameter_mm
    frames = []
    for frame_index, (x_mm, y_mm) in enumerate(positions_mm):
        frame = plate.copy()
        seen_mm = (x_mm * seen_further_out, y_mm * seen_further_out)
        frame[polygon_mask([outline_mm(seen_mm, ball_radius_mm, ball_radius_mm)], config, frame.shape) > 0] = ball_bgr
        frames.append(apply_lighting(frame, Lighting(noise_sigma=synthetic["noise_sigma"],
                                                     seed=synthetic["seed"] + frame_index)))
    write_clip(clip_dir, frames, fps_hz)
    return placements


def _c_t4_placement_result(placement: dict, balls_by_frame: dict, exit_radius_mm: float,
                           min_seen_fraction: float) -> str | None:
    """None when is_on_exit is right in every frame of the placement where the ball is measured, and the ball is
    measured in at least min_seen_fraction of its frames; otherwise what went wrong."""
    expected = placement["distance_mm"] <= exit_radius_mm
    frames = range(placement["first_frame"], placement["last_frame"] + 1)
    measured = [balls_by_frame[frame] for frame in frames if frame in balls_by_frame
                and balls_by_frame[frame]["is_visible"] and not balls_by_frame[frame]["is_predicted"]
                and balls_by_frame[frame]["meas_x_mm"] is not None]
    wrong = sum(ball["is_on_exit"] != expected for ball in measured)
    if len(measured) < min_seen_fraction * len(frames):
        return f"{placement['name']}: ball measured in {len(measured)} of {len(frames)} frames"
    if wrong:
        return f"{placement['name']}: is_on_exit {str(not expected).lower()} in {wrong} of {len(measured)} frames"
    return None


def _check_c_t4_clip(t, clip: dict, inputs: dict, work_dir: Path) -> None:
    """Method of C-T4 with the camera: the clip through Vision; is_on_exit of vision/ball at every placement."""
    from shared import topics as T
    from vision.maze_scan_path import DEFAULT_MAZE_FILES_DIR

    # The expected values come from the test's input (the radius of the marker in maze_file, or of the printed
    # marker in the placements file), never from the maze Vision publishes, which is part of what is tested.
    if clip["kind"] == "synthetic_clip":
        maze, synthetic_setup = inputs["maze"], {**inputs, "config": inputs["synthetic_config"]}
        clip_dir = work_dir / C_T4_SYNTHETIC_CLIP_FOLDER
        placements = _c_t4_write_synthetic_clip(maze, synthetic_setup["config"], clip["synthetic"], clip_dir)
        exit_radius_mm = maze.exit_radius_mm
        bus, _ = _play_clip_with_read_maze(clip_dir, DEFAULT_MAZE_FILES_DIR, synthetic_setup)
    else:
        placements, exit_radius_mm = clip["placements"], clip["exit_radius_mm"]
        bus, _ = _play_clip_with_read_maze(clip["clip_dir"], DEFAULT_MAZE_FILES_DIR, inputs)
    if not bus.messages_with_frames(T.VISION_MAZE):
        t.check(f"{clip['name']}: Vision reads the maze", False, "Vision published no maze for the clip")
        return
    balls_by_frame = dict(bus.messages_with_frames(T.VISION_BALL))
    for is_on_marker, where in ((True, "on the marker"), (False, "outside the marker")):
        group = [placement for placement in placements
                 if (placement["distance_mm"] <= exit_radius_mm) == is_on_marker]
        if not group:
            continue
        results = [_c_t4_placement_result(placement, balls_by_frame, exit_radius_mm, inputs["min_seen_fraction"])
                   for placement in group]
        problems = [result for result in results if result is not None]
        names = ", ".join(placement["name"] for placement in group)
        t.check(f"{clip['name']}: ball {where}: is_on_exit {str(is_on_marker).lower()}", not problems,
                "; ".join(problems) if problems else f"{len(group)} placements: {names}")


@suite.test("C-T4", "Exit detection", requirement="C-R4")
def c_t4(t):
    import tempfile

    from shared.interfaces import ValidationError

    params = t.load_json("params.json")
    try:
        maze = _load_c_t4_maze(t, params["maze_file"])
    except (KeyError, TypeError, ValueError, OSError, ValidationError) as exc:
        t.check(INPUTS_CHECK, False, f"maze_file cannot be used: {type(exc).__name__}: {exc}")
        return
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
    if "clips" not in params:
        return
    inputs = _checked_inputs(t, lambda: {**_c_t4_clip_inputs(t, params), "maze": maze},
                             lambda read: f"clips: {', '.join(clip['name'] for clip in read['clips'])}")
    if inputs is None:
        return
    with tempfile.TemporaryDirectory() as work:
        for number_of_clip, clip in enumerate(inputs["clips"], start=1):
            work_dir = Path(work) / str(number_of_clip)
            work_dir.mkdir()
            _check_c_t4_clip(t, clip, inputs, work_dir)


# ------------------------------------------------------------ C-T5
C_T5_MS_PER_S = 1000.0
C_T5_START_GAP_MM = 5.0  # gap between the fingertips and the ball before the hand slides in
C_T5_COLOUR_CHANNELS = 3  # hand_bgr: blue, green, red
C_T5_MAX_LEVEL = 255


def _c_t5_ball_mm(clip: dict, t_s: float) -> tuple[float, float]:
    """Where the ball is at t_s: it starts at ball_mm and rolls at ball_speed_mm_s."""
    (x_mm, y_mm), (vx_mm_s, vy_mm_s) = clip["ball_mm"], clip["ball_speed_mm_s"]
    return x_mm + vx_mm_s * t_s, y_mm + vy_mm_s * t_s


def _c_t5_ball_radius_mm() -> float:
    """Radius of the ball as the synthetic frames draw it."""
    from vision.tests import maze_layouts

    return maze_layouts.BALL_DIAMETER_MM / 2


def _c_t5_hand_offset_mm(clip: dict, frame: int) -> float | None:
    """How far right of the ball the palm centre is in this frame (0 = right above it); None without a hand.

    The hand slides in over slide_frames frames, stays for cover_frames frames and slides out the same way."""
    slide, start = clip["slide_frames"], clip["cover_from_frame"]
    end = start + 2 * slide + clip["cover_frames"]  # first frame without the hand
    if not start <= frame < end:
        return None
    frames_in = frame - start + 1
    frames_out = end - frame
    slid_fraction = min(frames_in, frames_out) / (slide + 1)
    if slid_fraction >= 1.0 or slide == 0:
        return 0.0
    from vision.tests.camera_frames import HAND_REACH_MM

    out_offset_mm = HAND_REACH_MM + _c_t5_ball_radius_mm() + C_T5_START_GAP_MM
    return (1.0 - slid_fraction) * out_offset_mm


def _c_t5_write_synthetic_clip(clip: dict, maze, config, synthetic: dict, clip_dir: Path) -> list[int] | None:
    """One clip of the ball covered by the hand. Returns [first, last] frame where the hand hides any part of the
    ball: the test's own record of the cover; None when the hand never hides it (the ball left the frame, say)."""
    import random

    from vision.tests.camera_frames import (Lighting, apply_lighting, camera_frame, hand_polygons_mm, outline_mm,
                                            polygon_mask)
    from vision.tests.clip_helpers import jittered_arrival_times_s, write_clip

    rng = random.Random(synthetic["seed"])
    times_s = jittered_arrival_times_s(clip["frames"], clip["fps_hz"], synthetic["jitter_ms"], rng)
    frames, hidden = [], []
    for frame_index, t_s in enumerate(times_s):
        ball_mm = _c_t5_ball_mm(clip, t_s)
        frame = camera_frame(maze, config, lighting=Lighting(), ball_mm=ball_mm)
        offset_mm = _c_t5_hand_offset_mm(clip, frame_index)
        if offset_mm is not None:
            hand = polygon_mask(hand_polygons_mm((ball_mm[0] + offset_mm, ball_mm[1])), config, frame.shape)
            ball = polygon_mask([outline_mm(ball_mm, _c_t5_ball_radius_mm(), _c_t5_ball_radius_mm())], config,
                                frame.shape)
            frame[hand > 0] = synthetic["hand_bgr"]
            if (hand & ball).any():
                hidden.append(frame_index)
        light = Lighting(gain=synthetic["gain"], offset=synthetic["offset"], noise_sigma=synthetic["noise_sigma"],
                         blur_sigma_px=synthetic["blur_sigma_px"], seed=synthetic["seed"] + frame_index)
        frames.append(apply_lighting(frame, light))
    write_clip(clip_dir, frames, clip["fps_hz"], times_s)
    return [hidden[0], hidden[-1]] if hidden else None


def _c_t5_play_clip(clip_dir: Path, inputs: dict) -> list[dict]:
    """Play one clip through Vision as `python -m vision --clip` does; the vision/ball messages in order."""
    from shared import topics as T
    from vision.board_calibrator import BoardCalibrator
    from vision.frame_grabber import FrameGrabber
    from vision.tests.clip_helpers import RecordingBus
    from vision.vision_node import VisionNode

    config, variables = inputs["config"], inputs["variables"]
    grabber = FrameGrabber(config.frame_width_px, config.frame_height_px, config.camera_fps_hz)
    bus = RecordingBus()
    VisionNode(variables, grabber, bus, BoardCalibrator(config), clip_dir=clip_dir).run()
    return bus.messages(T.VISION_BALL)


def _c_t5_arrival_times_from_clip(clip_dir: Path) -> list[float]:
    """The arrival time of every frame, read from the clip's arrival_times.csv."""
    import csv

    from vision.clip_format import ARRIVAL_TIME_COLUMN, ARRIVAL_TIMES_FILE_NAME

    with open(clip_dir / ARRIVAL_TIMES_FILE_NAME, newline="", encoding="utf-8") as times_file:
        return [float(row[ARRIVAL_TIME_COLUMN]) for row in csv.DictReader(times_file)]


def _c_t5_is_measured(ball: dict) -> bool:
    """The ball was detected in this frame: visible, not predicted, with a measurement."""
    return ball["is_visible"] and not ball["is_predicted"] and ball["meas_x_mm"] is not None


def _c_t5_last_measured(balls: list[dict], frame: int) -> int | None:
    """The last frame up to this one in which the ball was detected."""
    return next((index for index in range(frame, -1, -1) if _c_t5_is_measured(balls[index])), None)


def _c_t5_ms(times_s: list[float], first: int, second: int) -> float:
    return (times_s[second] - times_s[first]) * C_T5_MS_PER_S


def _check_c_t5_no_early_loss(t, name: str, balls: list[dict], times_s: list[float], lost_timeout_ms: float) -> None:
    """While the last detection is younger than lost_timeout_ms, the ball is visible, and predicted when it is not
    detected (C.8: the filter bridges the gap)."""
    early = []
    for frame, ball in enumerate(balls):
        last = _c_t5_last_measured(balls, frame)
        if last is None or _c_t5_ms(times_s, last, frame) >= lost_timeout_ms:
            continue
        if not ball["is_visible"] or (ball["meas_x_mm"] is None and not ball["is_predicted"]):
            early.append(f"frame {frame} ({_c_t5_ms(times_s, last, frame):.0f} ms after the detection)")
    t.check(f"{name}: not lost while the last detection is younger than {lost_timeout_ms:g} ms", not early,
            "; ".join(early) if early else f"{len(balls)} frames")


def _check_c_t5_lost_in_time(t, name: str, balls: list[dict], times_s: list[float], hidden: list[int],
                             lost_within_ms: float) -> None:
    """C-R5: is_visible = false within lost_within_ms of the last detection. ASSUMPTION (#57, #151): a frame only
    comes every frame period, so the loss may come in the first frame at or after that time: up to one frame period
    later, the gap of that frame in arrival_times.csv. Once lost, the ball stays lost until it is detected again."""
    first_hidden, last_hidden = hidden
    lost = next((frame for frame in range(first_hidden, len(balls)) if not balls[frame]["is_visible"]), None)
    if lost is None:
        t.check(f"{name}: is_visible false within {lost_within_ms:g} ms", False, "the ball was never lost")
        return
    last = _c_t5_last_measured(balls, lost)
    delay_ms = _c_t5_ms(times_s, last, lost)
    limit_ms = lost_within_ms + _c_t5_ms(times_s, lost - 1, lost)
    back = next((frame for frame in range(lost, len(balls)) if _c_t5_is_measured(balls[frame])), len(balls))
    flickers = [frame for frame in range(lost, back) if balls[frame]["is_visible"]]
    t.check(f"{name}: is_visible false within {lost_within_ms:g} ms (+ one frame period), and stays false",
            delay_ms <= limit_ms and not flickers,
            f"last detection frame {last}, lost in frame {lost}: +{delay_ms:.1f} ms (limit {limit_ms:.1f} ms)"
            + (f"; visible again without a detection in frames {flickers}" if flickers else ""))


def _check_c_t5_never_lost(t, name: str, balls: list[dict]) -> None:
    """A cover shorter than lost_timeout_ms is bridged: the ball is never reported lost."""
    lost = [frame for frame, ball in enumerate(balls) if not ball["is_visible"]]
    t.check(f"{name}: a short cover is bridged, is_visible stays true", not lost,
            f"lost in frames {lost}" if lost else f"{len(balls)} frames visible")


def _check_c_t5_back(t, name: str, balls: list[dict], hidden: list[int], back_within_frames: int) -> None:
    """C-R5: tracking is back within back_within_frames frames after the hand is gone, and stays."""
    uncovered = hidden[1] + 1
    window = range(uncovered, min(uncovered + back_within_frames, len(balls)))
    back = next((frame for frame in window if _c_t5_is_measured(balls[frame])), None)
    if back is None:
        t.check(f"{name}: tracking back within {back_within_frames} frames", False,
                f"no detection in frames {uncovered}..{uncovered + back_within_frames - 1}")
        return
    dropped = [frame for frame in range(back, len(balls)) if not balls[frame]["is_visible"]]
    t.check(f"{name}: tracking back within {back_within_frames} frames", not dropped,
            f"hand gone in frame {uncovered}, ball detected in frame {back} ({back - uncovered + 1}. frame)"
            + (f"; lost again in frames {dropped}" if dropped else ""))


def _check_c_t5_clip(t, name: str, clip_dir: Path, hidden: list[int] | None, inputs: dict) -> bool:
    """The checks of one clip; True when its cover was long enough for the "lost in time" check.

    hidden is None for a synthetic clip in which the hand never hides the ball (it left the frame, say)."""
    usable_check = f"{name}: clip usable (one vision/ball per frame, ball detected before the hand)"
    if not clip_dir.is_dir():
        t.check(usable_check, False, f"no {name}/ clip in the input")
        return False
    if hidden is None:
        t.check(usable_check, False, "the hand never hides the ball")
        return False
    balls = _c_t5_play_clip(clip_dir, inputs)
    times_s = _c_t5_arrival_times_from_clip(clip_dir)
    first_hidden, last_hidden = hidden
    is_usable = (len(balls) == len(times_s) and last_hidden < len(times_s) - 1
                 and all(_c_t5_is_measured(ball) for ball in balls[:first_hidden]))
    t.check(usable_check, is_usable, f"{len(balls)} vision/ball for {len(times_s)} frames, hand over the ball in frames "
            f"{first_hidden}..{last_hidden}")
    if not is_usable:
        return False
    lost_timeout_ms = inputs["variables"].get("lost_timeout_ms")
    lost_within_ms = inputs["lost_within_ms"]
    _check_c_t5_no_early_loss(t, name, balls, times_s, lost_timeout_ms)
    # From the last frame the ball was fully seen to the last frame it was hidden.
    cover_ms = _c_t5_ms(times_s, first_hidden - 1, last_hidden)
    longest_gap_ms = max(_c_t5_ms(times_s, frame - 1, frame) for frame in range(1, len(times_s)))
    is_long_cover = cover_ms >= lost_within_ms + longest_gap_ms
    if is_long_cover:
        _check_c_t5_lost_in_time(t, name, balls, times_s, hidden, lost_within_ms)
    elif cover_ms < lost_timeout_ms:
        _check_c_t5_never_lost(t, name, balls)
    else:
        print(f"  {name}: the cover ({cover_ms:.0f} ms) is too close to the timeout to say whether it must be lost")
    _check_c_t5_back(t, name, balls, hidden, inputs["back_within_frames"])
    return is_long_cover


def _check_c_t5_loss_checked(t, long_cover_clips: list[str], lost_within_ms: float) -> None:
    """C-R5 "is_visible = false within 200 ms" must be checked on at least one clip, as exit-hidden/ in C-T3: a clip
    list with only short covers would leave out half of the pass criterion."""
    t.check(f"at least one clip covers the ball long enough to check \"lost within {lost_within_ms:g} ms\"",
            bool(long_cover_clips), ", ".join(long_cover_clips) if long_cover_clips
            else f"no usable clip covers the ball for {lost_within_ms:g} ms and one frame")


def _c_t5_check_synthetic(synthetic: dict) -> None:
    """The fields of `synthetic`."""
    whole_number(synthetic, "seed", 0)
    number(synthetic, "jitter_ms", minimum=0.0)
    number(synthetic, "gain", minimum=0.0)
    number(synthetic, "offset")
    number(synthetic, "noise_sigma", minimum=0.0)
    number(synthetic, "blur_sigma_px", minimum=0.0)
    whole_numbers(synthetic, "hand_bgr", C_T5_COLOUR_CHANNELS, 0, C_T5_MAX_LEVEL)


def _c_t5_check_synthetic_clip(clip: dict) -> None:
    """A synthetic clip: the ball is seen before the hand comes, and the hand is gone before the last frame."""
    frames = whole_number(clip, "frames", 1)
    number(clip, "fps_hz", minimum=1.0)
    numbers(clip, "ball_mm", 2)
    numbers(clip, "ball_speed_mm_s", 2)
    hand_end = (whole_number(clip, "cover_from_frame", 1) + whole_number(clip, "cover_frames", 1)
                + 2 * whole_number(clip, "slide_frames", 0))
    if hand_end >= frames:
        raise InputError(f"{clip['name']}: the hand must be gone before the last of its {frames} frames")


def _c_t5_hidden_frames(clip: dict) -> list[int]:
    """[first, last] frame of a recorded clip in which the hand hides any part of the ball."""
    first, last = whole_numbers(clip, "hidden_frames", 2, 1)
    if first > last:
        raise InputError(f"{clip['name']}: hidden_frames must be [first, last], got {[first, last]}")
    return [first, last]


def _c_t5_clips(params: dict) -> list[dict]:
    """The clips of the input, at least one, each with its own name and the fields of its kind."""
    clips = params["clips"]
    if not isinstance(clips, list) or not clips or not all(isinstance(clip, dict) for clip in clips):
        raise InputError(f"clips must be a list of at least one clip, got {clips!r}")
    names = [clip["name"] for clip in clips]
    if not all(_is_folder_name(name) for name in names) or len(set(names)) != len(names):
        raise InputError(f"every clip needs a name of its own, a folder name without / or \\, got {names}")
    for clip in clips:
        if params["synthetic"] is None:
            _c_t5_hidden_frames(clip)
        else:
            _c_t5_check_synthetic_clip(clip)
    return clips


def _c_t5_read_inputs(t) -> dict:
    from shared.mazes import MazeGrid

    params = t.load_json("params.json")
    synthetic = params["synthetic"]
    maze = None
    if synthetic is not None:
        _c_t5_check_synthetic(synthetic)
        maze = MazeGrid.load(str(_input_path(t, params["maze_file"])))
    return {"lost_within_ms": number(params, "lost_within_ms", minimum=0.0),
            "back_within_frames": whole_number(params, "back_within_frames", 0),
            "clips": _c_t5_clips(params), "synthetic": synthetic, "maze": maze,
            "config": _vision_config(t, params["vision_config"]), "variables": _vision_variables(params["variables"])}


def _c_t5_summary(inputs: dict) -> str:
    return (f"lost within {inputs['lost_within_ms']:g} ms, back within {inputs['back_within_frames']} frames, "
            f"{len(inputs['clips'])} clips; Vision lost_timeout_ms {inputs['variables'].get('lost_timeout_ms'):g}")


# ASSUMPTION (#57): until the ball is recorded under a hand, the clips are synthetic camera frames
# (vision/tests/camera_frames.py) with a hand drawn over the ball; the test knows from its own drawing in which frames
# the hand hides the ball. Recorded clips give these frames in params.json (hidden_frames).
@suite.test("C-T5", "Lost ball", requirement="C-R5")
def c_t5(t):
    import logging
    import tempfile

    inputs = _checked_inputs(t, lambda: _c_t5_read_inputs(t), _c_t5_summary)
    if inputs is None:
        return
    logging.getLogger("vision").setLevel(logging.ERROR)
    long_cover_clips = []
    with tempfile.TemporaryDirectory() as work:
        for clip in inputs["clips"]:
            if inputs["synthetic"] is None:
                clip_dir, hidden = t.fixture_dir / clip["name"], clip["hidden_frames"]
            else:
                clip_dir = Path(work) / clip["name"]
                hidden = _c_t5_write_synthetic_clip(clip, inputs["maze"], inputs["config"], inputs["synthetic"],
                                                    clip_dir)
            if _check_c_t5_clip(t, clip["name"], clip_dir, hidden, inputs):
                long_cover_clips.append(clip["name"])
    _check_c_t5_loss_checked(t, long_cover_clips, inputs["lost_within_ms"])


# ------------------------------------------------------------ C-T6
C_T6_S_PER_MIN = 60.0
C_T6_PERCENT = 100.0
C_T6_FIXTURE_DIR = Path(__file__).resolve().parent / "fixtures" / "C-T6"
C_T6_GAME_KINDS = ("recording", "clip", "synthetic_clip")
C_T6_WALL_SIDES = ("n", "e", "s", "w")  # IF-04 wall_side
C_T6_WALL_HIT_KIND = "wall_hit"  # IF-04 vision/event kind
C_T6_SYNTHETIC_CLIP_FOLDER = "synthetic-clip"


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


def _c_t6_recording_hits(recording: list[dict], variables) -> tuple[list[dict], float]:
    """Wall hits EventDetector finds in a recording, and the minutes of ball samples. A hit's t_s is the Recorder's
    t_recv_s of its vision/ball message, from the start_time_s of the header."""
    from vision.ball_state import BallState
    from vision.event_detector import EventDetector

    start_s = recording[0]["start_time_s"]
    detector, maze, hits, ball_times_s = EventDetector(variables), None, [], []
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


def _c_t6_play_clip(clip_dir: Path, maze_files_dir: Path, setup: dict) -> tuple[list[dict], float, list[float]]:
    """Plays a clip through Vision. Returns the wall hits of vision/event (t_s from the first frame), the minutes from
    the first vision/maze to the last frame, and the time of every frame from the first one. Raises InputError when
    Vision publishes no maze, so no wall hit can be found."""
    from shared import topics as T

    bus, times_s = _play_clip_with_read_maze(clip_dir, maze_files_dir, setup)
    maze_frames = [frame for frame, _ in bus.messages_with_frames(T.VISION_MAZE)]
    if not maze_frames:
        raise InputError(f"Vision published no maze for the clip {clip_dir.name} ({len(times_s)} frames)")
    hits = [{"t_s": times_s[frame], "wall_side": msg["wall_side"]}
            for frame, msg in bus.messages_with_frames(T.VISION_EVENT) if msg["kind"] == C_T6_WALL_HIT_KIND]
    return hits, (times_s[-1] - times_s[maze_frames[0]]) / C_T6_S_PER_MIN, times_s


def _c_t6_label_list(labels: object, time_field: str) -> list[dict]:
    """The hits of a labels file; each hit has time_field (t_s, or frame for a clip) and a wall_side."""
    if not isinstance(labels, dict) or not isinstance(labels.get("hits"), list):
        raise InputError("a hits file must be an object with a list of hits")
    for hit in labels["hits"]:
        if not isinstance(hit, dict) or hit.get("wall_side") not in C_T6_WALL_SIDES:
            raise InputError(f"each hit needs a wall_side out of {', '.join(C_T6_WALL_SIDES)}, got {hit!r}")
        if time_field == "frame":
            whole_number(hit, "frame", 0)
        else:
            number(hit, "t_s", 0.0)
    return labels["hits"]


def _c_t6_read_game(t, game: object) -> dict:
    """One game of params.json, with its files read: a recording (IF-09) or a clip folder with its hand labels, or a
    synthetic clip that run_test.py writes."""
    import json

    kinds = [kind for kind in C_T6_GAME_KINDS if isinstance(game, dict) and kind in game]
    if len(kinds) != 1:
        raise InputError(f"a game needs exactly one of {', '.join(C_T6_GAME_KINDS)}, got {game!r}")
    kind = kinds[0]
    if kind == "synthetic_clip":
        synthetic = game[kind]
        if not isinstance(synthetic, dict):
            raise InputError(f"synthetic_clip must be an object, got {synthetic!r}")
        for name in ("game_s", "still_s", "noise_sigma"):
            number(synthetic, name, 0.0)
        whole_number(synthetic, "seed", 0)
        return {"kind": kind, "name": f"synthetic clip (seed {synthetic['seed']})", "synthetic": synthetic}
    if not isinstance(game[kind], str) or not isinstance(game.get("hits"), str):
        raise InputError(f"{kind} and hits must be file or folder names, got {game!r}")
    labels = json.loads(_input_path(t, game["hits"]).read_text(encoding="utf-8"))
    hits = _c_t6_label_list(labels, "frame" if kind == "clip" else "t_s")  # also checks that labels is an object
    read = {"kind": kind, "name": game[kind], "labelled_by": labels.get("labelled_by", "?"), "labels": hits}
    if kind == "recording":
        read["recording"] = t.load_jsonl(str(_input_path(t, game[kind])))
    else:
        read["clip_dir"] = _input_path(t, game[kind])
        if not read["clip_dir"].is_dir():
            raise InputError(f"clip folder {game[kind]} not found")
        frames = _clip_frame_count(read["clip_dir"])
        if any(hit["frame"] >= frames for hit in hits):
            raise InputError(f"{game[kind]}: a labelled frame is past the last frame of the clip ({frames - 1})")
    return read


def _c_t6_inputs(t) -> dict:
    """params.json and the files it names; InputError (or a JSON or file error) when they cannot be used."""
    from vision.vision_config import load_vision_config

    params = t.load_json("params.json")
    if not isinstance(params, dict):
        raise InputError("params.json must be a JSON object")
    if not isinstance(params.get("games"), list) or not params["games"]:
        raise InputError("games must be a list of at least one game")
    games = [_c_t6_read_game(t, game) for game in params["games"]]
    has_clip = any(game["kind"] != "recording" for game in games)
    return {"games": games, "variables": _vision_variables(params["variables"]), "changed": params["variables"],
            "match_window_s": number(params, "match_window_s", 0.0),
            "min_found_fraction": number(params, "min_found_fraction", 0.0),
            "max_false_hits_per_min": number(params, "max_false_hits_per_min", 0.0),
            "read_maze_after_frames": whole_number(params, "read_maze_after_frames", 0) if has_clip else None,
            "config": load_vision_config(), "synthetic_config": _synthetic_plate_config()}


def _c_t6_load_simulation() -> Any:
    """simulate_game.py of C-T6, loaded by its path. It is never taken from --input, so an edited input folder
    cannot run code."""
    import importlib.util

    spec = importlib.util.spec_from_file_location("c_t6_simulate_game", C_T6_FIXTURE_DIR / "simulate_game.py")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module  # its dataclasses look their module up while the file runs
    spec.loader.exec_module(module)
    return module


def _c_t6_play_game(game: dict, inputs: dict, work_dir: Path) -> tuple[list[dict], list[dict], float]:
    """The labelled hits (t_s, wall_side), the detected hits and the minutes of one game."""
    from vision.maze_scan_path import DEFAULT_MAZE_FILES_DIR

    if game["kind"] == "recording":
        detected, minutes = _c_t6_recording_hits(game["recording"], inputs["variables"])
        return game["labels"], detected, minutes
    if game["kind"] == "synthetic_clip":
        clip_dir = work_dir / C_T6_SYNTHETIC_CLIP_FOLDER
        synthetic_setup = {**inputs, "config": inputs["synthetic_config"]}
        maze, labels = _c_t6_load_simulation().write_synthetic_clip(clip_dir, game["synthetic"],
                                                                    synthetic_setup["config"])
        detected, minutes, _ = _c_t6_play_clip(clip_dir, _maze_files_dir_with(maze, work_dir), synthetic_setup)
        return labels, detected, minutes
    detected, minutes, times_s = _c_t6_play_clip(game["clip_dir"], DEFAULT_MAZE_FILES_DIR, inputs)
    if any(hit["frame"] >= len(times_s) for hit in game["labels"]):
        raise InputError(f"{game['name']}: the clip played only {len(times_s)} frames")
    labels = [{"t_s": times_s[hit["frame"]], "wall_side": hit["wall_side"]} for hit in game["labels"]]
    return labels, detected, minutes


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
    import tempfile

    inputs = _checked_inputs(t, lambda: _c_t6_inputs(t),
                             lambda read: f"games: {', '.join(game['name'] for game in read['games'])}")
    if inputs is None:
        return
    if inputs["changed"]:
        print(f"  Vision variables changed from their defaults: {inputs['changed']}")
    labelled_total = found_total = false_total = 0
    minutes_total = 0.0
    with tempfile.TemporaryDirectory() as work:
        for number_of_game, game in enumerate(inputs["games"], start=1):
            work_dir = Path(work) / str(number_of_game)
            work_dir.mkdir()
            try:
                labels, detected, minutes = _c_t6_play_game(game, inputs, work_dir)
            except InputError as exc:
                t.check(f"{game['name']}: can be played", False, str(exc))
                return  # one input that cannot be used is one FAIL, not also the two checks over all games
            found, missed, false_hits = _c_t6_match(labels, detected, inputs["match_window_s"])
            print(f"  {game['name']}: {minutes:.1f} min, {len(labels)} labelled hits "
                  f"({game.get('labelled_by', 'the simulation')}), {len(detected)} detected")
            if missed:
                print(f"    missed: {_c_t6_times(missed)}")
            if false_hits:
                print(f"    false: {_c_t6_times(false_hits)}")
            labelled_total, found_total = labelled_total + len(labels), found_total + found
            false_total, minutes_total = false_total + len(false_hits), minutes_total + minutes
    found_share = found_total / labelled_total if labelled_total else 0.0
    t.check("labelled hits found", found_share >= inputs["min_found_fraction"],
            f"{found_total} of {labelled_total} ({C_T6_PERCENT * found_share:.0f} %), "
            f"at least {C_T6_PERCENT * inputs['min_found_fraction']:.0f} %")
    false_per_min = false_total / minutes_total if minutes_total else float("inf")
    t.check("false hits per minute", false_per_min <= inputs["max_false_hits_per_min"],
            f"{false_total} in {minutes_total:.1f} min = {false_per_min:.2f}, at most "
            f"{inputs['max_false_hits_per_min']:g}")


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


# ------------------------------------------------------------ C-T8
C_T8_STATE_CLEAR = "clear"  # IF-04 vision/edit_state states and reasons
C_T8_STATE_HAND_PRESENT = "hand_present"
C_T8_STATE_RESCANNING = "rescanning"
C_T8_REASON_NO_PATH = "no_path"
C_T8_ROUTE_VALID = "valid"  # IF-04 plan/route status
C_T8_ROUTE_NO_PATH = "no_path"
C_T8_DETECTION_VARIABLE = "edit_detection_enabled"
C_T8_START_READ_FRAME = 3  # detection off: read_maze for the start maze, once the camera has seen the markers
C_T8_LATE_READ_FRAMES = 10  # detection off: read_maze this many frames after the hand, when the plate is still
# D4 wall flags with the step to the neighbour behind each wall (row, col), written out here so that the test's own
# reachability does not come from the planner it checks.
C_T8_NEIGHBOURS = ((1, 1, 0), (2, 0, 1), (4, -1, 0), (8, 0, -1))


def _c_t8_reachable_cells(maze) -> set[tuple[int, int]]:
    """The cells from which the ball can roll to the exit cell (the exit cell too), by the test's own search."""
    reached, frontier = {maze.exit_cell}, [maze.exit_cell]
    while frontier:
        row, col = frontier.pop()
        for flag, step_row, step_col in C_T8_NEIGHBOURS:
            neighbour = (row + step_row, col + step_col)
            is_open = not maze.walls[row][col] & flag
            if is_open and 0 <= neighbour[0] < maze.rows and 0 <= neighbour[1] < maze.cols and neighbour not in reached:
                reached.add(neighbour)
                frontier.append(neighbour)
    return reached


def _c_t8_expected_path(maze) -> bool | None:
    """True when every cell reaches the exit, False when no other cell does (a closed exit), None in between: then
    whether there is a path depends on where the ball is, and the test does not say what to expect."""
    reached = len(_c_t8_reachable_cells(maze))
    if reached == maze.rows * maze.cols:
        return True
    return False if reached == 1 else None


def _c_t8_same_layout(first, second) -> bool:
    return first.walls == second.walls and first.exit_cell == second.exit_cell


def _c_t8_expected_id(after, inputs: dict) -> str | None:
    """maze_id Vision must give the maze after the change: the id of the maze file with that layout, or (None) a new
    id that is no maze file's (a changed maze gets a new immutable maze_id, IF-04)."""
    same = [maze for maze in inputs["mazes"] if _c_t8_same_layout(maze, after)]
    return same[0].maze_id if same else None


# ASSUMPTION (#60): until a maze change is recorded, the clips are synthetic camera frames (camera_frames.py): the
# plate is still for still_s, a hand is over the plate for hand_s (the layout changes halfway, under the hand), then
# the plate is still again for after_s. The ball rests at ball_mm. Recorded clips give the frames of the hand.
def _c_t8_synthetic_timeline(scenario: dict, synthetic: dict) -> dict:
    """Frames of the synthetic clip: the hand frames, the frame where the layout changes and, with detection off,
    the frames before which read_maze is sent."""
    fps_hz = synthetic["fps_hz"]
    still, hand, after = (round(synthetic[name] * fps_hz) for name in ("still_s", "hand_s", "after_s"))
    hand_frames = [still, still + hand - 1]
    read_frames = [] if scenario["detection"] else [C_T8_START_READ_FRAME, hand_frames[1] + C_T8_LATE_READ_FRAMES]
    return {"frames": still + hand + after, "hand_frames": hand_frames, "change_frame": still + hand // 2,
            "read_maze_frames": read_frames}


def _c_t8_write_synthetic_clip(scenario: dict, inputs: dict, timeline: dict, clip_dir: Path) -> None:
    import random

    from vision.tests.camera_frames import Lighting, apply_lighting, camera_frame, hand_polygons_mm, polygon_mask
    from vision.tests.clip_helpers import jittered_arrival_times_s, write_clip

    synthetic, config, start = inputs["synthetic"], inputs["config"], inputs["start"]
    after = scenario["after"] or start
    times_s = jittered_arrival_times_s(timeline["frames"], synthetic["fps_hz"], synthetic["jitter_ms"],
                                       random.Random(synthetic["seed"]))
    first_hand, last_hand = timeline["hand_frames"]
    # The plate is the same in many frames: it is drawn once per layout, and the light and noise of each frame come
    # after the hand.
    plates = {id(maze): camera_frame(maze, config, lighting=Lighting(), ball_mm=tuple(synthetic["ball_mm"]))
              for maze in (start, after)}
    hand = polygon_mask(hand_polygons_mm(tuple(synthetic["hand_mm"])), config, plates[id(start)].shape) > 0
    frames = []
    for frame_index in range(timeline["frames"]):
        frame = plates[id(start if frame_index < timeline["change_frame"] else after)].copy()
        if first_hand <= frame_index <= last_hand:
            frame[hand] = synthetic["hand_bgr"]
        light = Lighting(gain=synthetic["gain"], offset=synthetic["offset"], noise_sigma=synthetic["noise_sigma"],
                         blur_sigma_px=synthetic["blur_sigma_px"], seed=synthetic["seed"] + frame_index)
        frames.append(apply_lighting(frame, light))
    write_clip(clip_dir, frames, synthetic["fps_hz"], times_s)


def _c_t8_play_clip(clip_dir: Path, scenario: dict, timeline: dict, inputs: dict):
    """Play one clip through Vision as `python -m vision --clip` does (the edit detection in its own thread), with
    read_maze before the frames of the timeline. Returns the recording bus and the frame arrival times."""
    from vision.board_calibrator import BoardCalibrator
    from vision.frame_grabber import FrameGrabber
    from vision.maze_reader import MazeReader
    from vision.maze_scan_path import MazeScanPath
    from vision.tests.clip_helpers import CommandGrabber, RecordingBus
    from vision.vision_node import VisionNode

    config = inputs["config"]
    variables = _vision_variables({**inputs["variables_changes"], C_T8_DETECTION_VARIABLE: scenario["detection"]})
    calibrator = BoardCalibrator(config)
    scan_path = MazeScanPath(MazeReader(config.maze_grid, variables, calibrator),
                             is_plate_level=lambda: calibrator.is_plate_level, maze_files_dir=inputs["maze_files_dir"])
    grabber = CommandGrabber(FrameGrabber(config.frame_width_px, config.frame_height_px, config.camera_fps_hz),
                             {frame: READ_MAZE_COMMAND for frame in timeline["read_maze_frames"]})
    bus = RecordingBus()
    grabber.node = VisionNode(variables, grabber, bus, calibrator, clip_dir=clip_dir, maze_scan_path=scan_path)
    grabber.node.run()
    return bus, grabber.arrival_times_s


def _c_t8_edit_text(fields: dict) -> str:
    return f"{fields['state']}" + (f" ({fields['reason']})" if fields["reason"] else "") + f" {fields['maze_id']}"


def _check_c_t8_start(t, name: str, record: dict, start_id: str) -> bool:
    """Before the hand the start maze was scanned: clear with its maze_id. Else the clip says nothing about C-R8."""
    before = [fields for time_s, fields in record["edit"] if time_s < record["hand_s"]]
    is_usable = bool(before) and before[-1]["state"] == C_T8_STATE_CLEAR and before[-1]["maze_id"] == start_id
    t.check(f"{name}: clip usable (the start maze {start_id} is scanned before the hand)", is_usable,
            f"last edit_state before the hand: {_c_t8_edit_text(before[-1]) if before else 'none'}")
    return is_usable


def _check_c_t8_hand_present(t, name: str, record: dict, scenario: dict, hand_within_s: float) -> float | None:
    """C-R8: hand_present within hand_within_s of the first hand frame; with detection off never. Returns the time of
    the first hand_present after the hand came."""
    after_hand = [(time_s, fields) for time_s, fields in record["edit"] if time_s >= record["hand_s"]]
    present_s = next((time_s for time_s, fields in after_hand if fields["state"] == C_T8_STATE_HAND_PRESENT), None)
    if not scenario["detection"]:
        t.check(f"{name}: detection off, no hand_present", present_s is None,
                "none" if present_s is None else f"hand_present {present_s - record['hand_s']:.2f} s after the hand")
        return None
    delay_s = None if present_s is None else present_s - record["hand_s"]
    t.check(f"{name}: hand_present within {hand_within_s:g} s of the hand entering",
            delay_s is not None and delay_s <= hand_within_s,
            "no hand_present" if delay_s is None else f"after {delay_s:.2f} s")
    return present_s


def _check_c_t8_rescan(t, name: str, record: dict, edit_start_s: float, expected: dict) -> None:
    """hand_present (or read_maze), then rescanning, then clear with the new maze_id; no_path when the exit is
    closed (C-T8)."""
    after = [fields for time_s, fields in record["edit"] if time_s >= edit_start_s]
    rescan = next((index for index, fields in enumerate(after) if fields["state"] == C_T8_STATE_RESCANNING), None)
    final = after[-1] if after else None
    problems = []
    if rescan is None:
        problems.append("no rescanning")
    if final is None or final["state"] != C_T8_STATE_CLEAR:
        problems.append(f"ends {_c_t8_edit_text(final) if final else 'without edit_state'}")
    elif expected["maze_id"] is not None and final["maze_id"] != expected["maze_id"]:
        problems.append(f"clear with {final['maze_id']}, not {expected['maze_id']}")
    elif expected["has_path"] is not None and (final["reason"] == C_T8_REASON_NO_PATH) == expected["has_path"]:
        problems.append(f"reason {final['reason']}, a path {'is' if expected['has_path'] else 'is not'} there")
    reason = "" if expected["has_path"] is None else (", no_path" if not expected["has_path"] else ", no reason")
    t.check(f"{name}: then rescanning, then clear{reason}", not problems,
            "; ".join(problems) if problems else _c_t8_edit_text(final))


def _c_t8_new_maze(record: dict) -> tuple[float, dict] | None:
    """The last vision/maze after the hand came: the maze of the rescan."""
    after = [(time_s, fields) for time_s, fields in record["maze"] if time_s >= record["hand_s"]]
    return after[-1] if after else None


def _check_c_t8_new_maze(t, name: str, record: dict, expected: dict, inputs: dict) -> tuple[float, dict] | None:
    """After the change a new maze_id with the new walls (C-R8), also on plan/distance_map; unchanged walls keep the
    maze_id (5.5)."""
    new = _c_t8_new_maze(record)
    label = f"{name}: vision/maze and plan/distance_map " + (
        "keep the maze_id" if expected["is_unchanged"] else "with a new maze_id and the new walls")
    if new is None:
        t.check(label, False, "no vision/maze after the hand")
        return None
    time_s, fields = new
    after = expected["layout"]
    file_ids = {maze.maze_id for maze in inputs["mazes"]}
    if expected["maze_id"] is not None:
        is_id_right = fields["maze_id"] == expected["maze_id"]
    else:
        is_id_right = fields["maze_id"] not in file_ids
    is_layout_right = (fields["walls"] == [list(row) for row in after.walls]
                       and fields["exit_cell"] == {"row": after.exit_cell[0], "col": after.exit_cell[1]})
    # VisionNode publishes plan/distance_map right after vision/maze (IF-04: both carry the same maze_id).
    has_map = any(map_s >= time_s and map_fields["maze_id"] == fields["maze_id"]
                  for map_s, map_fields in record["distance_map"])
    t.check(label, is_id_right and is_layout_right and has_map,
            f"{fields['maze_id']} ({fields['source']})" + ("" if is_layout_right else ", other walls")
            + ("" if has_map else ", no plan/distance_map with that id"))
    return new


def _c_t8_frame_arrival_s(record: dict) -> dict[int, float]:
    """Arrival time of the frame of every vision/ball message, by its seq: published minus frame_age_ms (IF-04)."""
    return {fields["seq"]: time_s - fields["frame_age_ms"] / C_T5_MS_PER_S for time_s, fields in record["ball"]}


def _check_c_t8_routes_stop(t, name: str, record: dict, present_s: float, new_maze_s: float) -> None:
    """C.8: a hand in the playfield stops the routes until a new scan is valid.

    ASSUMPTION (#60, as the one-frame tolerance of C-T5): the edit state is decided in its own thread and reaches the
    frame loop with its next round, so the first frame that arrives after hand_present was published may still carry
    the old route (one frame period, about 33 ms). The routes of every later frame count."""
    arrival_s = _c_t8_frame_arrival_s(record)
    later_arrivals_s = sorted(time_s for time_s in arrival_s.values() if time_s >= present_s)
    if not later_arrivals_s:
        t.check(f"{name}: no plan/route from hand_present until the new scan (C.8)", False, "no frame after it")
        return
    first_frame_s = later_arrivals_s[0]
    stopped = [fields for time_s, fields in record["route"]
               if time_s < new_maze_s and arrival_s.get(fields["ball_seq"], time_s) > first_frame_s]
    t.check(f"{name}: no plan/route from hand_present until the new scan (C.8)", not stopped,
            f"{len(stopped)} routes of {sorted({fields['maze_id'] for fields in stopped})} in between" if stopped
            else f"none in {new_maze_s - present_s:.1f} s")


def _check_c_t8_new_routes(t, name: str, record: dict, new_maze: tuple[float, dict], expected: dict) -> None:
    """C-R8: after the new maze every route is on it (old routes are never published again), and one comes; its
    status is no_path when the exit cannot be reached."""
    new_maze_s, maze_fields = new_maze
    after = [fields for time_s, fields in record["route"] if time_s >= new_maze_s]
    old = sorted({fields["maze_id"] for fields in after if fields["maze_id"] != maze_fields["maze_id"]})
    statuses = sorted({fields["status"] for fields in after})
    status_problem = None
    if expected["has_path"] is not None:
        expected_status = C_T8_ROUTE_VALID if expected["has_path"] else C_T8_ROUTE_NO_PATH
        status_problem = None if statuses == [expected_status] else f"status {statuses}, not {expected_status}"
    t.check(f"{name}: after the new scan only routes of {maze_fields['maze_id']}", bool(after) and not old
            and status_problem is None, f"{len(after)} routes, status {statuses}" + (
                f"; routes of the old maze {old}" if old else "") + (f"; {status_problem}" if status_problem else ""))


def _c_t8_expected(scenario: dict, inputs: dict) -> dict:
    after = scenario["after"]
    if after is None:
        return {"layout": inputs["start"], "maze_id": inputs["start"].maze_id, "is_unchanged": True,
                "has_path": _c_t8_expected_path(inputs["start"])}
    return {"layout": after, "maze_id": _c_t8_expected_id(after, inputs), "is_unchanged": False,
            "has_path": _c_t8_expected_path(after)}


def _check_c_t8_scenario(t, scenario: dict, inputs: dict, work_dir: Path) -> None:
    name = scenario["name"]
    timeline = scenario["timeline"]
    if inputs["synthetic"] is None:
        clip_dir = t.fixture_dir / name
    else:
        clip_dir = work_dir / name
        _c_t8_write_synthetic_clip(scenario, inputs, timeline, clip_dir)
    if not clip_dir.is_dir():
        t.check(f"{name}: clip usable (the start maze is scanned before the hand)", False, f"no {name}/ clip")
        return
    bus, arrival_times_s = _c_t8_play_clip(clip_dir, scenario, timeline, inputs)
    first_hand, last_hand = timeline["hand_frames"]
    if last_hand >= len(arrival_times_s):
        t.check(f"{name}: clip usable (the start maze is scanned before the hand)", False,
                f"hand_frames end at {last_hand}, the clip has {len(arrival_times_s)} frames")
        return
    from shared import topics as T

    record = {"hand_s": arrival_times_s[first_hand], "edit": bus.timed_messages(T.VISION_EDIT_STATE),
              "ball": bus.timed_messages(T.VISION_BALL),
              "maze": bus.timed_messages(T.VISION_MAZE), "distance_map": bus.timed_messages(T.PLAN_DISTANCE_MAP),
              "route": bus.timed_messages(T.PLAN_ROUTE)}
    if not _check_c_t8_start(t, name, record, inputs["start"].maze_id):
        return
    expected = _c_t8_expected(scenario, inputs)
    present_s = _check_c_t8_hand_present(t, name, record, scenario, inputs["hand_within_s"])
    edit_start_s = present_s if present_s is not None else record["hand_s"]
    if not scenario["detection"]:
        edit_start_s = arrival_times_s[timeline["read_maze_frames"][-1]]
    _check_c_t8_rescan(t, name, record, edit_start_s, expected)
    new_maze = _check_c_t8_new_maze(t, name, record, expected, inputs)
    if new_maze is None:
        return
    if present_s is not None:
        _check_c_t8_routes_stop(t, name, record, present_s, new_maze[0])
    _check_c_t8_new_routes(t, name, record, new_maze, expected)


def _c_t8_check_synthetic(synthetic: dict) -> None:
    """The fields of `synthetic`: the plate must be still longer than edit_clear_time_s before and after the hand."""
    whole_number(synthetic, "seed", 0)
    for name in ("fps_hz", "still_s", "hand_s", "after_s"):
        number(synthetic, name, minimum=0.0)
    if synthetic["fps_hz"] < 1.0 or round(synthetic["hand_s"] * synthetic["fps_hz"]) < 1:
        raise InputError("fps_hz must be at least 1 and the hand must be there for one frame at least")
    number(synthetic, "jitter_ms", minimum=0.0)
    number(synthetic, "gain", minimum=0.0)
    number(synthetic, "offset")
    number(synthetic, "noise_sigma", minimum=0.0)
    number(synthetic, "blur_sigma_px", minimum=0.0)
    whole_numbers(synthetic, "hand_bgr", C_T5_COLOUR_CHANNELS, 0, C_T5_MAX_LEVEL)
    numbers(synthetic, "hand_mm", 2)
    numbers(synthetic, "ball_mm", 2)


def _c_t8_recorded_timeline(scenario: dict) -> dict:
    """A recorded scenario gives its hand frames and, with detection off, the frames before which read_maze is sent
    (the start maze, then the changed one)."""
    first, last = whole_numbers(scenario, "hand_frames", 2, 1)
    if first > last:
        raise InputError(f"{scenario['name']}: hand_frames must be [first, last], got {[first, last]}")
    if scenario["detection"]:
        return {"hand_frames": [first, last], "read_maze_frames": []}
    reads = whole_numbers(scenario, "read_maze_frames", 2, 0)
    if not reads[0] < first <= last < reads[1]:
        raise InputError(f"{scenario['name']}: read_maze_frames must be one frame before and one after the hand")
    return {"hand_frames": [first, last], "read_maze_frames": reads}


def _c_t8_scenarios(t, params: dict) -> list[dict]:
    """The scenarios, at least one, each with its own folder name; `after` is the layout after the change."""
    from shared.mazes import MazeGrid

    scenarios = params["scenarios"]
    if not isinstance(scenarios, list) or not scenarios or not all(isinstance(item, dict) for item in scenarios):
        raise InputError(f"scenarios must be a list of at least one scenario, got {scenarios!r}")
    names = [scenario["name"] for scenario in scenarios]
    if not all(_is_folder_name(name) for name in names) or len(set(names)) != len(names):
        raise InputError(f"every scenario needs a name of its own, a folder name without / or \\, got {names}")
    checked = []
    for scenario in scenarios:
        if not isinstance(scenario["detection"], bool):
            raise InputError(f"{scenario['name']}: detection must be true or false")
        timeline = (_c_t8_recorded_timeline(scenario) if params["synthetic"] is None
                    else _c_t8_synthetic_timeline(scenario, params["synthetic"]))
        after_file = scenario["after_maze_file"]
        after = None if after_file is None else MazeGrid.load(str(_input_path(t, after_file)))
        if after is not None and not after.validate():
            raise InputError(f"{scenario['name']}: {after_file} is not a valid maze")
        checked.append({**scenario, "after": after, "timeline": timeline})
    return checked


def _c_t8_read_inputs(t) -> dict:
    params = t.load_json("params.json")
    mazes = _c_t3_maze_files(t, params["maze_files"])
    start_file = params["start_maze_file"]
    if start_file not in params["maze_files"]:
        raise InputError(f"start_maze_file {start_file!r} must be one of maze_files")
    synthetic = params["synthetic"]
    if synthetic is not None:
        _c_t8_check_synthetic(synthetic)
    _vision_variables(params["variables"])  # checked here; every scenario sets edit_detection_enabled on top
    return {"hand_within_s": number(params, "hand_within_s", minimum=0.0), "mazes": mazes,
            "start": mazes[params["maze_files"].index(start_file)], "synthetic": synthetic,
            "scenarios": _c_t8_scenarios(t, params), "config": _vision_config(t, params["vision_config"]),
            "variables_changes": params["variables"]}


def _c_t8_summary(inputs: dict) -> str:
    return (f"start {inputs['start'].maze_id}, {len(inputs['scenarios'])} scenarios, hand_present within "
            f"{inputs['hand_within_s']:g} s")


@suite.test("C-T8", "Maze change", requirement="C-R8")
def c_t8(t):
    import logging
    import tempfile

    inputs = _checked_inputs(t, lambda: _c_t8_read_inputs(t), _c_t8_summary)
    if inputs is None:
        return
    # VisionNode logs every failed scan as a warning; the checks below report them.
    logging.getLogger("vision").setLevel(logging.ERROR)
    with tempfile.TemporaryDirectory() as work:
        inputs["maze_files_dir"] = _c_t3_maze_files_dir(inputs["mazes"], Path(work))
        for scenario in inputs["scenarios"]:
            _check_c_t8_scenario(t, scenario, inputs, Path(work))


# ------------------------------------------------------------ C-T9
C_T9_STATE_CLEAR = "clear"  # IF-04 vision/edit_state states
C_T9_STATE_HAND_PRESENT = "hand_present"
C_T9_SHOWN_TIMES = 5  # the detail names the times of the first few hand_present


# ASSUMPTION (#61): until play is recorded with the camera, the clip is synthetic camera frames (camera_frames.py):
# the plate is still for still_s (Vision reads the maze by itself), then for play_s it tilts (a perspective and a turn
# that swing with tilt_period_s), the ball rolls round a circle and the shadow of a hand above the plate crosses it
# (the hand outline, darker by shadow_gain). No hand is ever on the plate. play_s is shorter than the 5 min of C-R9 so
# that the test runs in about a minute; set it to 300 for the full length.
def _c_t9_synthetic_frame(t_s: float, maze, config, synthetic: dict, frame_index: int):
    import numpy as np

    from vision.tests.camera_frames import (CameraPose, Lighting, apply_lighting, camera_frame, hand_polygons_mm,
                                            polygon_mask)

    play_s = max(0.0, t_s - synthetic["still_s"])
    swing = math.sin(2 * math.pi * play_s / synthetic["tilt_period_s"]) if play_s > 0 else 0.0
    pose = CameraPose(perspective_per_mm=synthetic["max_perspective_per_mm"] * swing,
                      rotation_deg=synthetic["max_rotation_deg"] * swing)
    ball_mm = None
    if play_s > 0:
        angle = 2 * math.pi * play_s / synthetic["ball_period_s"]
        ball_mm = (synthetic["ball_radius_mm"] * math.cos(angle), synthetic["ball_radius_mm"] * math.sin(angle))
    else:
        ball_mm = (synthetic["ball_radius_mm"], 0.0)
    frame = camera_frame(maze, config, pose, Lighting(), ball_mm)
    if play_s > 0:
        # the shadow crosses the plate from +x to -x and back, at y = shadow_y_mm
        sweep = math.sin(2 * math.pi * play_s / synthetic["shadow_period_s"])
        shadow_mm = (synthetic["shadow_reach_mm"] * sweep, synthetic["shadow_y_mm"])
        shadow = polygon_mask(hand_polygons_mm(shadow_mm), config, frame.shape, pose) > 0
        frame[shadow] = (frame[shadow].astype(np.float64) * synthetic["shadow_gain"]).astype(np.uint8)
    light = Lighting(noise_sigma=synthetic["noise_sigma"], blur_sigma_px=synthetic["blur_sigma_px"],
                     seed=synthetic["seed"] + frame_index)
    return apply_lighting(frame, light)


def _c_t9_write_synthetic_clip(inputs: dict, clip_dir: Path) -> None:
    import random

    from vision.tests.clip_helpers import jittered_arrival_times_s, write_clip

    synthetic = inputs["synthetic"]
    frame_count = round((synthetic["still_s"] + synthetic["play_s"]) * synthetic["fps_hz"])
    times_s = jittered_arrival_times_s(frame_count, synthetic["fps_hz"], synthetic["jitter_ms"],
                                       random.Random(synthetic["seed"]))
    frames = [_c_t9_synthetic_frame(t_s, inputs["maze"], inputs["config"], synthetic, index)
              for index, t_s in enumerate(times_s)]
    write_clip(clip_dir, frames, synthetic["fps_hz"], times_s)


def _c_t9_play_clip(clip_dir: Path, inputs: dict, maze_files_dir: Path):
    """Play the clip through Vision as `python -m vision --clip` does, the edit detection in its own thread; the
    maze is read by Vision itself once the plate is still. Returns vision/edit_state with publish times and the
    time of the last frame."""
    from shared import topics as T
    from vision.board_calibrator import BoardCalibrator
    from vision.frame_grabber import FrameGrabber
    from vision.maze_reader import MazeReader
    from vision.maze_scan_path import MazeScanPath
    from vision.tests.clip_helpers import CommandGrabber, RecordingBus
    from vision.vision_node import VisionNode

    config, variables = inputs["config"], inputs["variables"]
    calibrator = BoardCalibrator(config)
    scan_path = MazeScanPath(MazeReader(config.maze_grid, variables, calibrator),
                             is_plate_level=lambda: calibrator.is_plate_level, maze_files_dir=maze_files_dir)
    grabber = CommandGrabber(FrameGrabber(config.frame_width_px, config.frame_height_px, config.camera_fps_hz), {})
    bus = RecordingBus()
    grabber.node = VisionNode(variables, grabber, bus, calibrator, clip_dir=clip_dir, maze_scan_path=scan_path)
    grabber.node.run()
    return bus.timed_messages(T.VISION_EDIT_STATE), bus.published[-1][2] if bus.published else None


def _c_t9_largest_gap_s(times_s: list[float], end_s: float) -> float:
    """The longest time without vision/edit_state from the first of times_s to end_s (the end counts too)."""
    edges = [*times_s, end_s]
    return max((later - earlier for earlier, later in zip(edges, edges[1:])), default=0.0)


def _check_c_t9_clip(t, name: str, inputs: dict, clip_dir: Path, maze_files_dir: Path) -> None:
    from collections import Counter

    edit, end_s = _c_t9_play_clip(clip_dir, inputs, maze_files_dir)
    first_clear = next((index for index, (_, fields) in enumerate(edit) if fields["state"] == C_T9_STATE_CLEAR), None)
    counts = Counter((fields["state"], fields["reason"]) for _, fields in edit)
    print(f"  {name}: {len(edit)} vision/edit_state: "
          + ", ".join(f"{state}/{reason} {count}" for (state, reason), count in sorted(counts.items(), key=str)))
    t.check(f"{name}: clip usable (Vision read the maze: edit_state clear)", first_clear is not None,
            "clear at " + f"{edit[first_clear][0] - edit[0][0]:.1f} s" if first_clear is not None else "never clear")
    if first_clear is not None:
        _check_c_t9_play(t, name, inputs, edit[first_clear:], end_s)
    # a hand_present at any time of the clip is a false pause, also before the maze was read
    hands = [time_s - edit[0][0] for time_s, fields in edit if fields["state"] == C_T9_STATE_HAND_PRESENT]
    shown = ", ".join(f"{time_s:.1f} s" for time_s in hands[:C_T9_SHOWN_TIMES])
    t.check(f"{name}: no hand_present", bool(edit) and not hands,
            f"{len(hands)} hand_present, first at {shown}" if hands
            else f"none in {len(edit)} edit_state" if edit else "no vision/edit_state at all")


def _check_c_t9_play(t, name: str, inputs: dict, play: list, end_s: float) -> None:
    """The length of the play (recorded clips) and the edit_state repeats, from the first clear to the clip end."""
    play_s = end_s - play[0][0]
    if inputs["synthetic"] is None:
        t.check(f"{name}: at least {inputs['min_duration_s']:g} s of play after the maze was read",
                play_s >= inputs["min_duration_s"], f"{play_s:.1f} s")
    else:
        print(f"  {name}: synthetic clip, {play_s:.1f} s of play (the {inputs['min_duration_s']:g} s apply to a "
              f"recorded clip)")
    gap_s = _c_t9_largest_gap_s([time_s for time_s, _ in play], end_s)
    t.check(f"{name}: vision/edit_state published the whole time", gap_s <= inputs["max_edit_state_gap_s"],
            f"longest gap {gap_s:.1f} s, at most {inputs['max_edit_state_gap_s']:g} s")


def _c_t9_check_synthetic(synthetic: dict) -> None:
    whole_number(synthetic, "seed", 0)
    number(synthetic, "fps_hz", minimum=1.0)
    for name in ("still_s", "play_s", "jitter_ms", "noise_sigma", "blur_sigma_px", "max_perspective_per_mm",
                 "max_rotation_deg", "ball_radius_mm", "shadow_reach_mm"):
        number(synthetic, name, minimum=0.0)
    for name in ("tilt_period_s", "ball_period_s", "shadow_period_s"):
        if number(synthetic, name, minimum=0.0) <= 0:
            raise InputError(f"{name} must be above 0")
    number(synthetic, "shadow_y_mm")
    if not 0.0 <= number(synthetic, "shadow_gain", minimum=0.0) <= 1.0:
        raise InputError("shadow_gain must be from 0 to 1 (a shadow only darkens)")


def _c_t9_read_inputs(t) -> dict:
    from shared.mazes import MazeGrid

    params = t.load_json("params.json")
    synthetic = params["synthetic"]
    clips = params["clips"]
    if synthetic is not None:
        _c_t9_check_synthetic(synthetic)
    elif not isinstance(clips, list) or not clips or not all(_is_folder_name(name) for name in clips):
        raise InputError(f"clips must be a list of clip folder names (without / or \\), got {clips!r}")
    maze = MazeGrid.load(str(_input_path(t, params["maze_file"])))
    if not maze.validate():
        raise InputError(f"{params['maze_file']} is not a valid maze")
    return {"synthetic": synthetic, "clips": clips, "maze": maze, "config": _vision_config(t, params["vision_config"]),
            "variables": _vision_variables(params["variables"]),
            "min_duration_s": number(params, "min_duration_s", minimum=0.0),
            "max_edit_state_gap_s": number(params, "max_edit_state_gap_s", minimum=0.0)}


def _c_t9_summary(inputs: dict) -> str:
    if inputs["synthetic"] is not None:
        return (f"synthetic clip: {inputs['synthetic']['still_s']:g} s still, {inputs['synthetic']['play_s']:g} s of "
                f"play on {inputs['maze'].maze_id}")
    return f"recorded clips {inputs['clips']}"


@suite.test("C-T9", "False pauses", requirement="C-R9")
def c_t9(t):
    import logging
    import tempfile

    inputs = _checked_inputs(t, lambda: _c_t9_read_inputs(t), _c_t9_summary)
    if inputs is None:
        return
    vision_log = logging.getLogger("vision")
    level = vision_log.level
    vision_log.setLevel(logging.ERROR)  # VisionNode logs failed scans as warnings; the checks report what matters
    try:
        with tempfile.TemporaryDirectory() as work:
            maze_files_dir = _c_t3_maze_files_dir([inputs["maze"]], Path(work))
            if inputs["synthetic"] is not None:
                clip_dir = Path(work) / "play"
                _c_t9_write_synthetic_clip(inputs, clip_dir)
                _check_c_t9_clip(t, "play", inputs, clip_dir, maze_files_dir)
                return
            for name in inputs["clips"]:
                clip_dir = t.fixture_dir / name
                if not clip_dir.is_dir():
                    t.check(f"{name}: clip usable (Vision read the maze: edit_state clear)", False, f"no {name}/ clip")
                    continue
                _check_c_t9_clip(t, name, inputs, clip_dir, maze_files_dir)
    finally:
        vision_log.setLevel(level)


if __name__ == "__main__":
    suite.main()
