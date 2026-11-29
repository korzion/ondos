"""Demonstrations of the PID Controller in the training environment: the data of step 1 (D.5).

An internal helper of BCTrainer (#67), not a part of D.5. The PID Controller plays episodes in the
trainers' environment, and each of its samples becomes one row: the observation the model would get,
and the PID command as the model's action (D.5 table: "label: the PID command").
"""
from __future__ import annotations

from collections.abc import Mapping

import numpy as np

from ai._model_env import _ModelEnv
from pid_controller import PIDController

Action = tuple[float, float]  # normalized, -1...1 per axis (ai/common/action_scaling.py)


def collect_pid_demonstrations(env: _ModelEnv, pid_settings: Mapping[str, float], episodes: int,
                               seed: int) -> tuple[list[dict[str, np.ndarray]], list[Action], int]:
    """Let the PID Controller play episodes; returns the observations, the actions and the number of
    episodes they come from. The same seed gives the same rows."""
    # ASSUMPTION (#67): only episodes in which the ball reaches the exit are kept, so the model does not
    # learn from a ball that the PID Controller could not bring to the exit.
    observations, actions, kept_episodes = [], [], 0
    for episode in range(episodes):
        observation, info = env.reset(seed=seed if episode == 0 else None)
        episode_observations, episode_actions, reached_exit = _play_episode(env, observation, info, pid_settings)
        if reached_exit:
            observations += episode_observations
            actions += episode_actions
            kept_episodes += 1
    return observations, actions, kept_episodes


def _play_episode(env: _ModelEnv, observation: dict, info: dict,
                  pid_settings: Mapping[str, float]) -> tuple[list[dict], list[Action], bool]:
    """One episode from its first observation to its end; the last value says if the ball reached the exit."""
    max_tilt_deg = info["env_params"]["max_tilt_deg"]
    # ASSUMPTION (#67): TrainEnv does not report the time of a frame, so the PID's dt is the frame period
    # of the episode (step_dt_s); a dropped frame is not seen.
    frame_period_s = info["env_params"]["step_dt_s"]
    pid = PIDController(pid_settings, max_tilt_deg)
    observations, actions = [], []
    terminated = truncated = False
    while not (terminated or truncated):
        if info["is_episode_start"]:
            pid.reset()
        dt_s = None if info["is_episode_start"] else frame_period_s
        command_deg = pid.compute(info["ball"], info["target_points_mm"][0], dt_s)
        action = (command_deg[0] / max_tilt_deg, command_deg[1] / max_tilt_deg)
        observations.append(observation)
        actions.append(action)
        observation, _, terminated, truncated, info = env.step(action)
    return observations, actions, terminated
