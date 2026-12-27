"""Tests of D · Auto Controller (design document D.9).

    python run_test.py --list
    python run_test.py <TEST-ID> [--input DIR]

Inputs are in fixtures/<TEST-ID>/. Each test prints PASS or FAIL for every check;
see shared/testing/runner.py for the helpers (check, load_json, play_fixture, observe, checklist).
"""
from __future__ import annotations

import contextlib
import json
import math
import socket
import subprocess
import sys
import threading
import time
from dataclasses import dataclass, field
from pathlib import Path
from statistics import fmean, median

MODULE_DIR = Path(__file__).resolve().parent
sys.path.insert(0, str(MODULE_DIR.parent))         # repo root, for `import shared`
sys.path.insert(0, str(MODULE_DIR))                # this folder, also when Python runs in safe-path mode

from ai.recording_reader import RecordingReader    # noqa: E402
from pid_controller import PIDController           # noqa: E402
from shared import topics as T                     # noqa: E402
from shared.bus import Bus, now_s                   # noqa: E402
from shared.interfaces import ValidationError, validate, validate_file  # noqa: E402
from shared.mazes import MazeGrid                  # noqa: E402
from shared.mazes.planning import UNREACHABLE_STEPS  # noqa: E402
from shared.testing import TestSuite               # noqa: E402

suite = TestSuite(__file__)


def _load_params(t, integer_names: tuple[str, ...], other_names: tuple[str, ...]) -> dict | None:
    """The named fields of params.json, the first group as whole numbers; None after a failed check."""
    try:
        params = t.load_json("params.json")
        return {**{name: _whole_number(params, name) for name in integer_names},
                **{name: params[name] for name in other_names}}
    except (KeyError, TypeError, ValueError) as exc:  # a missing field, a wrong type, or JSON that cannot be read
        t.check("params.json has the inputs of the test", False, f"{type(exc).__name__}: {exc}")
        return None


def _whole_number(params: dict, name: str) -> int:
    """params[name]; TypeError when it is not an integer (int() would take 99.7 as 99 and true as 1)."""
    value = params[name]
    if isinstance(value, bool) or not isinstance(value, int):
        raise TypeError(f"{name} must be a whole number, got {value!r}")
    return value


def _load_scenarios(t, params: dict, count: int) -> list[tuple[MazeGrid, int]] | None:
    """The `count` maze/seed scenarios of the fixture; None after a failed check."""
    if count < 1:  # no runs have no median time
        t.check("at least one scenario is played", False, f"{count} scenarios")
        return None
    if params["first_seed"] < 0:  # Gymnasium refuses a seed below 0
        t.check("first_seed is 0 or more", False, f"first_seed {params['first_seed']}")
        return None
    try:
        maze = _load_fixture_maze(t, params["maze_file"])
    except ValidationError as exc:
        t.check("maze file matches maze_file.schema.json", False, str(exc))
        return None
    # ASSUMPTION (#68): D-T1 says "fixed seeds" and D-T2 "same 20 maze/seed cases" without naming them. The seeds
    # count up from first_seed, the same cases as the evaluation that the training script saves in the model's JSON.
    # D-T2 names no maze either; the demo step 5 says "on the demo maze", and params.json points to it.
    return [(maze, params["first_seed"] + number) for number in range(count)]


def _load_saved_model(t, model_version: str | None):
    """The AI Controller with the model loaded (None: the newest model); None after a failed check."""
    # Imported here, so the other tests of this file run without torch and PyBullet.
    from ai.ai_controller import AIController
    from ai.model_metadata import ModelLoadError

    controller = AIController()
    try:
        controller.load(model_version)
    except ModelLoadError as exc:
        t.check("a saved model is loaded", False, str(exc))
        return None
    return controller


def _evaluate(t, config, controller, scenarios: list[tuple[MazeGrid, int]]) -> dict | None:
    """The report of the controller's runs of the scenarios; None after a failed check."""
    from ai.evaluator import Evaluator

    try:
        runs = Evaluator(config).run(controller, scenarios)
    except ValueError as exc:  # TrainEnv refuses the maze (not valid, larger than the plate)
        t.check(f"TrainEnv accepts maze {scenarios[0][0].maze_id}", False, str(exc))
        return None
    return _report(runs)


def _report(runs: list[dict]) -> dict:
    """The numbers of D-R1 and D-R2, computed here from the single runs and not taken from Evaluator.report:
    the test computes its result itself."""
    reached_exit = sum(1 for run in runs if run["reached_exit"])
    return {"runs": len(runs), "reached_exit": reached_exit, "success_rate": reached_exit / len(runs),
            "median_time_s": median(run["time_s"] for run in runs),
            "mean_wall_hits": fmean(run["wall_hits"] for run in runs),
            "mean_tilt_change_deg": fmean(run["tilt_change_deg"] for run in runs)}


def _describe_scenarios(scenarios: list[tuple[MazeGrid, int]]) -> str:
    return f"maze {scenarios[0][0].maze_id}, seeds {scenarios[0][1]}...{scenarios[-1][1]}"


def _describe_report(report: dict) -> str:
    return (f"success rate {report['success_rate']:.2f} ({report['reached_exit']}/{report['runs']}), "
            f"median time {report['median_time_s']:.2f} s, mean wall hits {report['mean_wall_hits']:.1f}, "
            f"mean tilt change {report['mean_tilt_change_deg']:.2f} deg")


@suite.test("D-T1", "AI in training environment", requirement="D-R1")
def d_t1(t):
    from ai.train_env_config import load_train_env_config

    params = _load_params(t, ("first_seed", "runs", "min_reached_exit"), ("maze_file", "model_version"))
    if params is None:
        return
    scenarios = _load_scenarios(t, params, params["runs"])
    if scenarios is None:
        return
    controller = _load_saved_model(t, params["model_version"])
    if controller is None:
        return
    config = load_train_env_config()
    report = _evaluate(t, config, controller, scenarios)
    if report is None:
        return
    min_reached_exit = params["min_reached_exit"]
    t.check(f"at least {min_reached_exit} of {report['runs']} runs reach the exit within {config.time_limit_s:g} s",
            report["reached_exit"] >= min_reached_exit,
            f"{report['reached_exit']} reached, median time {report['median_time_s']:.2f} s, "
            f"model {controller.model_version}, {_describe_scenarios(scenarios)}")


@suite.test("D-T2", "AI vs PID", requirement="D-R2")
def d_t2(t):
    from ai.train_env_config import load_train_env_config

    params = _load_params(t, ("first_seed", "cases"), ("maze_file", "model_version", "pid_settings"))
    if params is None:
        return
    scenarios = _load_scenarios(t, params, params["cases"])
    if scenarios is None:
        return
    controller = _load_saved_model(t, params["model_version"])
    if controller is None:
        return
    config = load_train_env_config()
    try:
        pid = PIDController(params["pid_settings"], config.max_tilt_deg)
    except (TypeError, ValueError) as exc:  # a missing gain, or pid_settings or a gain that is not a number
        t.check("PID settings are valid", False, str(exc))
        return
    ai_report = _evaluate(t, config, controller, scenarios)
    if ai_report is None:
        return
    pid_report = _evaluate(t, config, pid, scenarios)
    if pid_report is None:
        return
    print(f"  {_describe_scenarios(scenarios)}, the same cases for both")
    print(f"  AI {controller.model_version}: {_describe_report(ai_report)}")
    print(f"  PID: {_describe_report(pid_report)}")
    t.check("AI success rate >= PID success rate", ai_report["success_rate"] >= pid_report["success_rate"],
            f"AI {ai_report['success_rate']:.2f} ({ai_report['reached_exit']}/{ai_report['runs']}), "
            f"PID {pid_report['success_rate']:.2f} ({pid_report['reached_exit']}/{pid_report['runs']})")
    t.check("AI median time < PID median time", ai_report["median_time_s"] < pid_report["median_time_s"],
            f"AI {ai_report['median_time_s']:.2f} s, PID {pid_report['median_time_s']:.2f} s")


