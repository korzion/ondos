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


@suite.test("C-T2", "Delay", requirement="C-R2")
def c_t2(t):
    t.not_implemented()


# ------------------------------------------------------------ C-T3
C_T3_READ_MAZE = {"cmd": "read_maze", "mode": None, "file": None, "speed": None}
C_T3_SCAN_CLIP_PREFIX = "scan-"
C_T3_EXIT_HIDDEN_CLIP = "exit-hidden"
C_T3_UNSTABLE_CLIP = "unstable"
C_T3_REASON_EXIT_HIDDEN = "exit_hidden"  # IF-04 edit_state reasons
C_T3_REASON_SCAN_DIFFERS = "scan_differs"
C_T3_SOURCE_FILE_CHECKED = "file_checked"  # IF-04 vision/maze source: a maze file confirmed by the scan
C_T3_CHANGED_WALL_CELL = (3, 3)  # the unstable clip moves the E wall of this inner cell in every second frame
C_T3_PLAYBACK_START_S = 0.0
C_T3_NOISE_SEEDS = 2**31  # each synthetic clip draws the seed of its camera noise from this range


def _input_path(t, name: str) -> Path:
    """A name in the input folder, or a path from the repository root such as shared/mazes/demo.json."""
    path = t.fixture_dir / name
    return path if path.exists() else Path(__file__).resolve().parents[1] / name


class _CT3RecordingBus:
    """Stands in for the shared Bus of VisionNode: keeps what it publishes (with the seq of the envelope, which
    VisionNode reads back), delivers nothing."""

    def __init__(self) -> None:
        self.published: list[tuple[str, dict | bytes]] = []
        self._next_seq: dict[str, int] = {}

    def subscribe(self, pattern: str, callback) -> None:
        pass

    def connect(self) -> None:
        pass

    def close(self) -> None:
        pass

    def publish(self, topic: str, fields: dict | bytes) -> dict | bytes:
        seq = self._next_seq.get(topic, 0)
        self._next_seq[topic] = seq + 1
        msg = {**fields, "seq": seq} if isinstance(fields, dict) else fields
        self.published.append((topic, msg))
        return msg

    def messages(self, topic: str) -> list[dict]:
        return [fields for published_topic, fields in self.published if published_topic == topic]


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

    def feed(self, frame):
        outcome = self._scan_path.feed(frame)
        if outcome is not None:
            self.outcomes.append(outcome)
        return outcome


