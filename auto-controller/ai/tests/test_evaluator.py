import dataclasses
import itertools

import pytest

from ai.ai_controller import AIController
from ai.common.observation_builder import ObservationBuilder
from ai.common.observation_scales import ObservationScales
from ai.evaluator import Evaluator
from ai.tests.model_helpers import save_model
from ai.tests.test_train_env import CORRIDOR, ROOM
from ai.train_env_config import TrainEnvConfig, load_train_env_config
from pid_controller import PIDController

MAX_TILT_DEG = load_train_env_config().max_tilt_deg
PROPORTIONAL_ONLY = {"pid_kp_deg_per_mm": 0.05, "pid_ki_deg_per_mm_per_s": 0.0, "pid_kd_deg_per_mm_s": 0.0,
                     "pid_integral_limit_deg": 2.0}
NO_GAINS = {**PROPORTIONAL_ONLY, "pid_kp_deg_per_mm": 0.0}
WITH_INTEGRAL = {**PROPORTIONAL_ONLY, "pid_ki_deg_per_mm_per_s": 1.0}
STRONG = {**PROPORTIONAL_ONLY, "pid_kp_deg_per_mm": 1.0}
# The ball is often hidden near the walls, so many frames have no route and the plate is levelled in them.
OFTEN_HIDDEN = dataclasses.replace(load_train_env_config(), occlusion_rate_per_s=2.0, occlusion_wall_gap_mm=20.0,
                                   occlusion_min_ms=250.0, occlusion_max_ms=400.0)
TIME_MARGIN_S = 0.3  # more than the dropped frames of a short run, less than its frames without a route
# The scripted commands are (M, M/2) and (-M, 0) with M = MAX_TILT_DEG. From the level plate the first one changes
# (M + M/2) / 2 = 0.75 M on average over the axes; every later one changes (2M + M/2) / 2 = 1.25 M.
FIRST_CHANGE_PER_MAX_TILT = 0.75
LATER_CHANGE_PER_MAX_TILT = 1.25
RESULT_KEYS = {"maze_id", "seed", "reached_exit", "time_s", "wall_hits", "tilt_change_deg"}


def pid(settings: dict) -> PIDController:
    return PIDController(settings, MAX_TILT_DEG)


def run_result(reached_exit: bool, time_s: float, wall_hits: int, tilt_change_deg: float) -> dict:
    return {"maze_id": "test-open", "seed": 1, "reached_exit": reached_exit, "time_s": time_s,
            "wall_hits": wall_hits, "tilt_change_deg": tilt_change_deg}


def test_report_gives_success_rate_median_time_and_the_means():
    # The means differ from the medians (3.0 and 0.75 against 2 and 0.5).
    runs = [run_result(True, 10.0, 1, 0.25), run_result(True, 20.0, 6, 0.5),
            run_result(False, 120.0, 2, 1.5)]  # a timed-out run counts as 120 s (D-R2)
    assert Evaluator().report(runs) == {
        "runs": 3, "reached_exit": 2, "success_rate": pytest.approx(2 / 3), "median_time_s": 20.0,
        "mean_wall_hits": 3.0, "mean_tilt_change_deg": 0.75}


def test_report_without_runs_is_refused():
    with pytest.raises(ValueError):
        Evaluator().report([])


def test_pid_controller_reaches_the_exit_within_the_time_limit():
    [result] = Evaluator().run(pid(PROPORTIONAL_ONLY), [(CORRIDOR, 3)])
    assert set(result) == RESULT_KEYS
    assert (result["maze_id"], result["seed"], result["reached_exit"]) == (CORRIDOR.maze_id, 3, True)
    assert 0.0 < result["time_s"] < load_train_env_config().time_limit_s


def test_run_that_does_not_reach_the_exit_counts_as_the_time_limit():
    config = dataclasses.replace(load_train_env_config(), time_limit_s=1.0)
    [result] = Evaluator(config).run(pid(NO_GAINS), [(CORRIDOR, 3)])
    assert result["reached_exit"] is False
    assert result["time_s"] == 1.0
    assert result["tilt_change_deg"] == 0.0  # the PID never leaves the level plate
    assert result["wall_hits"] == 0  # and the ball never moves


def test_strong_gain_makes_the_ball_hit_the_walls_many_times():
    [result] = Evaluator().run(pid(STRONG), [(CORRIDOR, 1)])
    assert result["wall_hits"] > 1