# ---------------------------------------------------------------- D-T3
D_T3_COMMAND_TOPICS = {"ai": T.AI_TARGET_TILT, "simple": T.CONTROL_TARGET_TILT}
D_T3_PUBLISHERS = ("vision", "game_manager", "bridge")  # one Bus per writer of the inputs (IF-03 envelope)
D_T3_ANSWER_TIMEOUT_S = 0.5  # a pair without a command after this long counts as missing
D_T3_GAME_REFRESH_S = 0.1  # game/state stays well inside GAME_STATE_MAX_AGE_MS (300 ms)
D_T3_SETTLE_S = 0.3  # the retained maze, distance map and spec reach the app before the first pair
D_T3_FRAME_PERIOD_S = 1.0 / 30.0  # the ball path is sampled as a 30 fps camera would see it
D_T3_MEAS_NOISE_MM = 0.5  # camera noise on the measured centre (IF-04 meas_x/y_mm)
D_T3_FRAME_AGE_MS = 15.0
D_T3_PERCENTILE = 0.99
D_T3_GAME_ID = "20261204-140500"
MS_PER_S = 1000.0


class _TimingBus(Bus):
    """The Bus of the AutoControllerApp under test, with the two time stamps of D-R3 per ball_seq:
    the arrival (t_recv_s, which the Bus takes when the MQTT message comes in) of vision/ball and plan/route,
    and the moment the publish of the command returns."""

    def __init__(self, host: str, port: int) -> None:
        super().__init__("auto_controller", host, port)
        self.arrivals_s: dict[int, list[float]] = {}
        self.commands: dict[int, tuple[str, float]] = {}  # ball_seq -> (topic, published_s)
        self.awaited_seq: int | None = None
        self.answered = threading.Event()

    def subscribe(self, pattern: str, callback, accept_replay: bool = False) -> None:
        seq_field = {T.VISION_BALL: "seq", T.PLAN_ROUTE: "ball_seq"}.get(pattern)
        if seq_field is not None:
            callback = self._timed(seq_field, callback)
        super().subscribe(pattern, callback, accept_replay)

    def publish(self, topic: str, fields):
        msg = super().publish(topic, fields)
        if topic in D_T3_COMMAND_TOPICS.values():
            ball_seq = int(fields["ball_seq"])
            self.commands[ball_seq] = (topic, now_s())
            if ball_seq == self.awaited_seq:
                self.answered.set()
        return msg

    def _timed(self, seq_field: str, callback):
        def timed(topic: str, msg, t_recv_s: float) -> None:
            self.arrivals_s.setdefault(int(msg[seq_field]), []).append(t_recv_s)
            callback(topic, msg, t_recv_s)
        return timed


class _NoDelayBus(Bus):
    """The Bus of a stand-in input (vision, bridge, game_manager): it sends every message at once.

    On Linux a socket with Nagle's algorithm on can hold a small message until the broker ACKs the last one (up to
    about 40 ms, the delayed ACK): platform/state then arrives after the pair it was sent for, and the app sees
    the previous one, older than CONTROLLER_INPUT_MAX_AGE_MS (stale_platform). D-T3 measures the decision time
    of D, not this, so its stand-ins turn Nagle off. Native Windows does not show it.

    TEMPORARY (#71): it reaches the Bus's private paho client. Remove it once the shared Bus sets TCP_NODELAY on
    its own socket (agreed with Arif in #71)."""

    def connect(self, timeout_s: float = 5.0) -> None:
        super().connect(timeout_s)
        self._client.socket().setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)


@suite.test("D-T3", "Decision time", requirement="D-R3")
def d_t3(t):
    t.check("D-T3 runs in C++ auto_controller_run_test (auto_controller_app.py was removed in #315)", False,
            "run build/<preset>/auto-controller/cpp/auto_controller_run_test D-T3")
    return
    # Kept unreachable until the Python runner is deleted with the rest of the Python tests.
    from shared.mazes import build_distance_map

    params = t.load_json("params.json")
    maze = _load_fixture_maze(t, params["maze_file"])
    modes = list(params["modes"])
    steps = build_distance_map(maze) if maze.validate() else None
    start_row, start_col = _d_t3_start_cell(maze)
    has_way = steps is not None and steps[start_row][start_col] != UNREACHABLE_STEPS
    is_valid = has_way and bool(modes) and set(modes) <= set(D_T3_COMMAND_TOPICS)
    t.check("fixture: a valid maze with a way from the start to the exit, and the modes ai / simple", is_valid,
            f"maze {maze.maze_id}, modes {modes}")
    if not is_valid:
        return
    t.require_broker()
    # The AI environment (PyTorch, Stable-Baselines3) is needed only when the AI mode is measured.
    ai_context = (_DT3AiController(params.get("model_version")) if "ai" in modes
                  else contextlib.nullcontext((None, None)))
    with ai_context as (ai_controller, model_note):
        try:
            for mode in modes:
                app_factory = lambda bus: AutoControllerApp(bus=bus, ai_controller=ai_controller,  # noqa: E731
                                                            load_default_model=False)
                samples = _run_d_t3_mode(t, mode, params, maze, steps, app_factory)
                _check_d_t3_mode(t, mode, params, samples, model_note if mode == "ai" else "PID")
        finally:
            _clear_retained_topics(t.host, t.port)


class _DT3AiController:
    """The AI Controller of the test: the model_version of the fixture, else the newest model in ai/models/, else
    an untrained PPO model of the same network in a temporary folder.

    ASSUMPTION (#71): the inference time depends on the size of the network, not on its weights, so an untrained
    model measures the same decision time until trained models are in ai/models/."""

    def __init__(self, model_version: str | None) -> None:
        self._model_version = model_version
        self._temp_dir = None

    def __enter__(self):
        import tempfile
        from ai.ai_controller import AIController
        from ai.model_versions import DEFAULT_MODELS_DIR, newest_model_version
        if self._model_version is not None or newest_model_version(DEFAULT_MODELS_DIR) is not None:
            controller = AIController(DEFAULT_MODELS_DIR)
            controller.load(self._model_version)
            return controller, f"model {controller.model_version}"
        self._temp_dir = tempfile.TemporaryDirectory()
        controller = AIController(Path(self._temp_dir.name))
        controller.load(_save_untrained_model(Path(self._temp_dir.name)))
        return controller, f"untrained model {controller.model_version} (none in ai/models/)"

    def __exit__(self, *exc) -> None:
        if self._temp_dir is not None:
            self._temp_dir.cleanup()