def _c_t3_scan_clip(clip_dir: Path, setup: dict) -> tuple[list[dict], list]:
    """Play one clip through Vision as `python -m vision --clip` does, with read_maze after the first frames.
    Returns the vision/maze messages and the scan outcomes."""
    from vision.board_calibrator import BoardCalibrator
    from vision.frame_grabber import FrameGrabber
    from vision.maze_reader import MazeReader
    from vision.maze_scan_path import MazeScanPath
    from vision.vision_node import VisionNode

    config, variables = setup["config"], setup["variables"]
    calibrator = BoardCalibrator(config)
    scan_path = _CT3OutcomeRecorder(MazeScanPath(MazeReader(config.maze_grid, variables, calibrator),
                                                   setup["maze_files_dir"]))
    grabber = _CT3ReadMazeGrabber(FrameGrabber(config.frame_width_px, config.frame_height_px,
                                                 config.camera_fps_hz), setup["read_maze_after_frames"])
    bus = _CT3RecordingBus()
    grabber.node = VisionNode(variables, grabber, bus, calibrator, clip_dir=clip_dir, maze_scan_path=scan_path)
    grabber.node.run()
    return bus.messages("vision/maze"), scan_path.outcomes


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
    from shared.mazes.maze_grid import WALL_E, WALL_N, WALL_S, WALL_W

    walls, rows, cols = fields["walls"], fields["rows"], fields["cols"]
    problems = []
    for row in range(rows):
        for col in range(cols):
            flags = walls[row][col]
            border = ((row == 0, WALL_S), (row == rows - 1, WALL_N), (col == 0, WALL_W), (col == cols - 1, WALL_E))
            if any(is_on_border and not flags & side for is_on_border, side in border):
                problems.append(f"open border at {row},{col}")
            if col + 1 < cols and bool(flags & WALL_E) != bool(walls[row][col + 1] & WALL_W):
                problems.append(f"E/W walls disagree at {row},{col}")
            if row + 1 < rows and bool(flags & WALL_N) != bool(walls[row + 1][col] & WALL_S):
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
    if not clip_dir.exists():
        print(f"  no {clip_dir.name}/ clip in the input: \"{name}\" is not checked")
        return
    published, outcomes = _c_t3_scan_clip(clip_dir, setup)
    reasons = [outcome.reason for outcome in outcomes]
    t.check(f"{name}: {reason}, nothing published", not published and reasons == [reason],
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


def _c_t3_write_clip(clip_dir: Path, frames: list, fps_hz: float) -> None:
    """A clip folder in the format of `python -m vision --record` (video.avi, arrival_times.csv)."""
    from vision.clip_writer import ClipWriter

    writer = ClipWriter(clip_dir, fps_hz)
    for index, frame in enumerate(frames):
        writer.write(frame, C_T3_PLAYBACK_START_S + index / fps_hz)
    writer.close()


def _c_t3_frames(mazes: list, config, pose, light, ball_mm=None) -> list:
    """One frame per maze in turn, each with its own camera noise."""
    import dataclasses

    from vision.tests.camera_frames import camera_frame

    return [camera_frame(maze, config, pose, dataclasses.replace(light, seed=light.seed + index), ball_mm)
            for index, maze in enumerate(mazes)]


def _c_t3_with_moved_wall(maze):
    """The maze with the E wall of C_T3_CHANGED_WALL_CELL (and so the W wall of its neighbour) toggled."""
    import dataclasses

    from shared.mazes.maze_grid import WALL_E, WALL_W

    row, col = C_T3_CHANGED_WALL_CELL
    walls = [list(cells) for cells in maze.walls]
    walls[row][col] ^= WALL_E
    walls[row][col + 1] ^= WALL_W
    return dataclasses.replace(maze, walls=tuple(tuple(cells) for cells in walls))


def _c_t3_write_synthetic_clips(mazes: list, config, params: dict, clips_dir: Path) -> None:
    """The clips of the input folder layout, from the maze files: <maze_id>/scan-NN for every maze, exit-hidden
    (the ball on the exit marker of the first maze) and unstable (a wall that moves between two frames)."""
    import random

    from vision.tests.camera_frames import CameraPose, Lighting

    synthetic = params["synthetic"]
    rng = random.Random(synthetic["seed"])
    frame_count, fps_hz = synthetic["frames_per_clip"], synthetic["fps_hz"]
    for maze in mazes:
        for number in range(1, params["scans_per_maze"] + 1):
            pose, light = _c_t3_pose_and_light(rng, synthetic)
            _c_t3_write_clip(clips_dir / maze.maze_id / f"{C_T3_SCAN_CLIP_PREFIX}{number:02d}",
                             _c_t3_frames([maze] * frame_count, config, pose, light), fps_hz)
    first = mazes[0]
    _c_t3_write_clip(clips_dir / C_T3_EXIT_HIDDEN_CLIP,
                     _c_t3_frames([first] * frame_count, config, CameraPose(), Lighting(),
                                  (first.exit_x_mm, first.exit_y_mm)), fps_hz)
    alternating = [first if index % 2 == 0 else _c_t3_with_moved_wall(first) for index in range(frame_count)]
    _c_t3_write_clip(clips_dir / C_T3_UNSTABLE_CLIP, _c_t3_frames(alternating, config, CameraPose(), Lighting()),
                     fps_hz)


def _c_t3_setup(t, params: dict, mazes: list, work_dir: Path) -> dict:
    """What every scan of the run shares: the Vision configuration and variables, and a folder with the maze
    files of the input, which the scan is matched with (as shared/mazes/ in a game)."""
    from vision.vision_config import load_vision_config
    from vision.vision_variables import VisionVariables

    config = (load_vision_config() if params["vision_config"] is None
              else load_vision_config(_input_path(t, params["vision_config"])))
    variables = VisionVariables.load()
    variables.apply(params["variables"])
    maze_files_dir = work_dir / "maze_files"
    maze_files_dir.mkdir()
    for maze in mazes:
        maze.save(str(maze_files_dir / f"{maze.maze_id}.json"))
    return {"config": config, "variables": variables, "maze_files_dir": maze_files_dir,
            "read_maze_after_frames": params["read_maze_after_frames"], "scans_per_maze": params["scans_per_maze"],
            "min_correct_scans": params["min_correct_scans"]}


@suite.test("C-T3", "Maze scan", requirement="C-R3")
def c_t3(t):
    import logging
    import tempfile

    from shared.mazes import MazeGrid

    params = t.load_json("params.json")
    mazes = [MazeGrid.load(str(_input_path(t, name))) for name in params["maze_files"]]
    t.check("fixture: valid maze files with their own maze_id", all(maze.validate() for maze in mazes)
            and len({maze.maze_id for maze in mazes}) == len(mazes), ", ".join(maze.maze_id for maze in mazes))
    # VisionNode logs every failed scan as a warning; the checks below report them.
    logging.getLogger("vision").setLevel(logging.ERROR)
    with tempfile.TemporaryDirectory() as work:
        setup = _c_t3_setup(t, params, mazes, Path(work))
        clips_dir = t.fixture_dir
        if params["synthetic"] is not None:
            clips_dir = Path(work) / "clips"
            _c_t3_write_synthetic_clips(mazes, setup["config"], params, clips_dir)
            print(f"  synthetic clips of the maze files (seed {params['synthetic']['seed']})")
        published = []
        for maze in mazes:
            _check_c_t3_maze(t, maze, clips_dir / maze.maze_id, setup, published)
        _check_c_t3_published_mazes(t, published, mazes)
        _check_c_t3_not_published(t, "ball on the exit marker", clips_dir / C_T3_EXIT_HIDDEN_CLIP, setup,
                                  C_T3_REASON_EXIT_HIDDEN)
        _check_c_t3_not_published(t, "a wall moves between the two frames of a scan",
                                  clips_dir / C_T3_UNSTABLE_CLIP, setup, C_T3_REASON_SCAN_DIFFERS)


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


@suite.test("C-T9", "False pauses", requirement="C-R9")
def c_t9(t):
    t.not_implemented()


if __name__ == "__main__":
    suite.main()
