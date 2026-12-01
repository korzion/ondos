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
from vision.tests.input_fields import (InputError, number, number_range, numbers, whole_number,  # noqa: E402
                                       whole_numbers)

suite = TestSuite(__file__)


@suite.test("C-T1", "Position accuracy", requirement="C-R1")
def c_t1(t):
    t.not_implemented()


@suite.test("C-T2", "Delay", requirement="C-R2")
def c_t2(t):
    t.not_implemented()


# ------------------------------------------------------------ inputs of the clip tests (C-T3, C-T5)
INPUTS_CHECK = "inputs: params.json and the files it names can be used"


def _input_path(t, name: str) -> Path:
    """A name in the input folder, or a path from the repository root such as shared/mazes/demo.json."""
    path = t.fixture_dir / name
    return path if path.exists() else Path(__file__).resolve().parents[1] / name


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


# ------------------------------------------------------------ C-T3
C_T3_READ_MAZE = {"cmd": "read_maze", "mode": None, "file": None, "speed": None}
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


class _CT3ReadMazeGrabber:
    """The FrameGrabber of VisionNode, which sends read_maze once after_frames frames have been read, as the
    Control Station would while the plate is still."""

    def __init__(self, grabber, after_frames: int) -> None:
        self.node = None
        self._grabber = grabber
        self._after_frames = after_frames
        self._frames_read = 0

    def open_clip(self, clip_dir: Path) -> bool:
        return self._grabber.open_clip(clip_dir)

    def read(self):
        if self._frames_read == self._after_frames:
            self.node.on_command(C_T3_READ_MAZE)
        self._frames_read += 1
        return self._grabber.read()

    def is_clip_finished(self) -> bool:
        return self._grabber.is_clip_finished()

    def close(self) -> None:
        self._grabber.close()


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
    from vision.tests.clip_helpers import RecordingBus
    from vision.vision_node import VisionNode

    config, variables = setup["config"], setup["variables"]
    calibrator = BoardCalibrator(config)
    scan_path = _CT3OutcomeRecorder(MazeScanPath(MazeReader(config.maze_grid, variables, calibrator),
                                                   is_plate_level=lambda: calibrator.is_plate_level,
                                                   maze_files_dir=setup["maze_files_dir"]))
    grabber = _CT3ReadMazeGrabber(FrameGrabber(config.frame_width_px, config.frame_height_px,
                                                 config.camera_fps_hz), setup["read_maze_after_frames"])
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


# ------------------------------------------------------------ C-T5
C_T5_MS_PER_S = 1000.0
# The hand seen from above, in board mm around its centre: the palm, four fingers towards -x and the arm towards +x
# (it comes in from the right edge of the plate).
C_T5_PALM_HALF_LENGTH_MM = 45.0
C_T5_PALM_HALF_WIDTH_MM = 50.0
C_T5_FINGER_COUNT = 4
C_T5_FINGER_WIDTH_MM = 16.0
C_T5_FINGER_LENGTH_MM = 65.0
C_T5_FINGER_ROOT_FRACTION = 0.6  # the fingers start this part of the palm half length away from the palm centre
C_T5_ARM_HALF_WIDTH_MM = 30.0
C_T5_ARM_LENGTH_MM = 250.0  # past the plate edge
C_T5_START_GAP_MM = 5.0  # gap between the fingertips and the ball before the hand slides in
C_T5_OUTLINE_POINTS = 32  # a round outline (palm, ball) is drawn as a polygon, so it is projected like the plate
C_T5_FULL_TURN_RAD = 2 * math.pi
C_T5_COLOUR_CHANNELS = 3  # hand_bgr: blue, green, red
C_T5_MAX_LEVEL = 255
C_T5_PATH_SEPARATORS = ("/", "\\")  # both, so a name is checked the same way on Windows and Linux
C_T5_NOT_FOLDER_NAMES = ("", ".", "..")


def _c_t5_outline_mm(centre_mm, half_x_mm: float, half_y_mm: float):
    """An ellipse around centre_mm as a polygon of board points."""
    import numpy as np

    angles = np.linspace(0.0, C_T5_FULL_TURN_RAD, C_T5_OUTLINE_POINTS, endpoint=False)
    return np.stack([centre_mm[0] + half_x_mm * np.cos(angles), centre_mm[1] + half_y_mm * np.sin(angles)], axis=1)


def _c_t5_box_mm(left_mm: float, right_mm: float, bottom_mm: float, top_mm: float):
    import numpy as np

    return np.array([[left_mm, bottom_mm], [right_mm, bottom_mm], [right_mm, top_mm], [left_mm, top_mm]])