def _save_untrained_model(models_dir: Path) -> str:
    """An untrained model with the default network, saved as the trainers save one; returns its model_version."""
    import datetime
    from ai.model_versions import next_model_version
    from ai.tests.model_helpers import save_model
    model_version = next_model_version("ppo", datetime.date.today(), models_dir)
    save_model(models_dir, model_version)
    return model_version


def _run_d_t3_mode(t, mode: str, params: dict, maze: MazeGrid, steps: list[list[int]],
                   app_factory) -> _DT3Samples:
    """The counted samples of one mode."""
    timing_bus = _TimingBus(t.host, t.port)
    publishers = {writer: _NoDelayBus(writer, t.host, t.port) for writer in D_T3_PUBLISHERS}
    for bus in (timing_bus, *publishers.values()):
        bus.connect()
    try:
        app_factory(timing_bus).start()
        _publish_d_t3_setup(publishers, maze, steps, mode, float(params["max_tilt_deg"]))
        time.sleep(D_T3_SETTLE_S)
        return _play_d_t3_samples(publishers, timing_bus, maze, steps, mode, params)
    finally:
        for bus in (timing_bus, *publishers.values()):
            bus.close()


def _publish_d_t3_setup(publishers: dict, maze: MazeGrid, steps: list[list[int]], mode: str,
                        max_tilt_deg: float) -> None:
    """The retained inputs of a game in progress: the maze, its distance map and the platform's max_tilt_deg."""
    publishers["vision"].publish(T.VISION_MAZE, _d_t3_maze_fields(maze))
    publishers["vision"].publish(T.PLAN_DISTANCE_MAP, {"maze_id": maze.maze_id, "rows": maze.rows,
                                                      "cols": maze.cols, "target_cell": None, "steps": steps})
    publishers["bridge"].publish(T.variables_spec("platform"), {"variables": [{
        "name": "max_tilt_deg", "value": max_tilt_deg, "default": max_tilt_deg, "min": 0.0, "max": 15.0,
        "step": 0.5, "choices": None, "is_live": True, "description": "Maximum allowed platform tilt angle."}]})
    _publish_d_t3_game_state(publishers, maze, mode)
    _publish_d_t3_platform_state(publishers, mode)


def _publish_d_t3_game_state(publishers: dict, maze: MazeGrid, mode: str) -> None:
    publishers["game_manager"].publish(T.GAME_STATE, {
        "state": "playing", "mode": mode, "game_id": D_T3_GAME_ID, "maze_id": maze.maze_id, "elapsed_s": 0.0,
        "cell": None, "distance_to_exit_cells": None, "progress_pct": 0.0, "result": "none"})


def _publish_d_t3_platform_state(publishers: dict, mode: str) -> None:
    publishers["bridge"].publish(T.PLATFORM_STATE, {
        "tilt_x_deg": 0.0, "tilt_y_deg": 0.0, "applied_tilt_x_deg": 0.0, "applied_tilt_y_deg": 0.0,
        "source": mode, "mode": mode, "mode_button_presses": 0, "is_e_stop": False, "is_laptop_connected": True,
        "is_glove_connected": False, "fault": "none"})


def _play_d_t3_samples(publishers: dict, timing_bus: _TimingBus, maze: MazeGrid, steps: list[list[int]],
                       mode: str, params: dict) -> _DT3Samples:
    """Send ball and route pairs one after the other and wait for each command (closed loop: the decision time is
    measured, not a queue). The first warmup_samples are not counted."""
    from shared.mazes import plan_route
    warmup, counted = int(params["warmup_samples"]), int(params["samples_per_mode"])
    path = _d_t3_ball_path(maze, steps, float(params["ball_speed_mm_s"]), int(params["seed"]))
    expected_topic = D_T3_COMMAND_TOPICS[mode]
    last_game_s = now_s()
    samples = _DT3Samples()
    for index in range(warmup + counted):
        # platform/state before every pair: it must be younger than CONTROLLER_INPUT_MAX_AGE_MS (100 ms) when the
        # pair arrives, also when the broker holds a message back for a while.
        _publish_d_t3_platform_state(publishers, mode)
        if now_s() - last_game_s >= D_T3_GAME_REFRESH_S:
            _publish_d_t3_game_state(publishers, maze, mode)
            last_game_s = now_s()
        ball = next(path)
        route = plan_route(maze, steps, ball["x_mm"], ball["y_mm"])
        ball_seq = _send_d_t3_pair(publishers["vision"], timing_bus, index, ball, route, maze.maze_id)
        is_answered = timing_bus.answered.wait(D_T3_ANSWER_TIMEOUT_S)
        if index < warmup:
            continue
        command = timing_bus.commands.get(ball_seq)
        arrivals_s = timing_bus.arrivals_s.get(ball_seq, [])
        if not is_answered or command is None or len(arrivals_s) != 2:
            samples.unanswered += 1
        elif command[0] != expected_topic:
            samples.wrong_topic += 1
        else:
            samples.latencies_ms.append((command[1] - max(arrivals_s)) * MS_PER_S)
    return samples


def _send_d_t3_pair(vision_bus: Bus, timing_bus: _TimingBus, index: int, ball: dict, route, maze_id: str) -> int:
    """Publish one vision/ball and its plan/route; returns the ball_seq.

    ASSUMPTION (#71): Vision sends the ball first, but D-R3 counts from the later of the two; every second
    sample sends the route first, so both orders are measured. The ball's seq is the Bus's own count of
    vision/ball messages, which starts at 0 and is the sample index."""
    ball_seq = index
    timing_bus.awaited_seq = ball_seq
    timing_bus.answered.clear()
    route_fields = {"maze_id": maze_id, "target_cell": None, "ball_seq": ball_seq, "status": route.status,
                    "ball_cell": None if route.ball_cell is None else {"row": route.ball_cell[0],
                                                                       "col": route.ball_cell[1]},
                    "target_points_mm": [list(point) for point in route.target_points_mm],
                    "distance_to_exit_cells": route.distance_to_exit_cells}
    is_route_first = index % 2 == 1
    if is_route_first:
        vision_bus.publish(T.PLAN_ROUTE, route_fields)
    ball_msg = vision_bus.publish(T.VISION_BALL, ball)
    if ball_msg["seq"] != ball_seq:
        raise RuntimeError(f"vision/ball seq {ball_msg['seq']} is not the sample index {ball_seq}")
    if not is_route_first:
        vision_bus.publish(T.PLAN_ROUTE, route_fields)
    return ball_seq


