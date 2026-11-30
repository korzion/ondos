"""TrainEnv as the model sees it: an internal helper of the trainers and the Evaluator (#67, #68), not a part of D.5.

Stable-Baselines3 trains on one environment object whose observation and action are the model's own.
TrainEnv (IF-08) gives the raw state and takes degrees, so this helper puts the code of ai/common
between them, as the AI Controller does at runtime.
"""
from __future__ import annotations

from collections.abc import Sequence

import gymnasium
import numpy as np

from ai.common.action_scaling import ACTION_SPACE, FULL_TILT_SCALE_PCT, to_target_tilt_deg
from ai.common.observation_builder import BALL_POSITION_KEYS, TILT_KEYS, VELOCITY_KEYS, ObservationBuilder
from ai.train_env import TrainEnv
from pid_controller import PIDController
from shared.mazes import MazeGrid

STATE_KEYS = BALL_POSITION_KEYS + VELOCITY_KEYS + TILT_KEYS  # what ObservationBuilder reads from the raw state
NO_COMMAND_DEG = (0.0, 0.0)  # the previous command after a reset (ObservationBuilder.build)


class ModelEnv(gymnasium.Env):
    """Episodes of TrainEnv on the given mazes, with the model's observation and action."""

    metadata = {"render_modes": []}

    def __init__(self, train_env: TrainEnv, observation_builder: ObservationBuilder,
                 mazes: Sequence[MazeGrid]) -> None:
        self.observation_space = observation_builder.observation_space()
        self.action_space = ACTION_SPACE
        self._train_env = train_env
        self._observation_builder = observation_builder
        self._mazes = list(mazes)

    def reset(self, *, seed: int | None = None, options: dict | None = None) -> tuple[dict, dict]:
        """Start an episode on one of the mazes, with random physics (D.5 step 2)."""
        super().reset(seed=seed)
        maze = self._mazes[self.np_random.integers(len(self._mazes))]
        state, info = self._train_env.reset(seed=seed, options={"maze": maze})
        self._previous_command_deg = NO_COMMAND_DEG
        # The ball is always seen in the first frame (SimulatedVision), so the first state has a route.
        self._last_observation = self._build_observation(state, info)
        return self._last_observation, _with_controller_inputs(info, state, is_episode_start=True)

    def step(self, action: np.ndarray) -> tuple[dict, float, bool, bool, dict]:
        """Apply the model's action (-1...1 per axis) until the next camera frame."""
        command_deg = to_target_tilt_deg(action, self._train_env.config.max_tilt_deg, FULL_TILT_SCALE_PCT)
        state, reward, terminated, truncated, info = self._train_env.step(np.array(command_deg))
        self._previous_command_deg = command_deg
        is_episode_start = False
        wall_hits, frames = list(info["wall_hits"]), 1
        while not info["target_points_mm"] and not (terminated or truncated):
            # ASSUMPTION (#67): without a route (ball not visible) the AI Controller sends nothing and starts
            # again with the previous command (0, 0); the platform levels the plate after its command timeout.
            # Here the plate is levelled at once, and the model gets the next observation that has a route.
            state, level_reward, terminated, truncated, info = self._train_env.step(np.array(NO_COMMAND_DEG))
            reward += level_reward
            wall_hits += info["wall_hits"]
            frames += 1
            self._previous_command_deg = NO_COMMAND_DEG
            is_episode_start = True
        if info["target_points_mm"]:
            self._last_observation = self._build_observation(state, info)
        # ASSUMPTION (#67): otherwise the episode ended while the ball was not visible, and no observation
        # can be built without a route. The last observation is given again.
        # For the Evaluator: the wall hits of all the TrainEnv steps of this model step, and their number as
        # frames (each step is one frame of the camera; a dropped frame is not seen).
        info = {**_with_controller_inputs(info, state, is_episode_start), "wall_hits": wall_hits, "frames": frames}
        return self._last_observation, reward, terminated, truncated, info

    def close(self) -> None:
        """Free the physics library of TrainEnv."""
        self._train_env.close()

    def _build_observation(self, state: dict, info: dict) -> dict[str, np.ndarray]:
        """The model's observation for a raw state of TrainEnv and the route points of its info."""
        values = {key: float(state[key]) for key in STATE_KEYS}  # TrainEnv gives 0-d arrays
        return self._observation_builder.build(values, values, self._previous_command_deg, info["target_points_mm"])


def pid_action(pid: PIDController, info: dict, frame_period_s: float, max_tilt_deg: float) -> tuple[float, float]:
    """The normalized action of the PID Controller for an info of this environment. It starts again when the
    info says so (no time step), and its command in degrees is divided by max_tilt_deg."""
    if info["is_episode_start"]:
        pid.reset()
    dt_s = None if info["is_episode_start"] else frame_period_s
    command_deg = pid.compute(info["ball"], info["target_points_mm"][0], dt_s)
    return command_deg[0] / max_tilt_deg, command_deg[1] / max_tilt_deg


def _with_controller_inputs(info: dict, state: dict, is_episode_start: bool) -> dict:
    """TrainEnv's info and what a controller that is not the model (the PID Controller) needs on the same
    episodes: the ball as in vision/ball, and whether the controllers start again with this observation
    (after a reset or after steps without a route)."""
    ball = {key: float(state[key]) for key in BALL_POSITION_KEYS + VELOCITY_KEYS}
    return {**info, "ball": ball, "is_episode_start": is_episode_start}