def test_time_is_measured_on_the_clock_that_ends_the_run_at_the_time_limit():
    # Frames without a route count too, so a limit a little over the time of the run keeps it, a little under ends it.
    [run] = Evaluator(OFTEN_HIDDEN).run(pid(PROPORTIONAL_ONLY), [(CORRIDOR, 2)])
    assert run["reached_exit"] is True
    longer = dataclasses.replace(OFTEN_HIDDEN, time_limit_s=run["time_s"] + TIME_MARGIN_S)
    shorter = dataclasses.replace(OFTEN_HIDDEN, time_limit_s=run["time_s"] - TIME_MARGIN_S)
    [kept] = Evaluator(longer).run(pid(PROPORTIONAL_ONLY), [(CORRIDOR, 2)])
    [cut] = Evaluator(shorter).run(pid(PROPORTIONAL_ONLY), [(CORRIDOR, 2)])
    assert kept["reached_exit"] is True and kept["time_s"] == pytest.approx(run["time_s"])
    assert cut["reached_exit"] is False


class ScriptedAI(AIController):
    """An AI Controller without a model: gives the scripted actions in turn and counts them."""

    def __init__(self) -> None:
        super().__init__()
        self.acts = 0
        self._actions = itertools.cycle([(1.0, 0.5), (-1.0, 0.0)])

    @property
    def observation_builder(self) -> ObservationBuilder:
        return ObservationBuilder()

    def act(self, observation: dict) -> tuple[float, float]:
        self.acts += 1
        return next(self._actions)


def test_tilt_change_is_the_mean_absolute_change_between_the_commands_from_the_level_plate():
    config = dataclasses.replace(load_train_env_config(), time_limit_s=0.5)
    controller = ScriptedAI()
    [result] = Evaluator(config).run(controller, [(CORRIDOR, 3)])
    commands = controller.acts
    assert commands > 2
    expected_deg = MAX_TILT_DEG * (FIRST_CHANGE_PER_MAX_TILT + LATER_CHANGE_PER_MAX_TILT * (commands - 1)) / commands
    assert result["tilt_change_deg"] == pytest.approx(expected_deg)


def test_same_scenarios_give_the_same_results_and_another_seed_another_result():
    scenarios = [(ROOM, 1), (CORRIDOR, 2)]
    evaluator = Evaluator()
    assert evaluator.run(pid(PROPORTIONAL_ONLY), scenarios) == evaluator.run(pid(PROPORTIONAL_ONLY), scenarios)
    [first] = evaluator.run(pid(PROPORTIONAL_ONLY), [(CORRIDOR, 1)])
    [other] = evaluator.run(pid(PROPORTIONAL_ONLY), [(CORRIDOR, 2)])
    assert first["time_s"] != other["time_s"]


def test_a_scenario_gives_the_same_result_after_another_one():
    evaluator = Evaluator()
    [_, second] = evaluator.run(pid(WITH_INTEGRAL), [(ROOM, 1), (CORRIDOR, 2)])
    [alone] = evaluator.run(pid(WITH_INTEGRAL), [(CORRIDOR, 2)])
    assert second == alone  # the integral of the PID starts from zero in every episode


def test_a_controller_that_is_neither_ai_nor_pid_is_refused():
    with pytest.raises(TypeError):
        Evaluator().run(object(), [(ROOM, 1)])


def test_a_pid_controller_with_another_max_tilt_than_the_config_is_refused():
    with pytest.raises(ValueError):
        Evaluator().run(PIDController(PROPORTIONAL_ONLY, MAX_TILT_DEG + 1.0), [(ROOM, 1)])


def short_config() -> TrainEnvConfig:
    return dataclasses.replace(load_train_env_config(), time_limit_s=2.0)


def ai_controllers(models_dir, *scales: ObservationScales) -> list[AIController]:
    """One AI Controller for each of the scales, with the same untrained weights."""
    controllers = []
    for number, model_scales in enumerate(scales, start=1):
        save_model(models_dir, f"ppo-20261201-{number}", scales=model_scales)
        controller = AIController(models_dir)
        controller.load(f"ppo-20261201-{number}")
        controllers.append(controller)
    return controllers


def test_ai_controller_gives_a_result_with_the_keys_and_types_of_a_run(tmp_path):
    [controller] = ai_controllers(tmp_path, ObservationScales())
    [result] = Evaluator(short_config()).run(controller, [(CORRIDOR, 3)])
    assert set(result) == RESULT_KEYS
    assert isinstance(result["maze_id"], str) and isinstance(result["seed"], int)
    assert isinstance(result["reached_exit"], bool) and isinstance(result["time_s"], float)
    assert isinstance(result["wall_hits"], int) and isinstance(result["tilt_change_deg"], float)


def test_the_observation_is_built_with_the_scales_of_the_model(tmp_path):
    small_scales = ObservationScales(velocity_mm_s=5.0, tilt_deg=1.0, target_offset_mm=1.0)
    default, small = ai_controllers(tmp_path, ObservationScales(), small_scales)
    evaluator = Evaluator(short_config())
    assert evaluator.run(default, [(CORRIDOR, 3)]) != evaluator.run(small, [(CORRIDOR, 3)])