def _d_t3_ball_path(maze: MazeGrid, steps: list[list[int]], speed_mm_s: float, seed: int):
    """vision/ball fields of a ball rolling from the start cell to the exit along the shortest way, again and
    again, sampled every D_T3_FRAME_PERIOD_S; the measured centre has camera noise."""
    import random
    rng = random.Random(seed)
    centres = [maze.cell_centre_mm(*cell) for cell in _d_t3_shortest_cells(maze, steps)]
    step_mm = speed_mm_s * D_T3_FRAME_PERIOD_S
    while True:
        for (x0, y0), (x1, y1) in zip(centres, centres[1:]):
            length_mm = math.dist((x0, y0), (x1, y1))
            vx, vy = speed_mm_s * (x1 - x0) / length_mm, speed_mm_s * (y1 - y0) / length_mm
            for along_mm in _d_t3_range(0.0, length_mm, step_mm):
                x, y = x0 + (x1 - x0) * along_mm / length_mm, y0 + (y1 - y0) * along_mm / length_mm
                yield {"x_mm": x, "y_mm": y, "vx_mm_s": vx, "vy_mm_s": vy, "is_visible": True,
                       "is_predicted": False, "is_on_exit": False, "frame_age_ms": D_T3_FRAME_AGE_MS,
                       "meas_x_mm": x + rng.gauss(0.0, D_T3_MEAS_NOISE_MM),
                       "meas_y_mm": y + rng.gauss(0.0, D_T3_MEAS_NOISE_MM)}


def _d_t3_range(start: float, stop: float, step: float):
    value = start
    while value < stop:
        yield value
        value += step


def _d_t3_start_cell(maze: MazeGrid) -> tuple[int, int]:
    """The start cell of the maze file; ASSUMPTION (#71): cell (0, 0) when the file has none."""
    return maze.start_cell or (0, 0)


def _d_t3_shortest_cells(maze: MazeGrid, steps: list[list[int]]) -> list[tuple[int, int]]:
    """The cells from the start cell to the exit, each one step nearer to the exit than the one before."""
    from shared.mazes.maze_grid import NEIGHBOUR_STEPS
    cells = [_d_t3_start_cell(maze)]
    while cells[-1] != maze.exit_cell:
        row, col = cells[-1]
        cells.append(next((row + dr, col + dc) for flag, dr, dc in NEIGHBOUR_STEPS
                          if not maze.walls[row][col] & flag and steps[row + dr][col + dc] == steps[row][col] - 1))
    return cells


def _d_t3_maze_fields(maze: MazeGrid) -> dict:
    """vision/maze of a maze file (IF-04: the file fields and source)."""
    def cell(value):
        return None if value is None else {"row": value[0], "col": value[1]}
    return {"maze_id": maze.maze_id, "source": "file_checked", "cell_size_mm": maze.cell_size_mm, "rows": maze.rows,
            "cols": maze.cols, "origin_x_mm": maze.origin_x_mm, "origin_y_mm": maze.origin_y_mm,
            "walls": [list(row) for row in maze.walls], "wall_thickness_mm": maze.wall_thickness_mm,
            "wall_height_mm": maze.wall_height_mm, "start_cell": cell(maze.start_cell),
            "exit_cell": cell(maze.exit_cell), "exit_x_mm": maze.exit_x_mm, "exit_y_mm": maze.exit_y_mm,
            "exit_radius_mm": maze.exit_radius_mm, "target_cell": None, "ball_diameter_mm": maze.ball_diameter_mm}


@dataclass
class _DT3Samples:
    """The counted samples of one mode: decision times of the answered ones, and how many were not answered or
    answered on the other mode's topic."""
    latencies_ms: list[float] = field(default_factory=list)
    unanswered: int = 0
    wrong_topic: int = 0


def _check_d_t3_mode(t, mode: str, params: dict, samples: _DT3Samples, model_note: str) -> None:
    topic = D_T3_COMMAND_TOPICS[mode]
    t.check(f"{mode}: every command on {topic}", samples.wrong_topic == 0,
            f"{samples.wrong_topic} on the other mode's topic")
    limit_ms = float(params["p99_limit_ms"])
    # ASSUMPTION (#71): D-R3 does not say what a sample without a command counts as. It counts as slower than any
    # limit, so more than 1 % of them fail the p99, and a rare one (e.g. the process paused, stale_platform) does not.
    times_ms = samples.latencies_ms + [math.inf] * samples.unanswered
    p99_ms = _nearest_rank(times_ms, D_T3_PERCENTILE)
    largest = f"{max(samples.latencies_ms):.2f} ms" if samples.latencies_ms else "none"
    t.check(f"{mode}: 99th percentile < {limit_ms} ms (D-R3), a sample without a command counts as slower",
            p99_ms < limit_ms,
            f"{len(samples.latencies_ms)} of {len(times_ms)} answered ({samples.unanswered} without a command), "
            f"median {_nearest_rank(times_ms, 0.5):.2f} ms, p99 {p99_ms:.2f} ms, largest answered {largest}; "
            f"{model_note}")


def _nearest_rank(values: list[float], fraction: float) -> float:
    """The nearest-rank percentile: the smallest value with at least this fraction of the values at or below it.

    ASSUMPTION (#71): D-R3 does not name the percentile method; nearest rank never interpolates, so the p99 is
    a time that was really measured."""
    ordered = sorted(values)
    return ordered[max(0, math.ceil(fraction * len(ordered)) - 1)]


_D_T4_OBSERVE_TAIL_S = 1.0
_D_T4_CASE_PRE_WINDOW_S = 0.04
_D_T4_CASE_POST_WINDOW_S = 0.25
_D_T4_APP_STARTUP_TIMEOUT_S = 10.0
_D_T4_APP_SHUTDOWN_TIMEOUT_S = 3.0
_D_T4_BROKER_CONNECT_TIMEOUT_S = 3.0
_D_T4_PUBLISH_WAIT_S = 2.0
_D_T4_ONLINE_POLL_S = 0.1
_D_T4_POST_ONLINE_SETTLE_S = 0.2
_D_T4_RETAINED_TOPICS = (
    T.GAME_STATE,
    T.VISION_MAZE,
    T.PLAN_DISTANCE_MAP,
    T.variables_spec("platform"),
    T.variables_spec("ai"),
    T.variables_spec("pid"),
    T.cs_variables("ai"),
    T.cs_variables("pid"),
    T.sys_online("vision"),
    T.sys_online("auto_controller"),
)
_MODE_TO_TARGET_TOPIC = {
    "ai": T.AI_TARGET_TILT,
    "simple": T.CONTROL_TARGET_TILT,
}


def _is_finite_number(value: object) -> bool:
    return isinstance(value, (int, float)) and not isinstance(value, bool) and math.isfinite(value)


def _load_d_t4_expected(t) -> tuple[dict[int, tuple[str, str, float]], set[int], set[str], list[dict]]:
    data = t.load_json("expected.json")
    max_tilt_deg = float(data["max_tilt_deg"])
    expected = {
        int(item["ball_seq"]): (_MODE_TO_TARGET_TOPIC[item["mode"]], item["maze_id"], max_tilt_deg)
        for item in data["expected_commands"]
    }
    blocked = {int(seq) for seq in data["blocked_ball_seqs"]}
    statuses = set(data.get("expected_statuses", []))
    case_statuses = list(data.get("expected_case_statuses", []))
    return expected, blocked, statuses, case_statuses