def _c_t5_hand_mm(centre_mm) -> list:
    """The polygons of the hand (palm, fingers, arm) with the palm centre at centre_mm."""
    x_mm, y_mm = centre_mm
    finger_right_mm = x_mm - C_T5_FINGER_ROOT_FRACTION * C_T5_PALM_HALF_LENGTH_MM
    finger_step_mm = 2 * C_T5_PALM_HALF_WIDTH_MM / C_T5_FINGER_COUNT
    fingers = []
    for finger in range(C_T5_FINGER_COUNT):
        finger_centre_y_mm = y_mm - C_T5_PALM_HALF_WIDTH_MM + (finger + 0.5) * finger_step_mm
        fingers.append(_c_t5_box_mm(finger_right_mm - C_T5_FINGER_LENGTH_MM, finger_right_mm,
                                    finger_centre_y_mm - C_T5_FINGER_WIDTH_MM / 2,
                                    finger_centre_y_mm + C_T5_FINGER_WIDTH_MM / 2))
    arm = _c_t5_box_mm(x_mm, x_mm + C_T5_ARM_LENGTH_MM, y_mm - C_T5_ARM_HALF_WIDTH_MM, y_mm + C_T5_ARM_HALF_WIDTH_MM)
    return [_c_t5_outline_mm(centre_mm, C_T5_PALM_HALF_LENGTH_MM, C_T5_PALM_HALF_WIDTH_MM), *fingers, arm]


def _c_t5_hand_reach_mm() -> float:
    """How far the fingertips reach towards -x from the palm centre."""
    return C_T5_FINGER_ROOT_FRACTION * C_T5_PALM_HALF_LENGTH_MM + C_T5_FINGER_LENGTH_MM


def _c_t5_mask(polygons_mm: list, board_to_pixel, frame_shape):
    """The frame pixels the polygons cover."""
    import cv2
    import numpy as np

    mask = np.zeros(frame_shape[:2], dtype=np.uint8)
    for polygon_mm in polygons_mm:
        polygon_px = cv2.perspectiveTransform(polygon_mm.reshape(1, -1, 2).astype(np.float64), board_to_pixel)
        cv2.fillPoly(mask, [np.round(polygon_px[0]).astype(np.int32)], 1)
    return mask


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
    out_offset_mm = _c_t5_hand_reach_mm() + _c_t5_ball_radius_mm() + C_T5_START_GAP_MM
    return (1.0 - slid_fraction) * out_offset_mm


def _c_t5_arrival_times_s(clip: dict, synthetic: dict, rng) -> list[float]:
    """Frame arrival times every 1 / fps_hz, each moved by up to jitter_ms (and never before the previous one)."""
    from vision.tests.clip_helpers import CLIP_PLAYBACK_START_S

    period_s = 1.0 / clip["fps_hz"]
    jitter_s = synthetic["jitter_ms"] / C_T5_MS_PER_S
    times_s = [CLIP_PLAYBACK_START_S]
    for frame in range(1, clip["frames"]):
        planned_s = CLIP_PLAYBACK_START_S + frame * period_s + rng.uniform(-jitter_s, jitter_s)
        times_s.append(max(planned_s, times_s[-1]))
    return times_s


def _c_t5_write_synthetic_clip(clip: dict, maze, config, synthetic: dict, clip_dir: Path) -> list[int] | None:
    """One clip of the ball covered by the hand. Returns [first, last] frame where the hand hides any part of the
    ball: the test's own record of the cover; None when the hand never hides it (the ball left the frame, say)."""
    import random

    from vision.tests.camera_frames import CameraPose, Lighting, apply_lighting, board_to_pixel_matrix, camera_frame
    from vision.tests.clip_helpers import write_clip

    rng = random.Random(synthetic["seed"])
    times_s = _c_t5_arrival_times_s(clip, synthetic, rng)
    board_to_pixel = board_to_pixel_matrix(config, CameraPose())
    frames, hidden = [], []
    for frame_index, t_s in enumerate(times_s):
        ball_mm = _c_t5_ball_mm(clip, t_s)
        frame = camera_frame(maze, config, CameraPose(), Lighting(), ball_mm)
        offset_mm = _c_t5_hand_offset_mm(clip, frame_index)
        if offset_mm is not None:
            hand = _c_t5_mask(_c_t5_hand_mm((ball_mm[0] + offset_mm, ball_mm[1])), board_to_pixel, frame.shape)
            ball = _c_t5_mask([_c_t5_outline_mm(ball_mm, _c_t5_ball_radius_mm(), _c_t5_ball_radius_mm())],
                              board_to_pixel, frame.shape)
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


def _c_t5_is_folder_name(name) -> bool:
    """A clip name is a folder in the input (or the temporary) folder, never a path out of it ("../x")."""
    return (isinstance(name, str) and name not in C_T5_NOT_FOLDER_NAMES
            and not any(separator in name for separator in C_T5_PATH_SEPARATORS))


def _c_t5_clips(params: dict) -> list[dict]:
    """The clips of the input, at least one, each with its own name and the fields of its kind."""
    clips = params["clips"]
    if not isinstance(clips, list) or not clips or not all(isinstance(clip, dict) for clip in clips):
        raise InputError(f"clips must be a list of at least one clip, got {clips!r}")
    names = [clip["name"] for clip in clips]
    if not all(_c_t5_is_folder_name(name) for name in names) or len(set(names)) != len(names):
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
