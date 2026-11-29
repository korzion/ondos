import numpy as np
import pytest

from ai._model_env import _ModelEnv
from ai._pid_demonstrations import collect_pid_demonstrations
from ai.common.observation_builder import ObservationBuilder
from ai.tests.test_train_env import CORRIDOR, ROOM
from ai.train_env import TrainEnv
from ai.train_env_config import load_train_env_config

MAX_TILT_DEG = 4.0
STEP_DT_S = 0.02
# Only the integral term: the command grows by ki * error * dt in every step, so a reset of the PID shows.
INTEGRAL_ONLY = {"pid_kp_deg_per_mm": 0.0, "pid_ki_deg_per_mm_per_s": 1.0, "pid_kd_deg_per_mm_s": 0.0,
                 "pid_integral_limit_deg": 2.0}
PROPORTIONAL_ONLY = {"pid_kp_deg_per_mm": 0.05, "pid_ki_deg_per_mm_per_s": 0.0, "pid_kd_deg_per_mm_s": 0.0,
                     "pid_integral_limit_deg": 2.0}
TARGET_OFFSET_SCALE_MM = 100.0  # default observation scale of the route points


def controller_info(is_episode_start: bool = False) -> dict:
    """The info of the trainers' environment: ball at the origin, at rest, first route point at (10, -20) mm."""
    return {"ball": {"x_mm": 0.0, "y_mm": 0.0, "vx_mm_s": 0.0, "vy_mm_s": 0.0},
            "target_points_mm": [[10.0, -20.0]], "is_episode_start": is_episode_start}


class ScriptedEpisodes:
    """Stands in for the trainers' environment: scripted episodes, each a list of step outputs."""

    def __init__(self, episodes: list[list[tuple]]) -> None:
        self._episodes = list(episodes)
        self.seeds: list[int | None] = []
        self.actions: list[tuple[float, float]] = []

    def reset(self, *, seed=None) -> tuple:
        self.seeds.append(seed)
        self._steps = self._episodes.pop(0)
        env_params = {"max_tilt_deg": MAX_TILT_DEG, "step_dt_s": STEP_DT_S}
        return "reset observation", {**controller_info(is_episode_start=True), "env_params": env_params}

    def step(self, action) -> tuple:
        self.actions.append(tuple(action))
        return self._steps.pop(0)


def test_rows_are_the_observation_and_the_pid_command_as_a_normalized_action():
    env = ScriptedEpisodes([[
        ("observation 1", 0.0, False, False, controller_info()),
        ("observation 2", 0.0, False, False, controller_info()),
        ("observation 3", 0.0, False, False, controller_info(is_episode_start=True)),
        ("last observation", 0.0, True, False, controller_info())]])
    observations, actions, kept_episodes = collect_pid_demonstrations(env, INTEGRAL_ONLY, episodes=1, seed=5)
    assert observations == ["reset observation", "observation 1", "observation 2", "observation 3"]
    # Integral term per step: 1.0 deg/(mm s) * (10, -20) mm * 0.02 s = (0.2, -0.4) deg; / 4 deg = (0.05, -0.1).
    # The first sample has no time step, and after steps without a route the PID starts again.
    assert np.array(actions) == pytest.approx(np.array([(0.0, 0.0), (0.05, -0.1), (0.1, -0.2), (0.0, 0.0)]))
    assert env.actions == actions
    assert kept_episodes == 1


def test_only_episodes_that_reach_the_exit_are_kept():
    env = ScriptedEpisodes([
        [("out of time", 0.0, False, True, controller_info())],
        [("observation 1", 0.0, False, False, controller_info()),
         ("on the exit", 0.0, True, False, controller_info())]])
    observations, actions, kept_episodes = collect_pid_demonstrations(env, INTEGRAL_ONLY, episodes=2, seed=5)
    assert observations == ["reset observation", "observation 1"]
    assert len(actions) == 2
    assert kept_episodes == 1
    assert env.seeds == [5, None]  # one seed for the whole collection; later episodes go on from it


def real_env() -> _ModelEnv:
    return _ModelEnv(TrainEnv(), ObservationBuilder(), [ROOM, CORRIDOR])


def test_pid_controller_brings_the_ball_to_the_exit_in_train_env():
    env = real_env()
    observations, actions, kept_episodes = collect_pid_demonstrations(env, PROPORTIONAL_ONLY, episodes=4, seed=3)
    env.close()
    assert kept_episodes == 4
    assert len(observations) == len(actions) > 4
    assert all(env.observation_space.contains(observation) for observation in observations)
    assert np.all(np.abs(np.array(actions)) <= 1.0)
    # First sample of the first episode, ball at rest: command = kp * (first route point - ball), clamped
    # to max_tilt_deg (D.5); the observation has that offset divided by its scale.
    offset_mm = observations[0]["target_points_mm"][0] * TARGET_OFFSET_SCALE_MM
    max_tilt_deg = load_train_env_config().max_tilt_deg
    expected_deg = np.clip(PROPORTIONAL_ONLY["pid_kp_deg_per_mm"] * offset_mm, -max_tilt_deg, max_tilt_deg)
    assert np.array(actions[0]) == pytest.approx(expected_deg / max_tilt_deg, abs=1e-4)


def test_same_seed_gives_the_same_rows():
    collections = []
    for _ in range(2):
        env = real_env()
        collections.append(collect_pid_demonstrations(env, PROPORTIONAL_ONLY, episodes=2, seed=11))
        env.close()
    (first_observations, first_actions, _), (second_observations, second_actions, _) = collections
    assert first_actions == second_actions
    for first, second in zip(first_observations, second_observations, strict=True):
        assert all(np.array_equal(first[key], second[key]) for key in first)