def _validate_d_t4_fixture(lines: list[dict]) -> tuple[bool, str]:
    seq_counters: dict[str, int] = {}
    for line_no, entry in enumerate(lines, start=1):
        try:
            validate_file("fixture_line", entry)
            info = T.topic_info(entry["topic"])
            msg = entry["msg"]
            if info["payload"] == "json":
                if not isinstance(msg, dict):
                    return False, f"line {line_no}: JSON topic msg must be an object"
                writer = msg.get("writer") or info["writer"]
                seq_counters[entry["topic"]] = seq_counters.get(entry["topic"], 0) + 1
                msg = {
                    "timestamp_s": float(entry["t_s"]), "seq": seq_counters[entry["topic"]],
                    "version": info["version"], "writer": writer, **msg,
                }
            validate(entry["topic"], msg)
        except (ValidationError, KeyError, TypeError, ValueError) as exc:
            return False, f"line {line_no}: {exc}"
    return True, f"{len(lines)} fixture lines valid"


def _inspect_d_t4_commands(
    cmd_msgs: list[tuple[str, dict]],
    expected: dict[int, tuple[str, str, float]],
) -> tuple[list[str], list[str], list[tuple[str, int]], list[tuple[int, str, str]], dict[int, tuple[str, str]]]:
    schema_errors: list[str] = []
    bound_errors: list[str] = []
    forbidden_hits: list[tuple[str, int]] = []
    wrong_topic_hits: list[tuple[int, str, str]] = []
    answered: dict[int, tuple[str, str]] = {}

    for topic, msg in cmd_msgs:
        try:
            validate(topic, msg)
        except ValidationError as exc:
            schema_errors.append(f"{topic}: {exc}")
            continue
        seq = int(msg["ball_seq"])
        if seq not in expected:
            forbidden_hits.append((topic, seq))
            continue
        exp_topic, exp_maze_id, max_tilt_deg = expected[seq]
        x_deg, y_deg = msg["target_tilt_x_deg"], msg["target_tilt_y_deg"]
        if not _is_finite_number(x_deg) or not _is_finite_number(y_deg) or abs(x_deg) > max_tilt_deg or abs(y_deg) > max_tilt_deg:
            bound_errors.append(f"seq {seq}: ({x_deg}, {y_deg}) exceeds +/-{max_tilt_deg}")
        if topic != exp_topic or msg["maze_id"] != exp_maze_id:
            wrong_topic_hits.append((seq, topic, exp_topic))
        answered[seq] = (topic, msg["maze_id"])

    return schema_errors, bound_errors, forbidden_hits, wrong_topic_hits, answered


def _has_loaded_ai_model(observed: list[tuple[str, object, float]]) -> bool:
    spec_topic = T.variables_spec("ai")
    for topic, msg, _ in observed:
        if topic != spec_topic or not isinstance(msg, dict):
            continue
        for var in msg.get("variables", []):
            if var.get("name") == "model_version":
                val = var.get("value")
                return isinstance(val, str) and bool(val) and val != "none"
    return False


def _find_d_t4_fixture_path(t) -> Path:
    fixture_path = t.fixture_dir / "input.jsonl"
    if fixture_path.exists():
        return fixture_path
    candidates = sorted(t.fixture_dir.glob("*.jsonl"))
    if not candidates:
        raise FileNotFoundError(f"{t.test_id}: no *.jsonl fixture found in {t.fixture_dir}")
    return candidates[0]


def _check_d_t4_case_statuses(
    observed: list[tuple[str, object, float]],
    case_statuses: list[dict],
    has_model: bool,
) -> list[str]:
    ball_times: dict[int, float] = {}
    route_times: dict[int, float] = {}
    status_events: list[tuple[float, str | None]] = []
    for topic, msg, t_recv_s in observed:
        if not isinstance(msg, dict) or msg.get("writer") == "replay":
            continue
        if topic == T.VISION_BALL and "seq" in msg:
            ball_times[int(msg["seq"])] = t_recv_s
        elif topic == T.PLAN_ROUTE and "ball_seq" in msg:
            route_times[int(msg["ball_seq"])] = t_recv_s
        elif topic == T.AI_STATUS:
            status_events.append((t_recv_s, msg.get("status")))

    errors: list[str] = []
    for case in case_statuses:
        seq = int(case["ball_seq"])
        want = "no_model" if (not has_model and case.get("mode") == "ai" and case["status"] == "active") else case["status"]
        times = [t_s for t_s in (ball_times.get(seq), route_times.get(seq)) if t_s is not None]
        if not times:
            errors.append(f"seq {seq}: missing input arrival timing")
            continue
        t_anchor = max(times)
        seen = [
            st for t_s, st in status_events
            if t_anchor - _D_T4_CASE_PRE_WINDOW_S <= t_s <= t_anchor + _D_T4_CASE_POST_WINDOW_S
        ]
        if want not in seen:
            errors.append(f"seq {seq}: expected {want!r}, got {seen}")
    return errors


def _verify_d_t4_results(
    t,
    observed: list[tuple[str, object, float]],
    expected: dict[int, tuple[str, str, float]],
    expected_statuses: set[str],
    case_statuses: list[dict],
) -> None:
    status_msgs = [msg for topic, msg, _ in observed if topic == T.AI_STATUS and isinstance(msg, dict)]
    t.check("auto_controller runtime published ai/status", len(status_msgs) > 0, f"{len(status_msgs)} status msgs")

    has_model = _has_loaded_ai_model(observed)
    active_expected = expected if has_model else {seq: val for seq, val in expected.items() if val[0] != T.AI_TARGET_TILT}
    cmd_msgs = [(topic, msg) for topic, msg, _ in observed if topic in (T.AI_TARGET_TILT, T.CONTROL_TARGET_TILT)]
    schema_err, bound_err, forbidden_hits, wrong_topic, answered = _inspect_d_t4_commands(cmd_msgs, active_expected)

    t.check("published commands pass IF-06 schemas", not schema_err, str(schema_err[:3]))
    t.check("published tilts finite and within +/-max_tilt_deg", not bound_err, str(bound_err[:3]))
    t.check("zero commands on blocked/stale/invalid/wrong-mode cases", not forbidden_hits and not wrong_topic,
            f"forbidden={forbidden_hits[:3]}, wrong_topic={wrong_topic[:3]}")
    missing = sorted(set(active_expected) - set(answered))
    t.check("all valid samples answered on the selected mode topic", not missing, f"missing={missing}, model_loaded={has_model}")
    required_statuses = expected_statuses | (set() if has_model else {"no_model"})
    seen_statuses = {msg.get("status") for msg in status_msgs}
    missing_statuses = sorted(required_statuses - seen_statuses)
    t.check("ai/status reported every expected reason", not missing_statuses, f"missing={missing_statuses}, seen={sorted(seen_statuses)}")
    case_errors = _check_d_t4_case_statuses(observed, case_statuses, has_model)
    t.check("each D-T4 case reported its expected ai/status", not case_errors, str(case_errors[:3]))


def _clear_retained_topics(host: str, port: int) -> None:
    import paho.mqtt.client as mqtt

    connected = threading.Event()
    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=f"ondos-dt4-clear-{id(connected):x}")
    client.on_connect = lambda *args: connected.set()
    client.connect(host, port)
    client.loop_start()
    try:
        if not connected.wait(_D_T4_BROKER_CONNECT_TIMEOUT_S):
            raise RuntimeError(f"failed to connect to MQTT broker at {host}:{port}")
        for topic in _D_T4_RETAINED_TOPICS:
            client.publish(topic, b"", qos=1, retain=True).wait_for_publish(_D_T4_PUBLISH_WAIT_S)
    finally:
        client.loop_stop()
        client.disconnect()


def _wait_for_auto_controller_online(
    host: str, port: int, process: subprocess.Popen[str], timeout_s: float
) -> bool | None:
    import paho.mqtt.client as mqtt

    online = threading.Event()
    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=f"ondos-dt4-wait-{process.pid}")
    client.on_connect = lambda c, *a: c.subscribe(T.sys_online("auto_controller"), qos=1)
    client.on_message = lambda c, u, m: online.set() if m.payload == b"true" else None
    client.connect(host, port)
    client.loop_start()
    try:
        deadline = time.monotonic() + timeout_s
        while time.monotonic() < deadline:
            if online.wait(_D_T4_ONLINE_POLL_S):
                return True
            if process.poll() is not None:
                return None
        return online.is_set()
    finally:
        client.loop_stop()
        client.disconnect()


def _stop_d_t4_app(process: subprocess.Popen[str]) -> str:
    if process.poll() is None:
        process.terminate()
        try:
            process.wait(timeout=_D_T4_APP_SHUTDOWN_TIMEOUT_S)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()
    err_output = process.stderr.read() if process.stderr is not None else ""
    if process.stderr is not None:
        process.stderr.close()
    return err_output


def _auto_controller_binary() -> Path:
    repo_root = MODULE_DIR.parent
    station_cfg = json.loads((repo_root / "shared" / "cpp" / "launcher" / "station.json").read_text(encoding="utf-8"))
    cpp_folder = repo_root / station_cfg["cpp_folder"]
    exe_name = "auto_controller.exe" if sys.platform == "win32" else "auto_controller"
    binary = cpp_folder / exe_name
    if not binary.is_file():
        raise FileNotFoundError(f"C++ auto_controller binary not found at {binary}; build it first")
    return binary


def _start_d_t4_app(host: str, port: int) -> subprocess.Popen[str]:
    binary = _auto_controller_binary()
    process = subprocess.Popen(
        [str(binary), "--host", host, "--port", str(port)],
        cwd=MODULE_DIR.parent,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.PIPE,
        text=True,
    )
    online = _wait_for_auto_controller_online(host, port, process, _D_T4_APP_STARTUP_TIMEOUT_S)
    if online is True:
        time.sleep(_D_T4_POST_ONLINE_SETTLE_S)
        return process
    err_output = _stop_d_t4_app(process)
    reason = "exited during startup" if online is None else "did not come online"
    raise RuntimeError(f"{binary.name} {reason}: {err_output.strip()}")


@suite.test("D-T4", "Only valid commands", requirement="D-R4")
def d_t4(t):
    fixture_path = _find_d_t4_fixture_path(t)
    lines = t.load_jsonl(fixture_path.name)
    schema_ok, schema_detail = _validate_d_t4_fixture(lines)
    t.check("fixture lines pass IF-09 and topic schemas", bool(lines) and schema_ok, schema_detail)
    if not lines or not schema_ok:
        return

    expected, blocked, expected_statuses, case_statuses = _load_d_t4_expected(t)
    t.check("fixture covers valid and blocked cases", bool(expected) and bool(blocked),
            f"{len(expected)} expected, {len(blocked)} blocked")

    t.require_broker()
    duration_s = max(float(entry["t_s"]) for entry in lines) + _D_T4_OBSERVE_TAIL_S
    _clear_retained_topics(t.host, t.port)
    app_proc = _start_d_t4_app(t.host, t.port)
    try:
        observed = t.observe(
            [T.AI_TARGET_TILT, T.CONTROL_TARGET_TILT, T.AI_STATUS, T.variables_spec("ai"), T.VISION_BALL, T.PLAN_ROUTE],
            duration_s,
            start=lambda: t.play_fixture(fixture_path.name),
        )
    finally:
        _stop_d_t4_app(app_proc)
        _clear_retained_topics(t.host, t.port)
    _verify_d_t4_results(t, observed, expected, expected_statuses, case_statuses)


# ---------------------------------------------------------------- D-T5
MAX_TILT_NAME = "max_tilt_deg"
REFERENCE_MAX_STEP_S = T.CONTROLLER_INPUT_MAX_AGE_MS / 1000.0
AXES = (("x_mm", "vx_mm_s"), ("y_mm", "vy_mm_s"))


def reference_pid_outputs(steps: list[dict], settings: dict) -> list[tuple[float, float] | None]:
    """D.5 formula written out step by step, independent of PIDController.

    Returns one (tilt_x_deg, tilt_y_deg) per ball step and None for a reset step.
    """
    kp = settings["pid_kp_deg_per_mm"]
    ki = settings["pid_ki_deg_per_mm_per_s"]
    kd = settings["pid_kd_deg_per_mm_s"]
    integral_limit = settings["pid_integral_limit_deg"]
    max_tilt = settings[MAX_TILT_NAME]
    integral = [0.0, 0.0]
    previous_time_s = None
    outputs: list[tuple[float, float] | None] = []
    for step in steps:
        if step.get("reset"):
            integral = [0.0, 0.0]
            previous_time_s = None
            outputs.append(None)
            continue
        ball, target = step["ball"], step["target_points_mm"][0]
        dt = 0.0
        if previous_time_s is not None and ball["timestamp_s"] > previous_time_s:
            dt = min(ball["timestamp_s"] - previous_time_s, REFERENCE_MAX_STEP_S)
        previous_time_s = ball["timestamp_s"]
        tilt = []
        for axis, (position_field, velocity_field) in enumerate(AXES):
            error = target[axis] - ball[position_field]
            p_term = kp * error
            d_term = -kd * ball[velocity_field]
            new_integral = max(-integral_limit, min(integral_limit, integral[axis] + ki * error * dt))
            unclamped = p_term + new_integral + d_term
            saturated = unclamped > max_tilt or unclamped < -max_tilt
            pushes_further = (new_integral - integral[axis]) * unclamped > 0
            if not (saturated and pushes_further):
                integral[axis] = new_integral
            tilt.append(max(-max_tilt, min(max_tilt, p_term + integral[axis] + d_term)))
        outputs.append((tilt[0], tilt[1]))
    return outputs


def run_pid_controller(steps: list[dict], settings: dict) -> list[tuple[float, float] | None]:
    """Feed the steps to PIDController as AutoControllerApp would: dt from consecutive timestamp_s."""
    controller = PIDController(settings, settings[MAX_TILT_NAME])
    previous_time_s = None
    outputs: list[tuple[float, float] | None] = []
    for step in steps:
        if step.get("reset"):
            controller.reset()
            previous_time_s = None
            outputs.append(None)
            continue
        ball = step["ball"]
        dt_s = None if previous_time_s is None else ball["timestamp_s"] - previous_time_s
        previous_time_s = ball["timestamp_s"]
        outputs.append(controller.compute(ball, step["target_points_mm"][0], dt_s))
    return outputs


def is_close(got: tuple[float, float], expected: list[float], tolerance: float) -> bool:
    return all(abs(g - e) <= tolerance for g, e in zip(got, expected))


@suite.test("D-T5", "PID output", requirement="D-R5")
def d_t5(t):
    fixture = t.load_json("sequences.json")
    tolerance = fixture["tolerance_deg"]
    for sequence in fixture["sequences"]:
        name = sequence["name"]
        settings = {**fixture["settings"], **sequence.get("settings", {})}
        steps = sequence["steps"]
        got = run_pid_controller(steps, settings)
        reference = reference_pid_outputs(steps, settings)

        ball_steps = [i for i, out in enumerate(got) if out is not None]
        mismatches = [i for i in ball_steps if not is_close(got[i], reference[i], tolerance)]
        t.check(f"{name}: outputs match the D.5 formula", not mismatches,
                f"step {mismatches[0] + 1}: got {got[mismatches[0]]}, reference {reference[mismatches[0]]}"
                if mismatches else f"{len(ball_steps)} steps")

        max_tilt = settings[MAX_TILT_NAME]
        out_of_bounds = [i for i in ball_steps if any(abs(v) > max_tilt for v in got[i])]
        t.check(f"{name}: outputs within +/-{max_tilt} deg", not out_of_bounds,
                f"step {out_of_bounds[0] + 1}: {got[out_of_bounds[0]]}" if out_of_bounds else "")

        for i, step in enumerate(steps):
            if "expected_tilt_deg" not in step:
                continue
            expected = step["expected_tilt_deg"]
            label = step.get("note", "fixed value")
            t.check(f"{name} step {i + 1}: {label}", is_close(got[i], expected, tolerance),
                    f"got ({got[i][0]:.6f}, {got[i][1]:.6f}), expected {expected}")


_D_T6_MS_PER_S = 1000.0


def _latest_raw_at_or_before(sorted_entries, topic, t_limit):
    found = None
    for t_recv, _, entry_topic, msg in sorted_entries:
        if t_recv > t_limit:
            break
        if entry_topic == topic and not (isinstance(msg, dict) and msg.get("writer") == "replay"):
            found = (t_recv, msg)
    return found


def _raw_route_for_ball_seq(sorted_entries, ball_seq, t_ball):
    candidates = [
        (t_recv, msg)
        for t_recv, _, entry_topic, msg in sorted_entries
        if entry_topic == T.PLAN_ROUTE
        and not (isinstance(msg, dict) and msg.get("writer") == "replay")
        and msg.get("ball_seq") == ball_seq
    ]
    if not candidates:
        return None
    return min(candidates, key=lambda item: abs(item[0] - t_ball))


def _maze_transitions_are_contiguous(rows):
    """Return (is_contiguous, ordered_maze_ids) ensuring no row reverts to an earlier maze."""
    seen = []
    for row in rows:
        if not seen or seen[-1] != row.maze_id:
            if row.maze_id in seen:
                return False, seen + [row.maze_id]
            seen.append(row.maze_id)
    return True, seen


def _load_d_t6_raw(t, rec_path):
    raw_lines = [line for line in rec_path.read_text(encoding="utf-8").splitlines() if line.strip()]
    t.check("recording file has header and data lines", len(raw_lines) >= 2, f"{len(raw_lines)} lines")
    if len(raw_lines) < 2:
        return None
    raw_entries = []
    try:
        header = json.loads(raw_lines[0])
        validate_file("recording_header", header)
        for line_no, raw in enumerate(raw_lines[1:], start=2):
            entry = json.loads(raw)
            validate_file("recording_line", entry)
            validate(entry["topic"], entry["msg"])
            raw_entries.append((float(entry["t_recv_s"]), line_no, entry["topic"], entry["msg"]))
    except (json.JSONDecodeError, ValidationError, KeyError) as exc:
        t.check("recording header and lines match IF-09 schemas", False, str(exc))
        return None
    t.check("recording header and lines match IF-09 schemas", True, "")
    return sorted(raw_entries, key=lambda item: (item[0], item[1]))


def _check_d_t6_raw_alignment(t, rows, sorted_entries):
    maze_mix_errors = []
    label_or_fresh_errors = []
    for r in rows:
        g_snap = _latest_raw_at_or_before(sorted_entries, T.GAME_STATE, r.t_recv_s)
        m_snap = _latest_raw_at_or_before(sorted_entries, T.VISION_MAZE, r.t_recv_s)
        dm_snap = _latest_raw_at_or_before(sorted_entries, T.PLAN_DISTANCE_MAP, r.t_recv_s)
        rt_snap = _raw_route_for_ball_seq(sorted_entries, r.ball_seq, r.t_recv_s)
        p_snap = _latest_raw_at_or_before(sorted_entries, T.PLATFORM_STATE, r.t_recv_s)
        if not (g_snap and m_snap and dm_snap and rt_snap and p_snap):
            maze_mix_errors.append(f"seq {r.ball_seq}: missing raw snapshot")
            continue
        tg, g, tm, m = g_snap[0], g_snap[1], m_snap[0], m_snap[1]
        tdm, dm, trt, rt, tp, p = dm_snap[0], dm_snap[1], rt_snap[0], rt_snap[1], p_snap[0], p_snap[1]
        if (
            (tg, tm, tdm, trt, tp)
            != (r.t_game_state_s, r.t_maze_s, r.t_distance_map_s, r.t_route_s, r.t_platform_state_s)
        ):
            maze_mix_errors.append(f"seq {r.ball_seq}: joined timestamp mismatch")
        if (
            r.route_ball_seq != r.ball_seq
            or g["state"] != "playing"
            or rt["status"] != "valid"
            or len({r.maze_id, g["maze_id"], m["maze_id"], dm["maze_id"], rt["maze_id"]}) != 1
        ):
            maze_mix_errors.append(f"seq {r.ball_seq}: maze/route/state mismatch")
        if (
            r.platform_age_ms > T.CONTROLLER_INPUT_MAX_AGE_MS
            or r.route_age_ms > T.CONTROLLER_INPUT_MAX_AGE_MS
            or abs(trt - r.t_recv_s) * _D_T6_MS_PER_S > T.CONTROLLER_INPUT_MAX_AGE_MS
            or r.game_state_age_ms > T.GAME_STATE_MAX_AGE_MS
            or r.applied_tilt_x_deg != float(p["applied_tilt_x_deg"])
            or r.applied_tilt_y_deg != float(p["applied_tilt_y_deg"])
            or r.mode != g["mode"]
        ):
            label_or_fresh_errors.append(f"seq {r.ball_seq}: freshness/label/mode mismatch")
    t.check("no cross-maze mixing and exact route ball_seq match", not maze_mix_errors, str(maze_mix_errors[:3]))
    t.check("fresh inputs, applied_tilt label, and game/state.mode", not label_or_fresh_errors, str(label_or_fresh_errors[:3]))


def _check_d_t6_stale_and_imitation(t, rows, all_rows, imit_rows):
    clean_seqs = {r.ball_seq for r in rows}
    imit_seqs = {r.ball_seq for r in imit_rows}
    stale_ok = True
    stale_detail = []
    for r in all_rows:
        if r.platform_age_ms > T.CONTROLLER_INPUT_MAX_AGE_MS:
            if (
                not r.is_platform_stale
                or r.is_usable_for_imitation
                or r.ball_seq in clean_seqs
                or r.ball_seq in imit_seqs
            ):
                stale_ok = False
                stale_detail.append(r.ball_seq)
    expected_imit_seqs = {r.ball_seq for r in rows if r.source in ("glove", "ai", "simple")}
    if imit_seqs != expected_imit_seqs:
        stale_ok = False
        stale_detail.append("imitation_rows filter mismatch")
    t.check("stale platform rows marked and excluded from training/imitation", stale_ok, f"bad={stale_detail}")


def _check_d_t6_expected(t, rows, all_rows, loaded, seen_mazes):
    if not (t.fixture_dir / "expected.json").exists():
        return
    expected = t.load_json("expected.json")
    actual_rows = [
        {
            "ball_seq": r.ball_seq, "maze_id": r.maze_id, "mode": r.mode,
            "applied_tilt_x_deg": r.applied_tilt_x_deg, "applied_tilt_y_deg": r.applied_tilt_y_deg,
            "target_points_mm": r.target_points_mm,
            "is_episode_start": r.is_episode_start,
            "prev_command_x_deg": r.prev_command_x_deg, "prev_command_y_deg": r.prev_command_y_deg,
        }
        for r in rows
    ]
    actual_stale_seqs = sorted(r.ball_seq for r in all_rows if r.is_platform_stale)
    t.check("maze_ids match expected.json", seen_mazes == expected["maze_ids"], f"{seen_mazes} vs {expected['maze_ids']}")
    t.check("kept training rows match expected.json", actual_rows == expected["kept_rows"], f"{len(actual_rows)} vs {len(expected['kept_rows'])}")
    t.check("stale-marked rows match expected.json", actual_stale_seqs == expected["stale_platform_ball_seqs"], f"{actual_stale_seqs} vs {expected['stale_platform_ball_seqs']}")
    t.check("excluded counts match expected.json", loaded.stats.excluded == expected["excluded"], f"{loaded.stats.excluded}")


@suite.test("D-T6", "Training rows", requirement="D-R6")
def d_t6(t):
    rec_path = t.fixture_dir / "recording_maze_change.jsonl"
    if not rec_path.exists():
        candidates = sorted(t.fixture_dir.glob("*.jsonl"))
        if not candidates:
            raise FileNotFoundError(f"{t.test_id}: no *.jsonl recording found in {t.fixture_dir}")
        rec_path = candidates[0]

    sorted_entries = _load_d_t6_raw(t, rec_path)
    if sorted_entries is None:
        return

    reader = RecordingReader()
    loaded = reader.load(rec_path)
    rows = reader.training_rows()
    all_rows = reader.training_rows(include_stale_platform=True)
    imit_rows = reader.imitation_rows()
    t.check("produced clean training rows", len(rows) > 0, f"{len(rows)} kept rows")

    causal_violations = [
        r.ball_seq for r in all_rows
        if r.t_game_state_s > r.t_recv_s or r.t_platform_state_s > r.t_recv_s
        or r.t_maze_s > r.t_recv_s or r.t_distance_map_s > r.t_recv_s
    ]
    t.check("causal context timestamps (t_ctx <= t_recv_s)", not causal_violations, f"violations={causal_violations}")
    _check_d_t6_raw_alignment(t, rows, sorted_entries)
    _check_d_t6_stale_and_imitation(t, rows, all_rows, imit_rows)
    is_contiguous, seen_mazes = _maze_transitions_are_contiguous(rows)
    t.check("maze transitions stay contiguous without reverting", is_contiguous, f"mazes={seen_mazes}")
    _check_d_t6_expected(t, rows, all_rows, loaded, seen_mazes)


D_T7_AXES = ("x", "y")  # D4: a positive tilt_x moves the ball to +x, a positive tilt_y to +y
D_T7_SIDEWAYS_AXIS = {"x": "y", "y": "x"}  # the axis that gets no tilt


def _load_fixture_maze(t, name: str) -> MazeGrid:
    """The maze file: a name in the fixture folder, or a path from the repository root (e.g. shared/mazes/)."""
    for path in (t.fixture_dir / name, MODULE_DIR.parent / name):
        if path.exists():
            return MazeGrid.load(str(path))
    raise FileNotFoundError(f"{t.test_id}: maze file {name} is neither in {t.fixture_dir} nor in the repository")


def _roll_d_t7(env, maze: MazeGrid, params: dict, axis: str) -> dict[str, float]:
    """Ball movement (mm) on each axis after duration_s of a constant positive target tilt on `axis`."""
    observation, info = env.reset(seed=int(params["seed"]), options={"maze": maze, "randomize": params["randomize"]})
    start_mm = {name: float(observation[f"{name}_mm"]) for name in D_T7_AXES}
    action_deg = [float(params["tilt_deg"]) if name == axis else 0.0 for name in D_T7_AXES]
    for _ in range(math.ceil(float(params["duration_s"]) / info["env_params"]["step_dt_s"])):
        observation, _, terminated, truncated, _ = env.step(action_deg)
        if terminated or truncated:
            break
    return {name: float(observation[f"{name}_mm"]) - start_mm[name] for name in D_T7_AXES}


def _check_d_t7_axis(t, env, maze: MazeGrid, params: dict, axis: str) -> bool:
    """Checks one axis; False when TrainEnv refuses the maze or the options, so the other axis is not tried."""
    try:
        moved_mm = _roll_d_t7(env, maze, params, axis)
    except ValueError as exc:  # TrainEnv refuses the maze (not valid, larger than the plate) or the options
        return t.check(f"TrainEnv accepts maze {maze.maze_id} and the options", False, str(exc))
    towards_mm, sideways_mm = moved_mm[axis], moved_mm[D_T7_SIDEWAYS_AXIS[axis]]
    min_move_mm = float(params["min_move_mm"])
    # ASSUMPTION: D-T7 says only "ball moves towards the positive axis". It counts when the ball moved at least
    # min_move_mm towards +axis and less sideways than that, so swapped x and y axes fail as well.
    t.check(f"+tilt_{axis} moves the ball towards +{axis}", towards_mm >= min_move_mm and abs(sideways_mm) < towards_mm,
            f"{towards_mm:+.1f} mm towards +{axis}, {sideways_mm:+.1f} mm sideways, at least {min_move_mm} mm needed")
    return True


def _run_d_t7(t, env, maze: MazeGrid, params: dict) -> None:
    tilt_deg = float(params["tilt_deg"])
    max_tilt_deg = env.config.max_tilt_deg
    settings = f"maze {maze.maze_id}, seed {params['seed']}, randomize {json.dumps(params['randomize'])}"
    if not t.check("tilt_deg is positive and within max_tilt_deg", 0.0 < tilt_deg <= max_tilt_deg,
                   f"{tilt_deg} deg, max_tilt_deg {max_tilt_deg}; {settings}"):
        return
    for axis in D_T7_AXES:
        if not _check_d_t7_axis(t, env, maze, params, axis):
            return


@suite.test("D-T7", "Signs", requirement="D-R7")
def d_t7(t):
    # Imported here, so the other tests of this file run without PyBullet.
    from ai.train_env import TrainEnv

    params = t.load_json("params.json")
    try:
        maze = _load_fixture_maze(t, params["maze_file"])
    except ValidationError as exc:
        t.check("maze file matches maze_file.schema.json", False, str(exc))
        return
    env = TrainEnv()
    try:
        _run_d_t7(t, env, maze, params)
    finally:
        env.close()


if __name__ == "__main__":
    suite.main()
