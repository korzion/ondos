"""Evaluator (D.5): compares the AI Controller and the PID Controller on fixed scenarios in TrainEnv.

    run(controller, scenarios) -> list[dict]    play every scenario, one result per scenario
    report(runs) -> dict                        success rate, median time, wall hits and tilt smoothness

A scenario is a maze and the seed of the episode. Both controllers play the same scenarios with the same
TrainEnv configuration, limits and time limit, so their reports can be compared.
"""
from __future__ import annotations

import statistics
from collections.abc import Mapping, Sequence

from ai._model_env import NO_COMMAND_DEG, ModelEnv, pid_action
from ai.ai_controller import AIController
from ai.common.action_scaling import FULL_TILT_SCALE_PCT, to_target_tilt_deg
from ai.common.observation_builder import ObservationBuilder
from ai.train_env import TrainEnv
from ai.train_env_config import TrainEnvConfig, load_train_env_config
from pid_controller import PIDController
from shared.mazes import MazeGrid

Scenario = tuple[MazeGrid, int]  # a maze and the seed of the episode


class Evaluator:
    """Plays scenarios with a controller and summarizes the results."""

    def __init__(self, config: TrainEnvConfig | None = None) -> None:
        """config: TrainEnv's configuration; config/train_env.json when it is not given."""
        self._config = config or load_train_env_config()

    def run(self, controller: AIController | PIDController, scenarios: Sequence[Scenario]) -> list[dict]:
        """Play every scenario in order and return one result per scenario:
        maze_id, seed, reached_exit, time_s, wall_hits and tilt_change_deg (mean absolute change between
        the commands, in degrees). The PID Controller must be built with the max_tilt_deg of the config, or
        ValueError is raised: the AI and the PID play with the same limits (D.5)."""
        if not isinstance(controller, (AIController, PIDController)):
            raise TypeError(f"cannot evaluate {type(controller).__name__}: need an AIController or a PIDController")
        if isinstance(controller, PIDController) and controller.max_tilt_deg != self._config.max_tilt_deg:
            raise ValueError(f"the PID max_tilt_deg is {controller.max_tilt_deg}, the config has "
                             f"{self._config.max_tilt_deg}: both controllers must play with the same limits")
        train_env = TrainEnv(self._config)
        try:
            return [self._play(train_env, controller, maze, seed) for maze, seed in scenarios]
        finally:
            train_env.close()

    def report(self, runs: Sequence[Mapping]) -> dict:
        """The summary of the results of run(); a timed-out run is in them with time_s = the time limit."""
        if not runs:
            raise ValueError("no runs to report")
        reached_exit = sum(1 for run in runs if run["reached_exit"])
        return {
            "runs": len(runs),
            "reached_exit": reached_exit,
            "success_rate": reached_exit / len(runs),
            "median_time_s": statistics.median(run["time_s"] for run in runs),
            "mean_wall_hits": statistics.fmean(run["wall_hits"] for run in runs),
            "mean_tilt_change_deg": statistics.fmean(run["tilt_change_deg"] for run in runs),
        }

    def _play(self, train_env: TrainEnv, controller: AIController | PIDController, maze: MazeGrid,
              seed: int) -> dict:
        """One episode from its reset to its end, as one result."""
        # The PID Controller does not use the observation, so the default scales do for it.
        observation_builder = (controller.observation_builder if isinstance(controller, AIController)
                               else ObservationBuilder())
        env = ModelEnv(train_env, observation_builder, [maze])
        observation, info = env.reset(seed=seed)
        max_tilt_deg = info["env_params"]["max_tilt_deg"]
        frame_period_s = info["env_params"]["step_dt_s"]
        frames = wall_hits = 0
        tilt_changes_deg = []
        previous_command_deg = NO_COMMAND_DEG
        terminated = truncated = False
        while not (terminated or truncated):
            action = _action(controller, observation, info, frame_period_s, max_tilt_deg)
            command_deg = to_target_tilt_deg(action, max_tilt_deg, FULL_TILT_SCALE_PCT)
            if info["is_episode_start"]:
                # At the start and after frames without a route the plate is level, and the controllers start
                # again from it.
                previous_command_deg = NO_COMMAND_DEG
            tilt_changes_deg.append(_mean_abs_change(previous_command_deg, command_deg))
            previous_command_deg = command_deg
            observation, _, terminated, truncated, info = env.step(action)
            frames += info["frames"]
            wall_hits += len(info["wall_hits"])
        # ASSUMPTION (#68): TrainEnv does not report the time, so the time of a run is the number of frames
        # times the frame period of the episode; a dropped frame is not seen, for both controllers. A run that
        # does not reach the exit counts as the time limit (D-R2).
        time_s = frames * frame_period_s if terminated else self._config.time_limit_s
        return {"maze_id": maze.maze_id, "seed": seed, "reached_exit": terminated, "time_s": time_s,
                "wall_hits": wall_hits, "tilt_change_deg": statistics.fmean(tilt_changes_deg)}


def _action(controller: AIController | PIDController, observation: dict, info: dict, frame_period_s: float,
            max_tilt_deg: float) -> tuple[float, float]:
    """The normalized action of the controller for the current observation and info."""
    # ASSUMPTION (#68): the PID's dt is the frame period of the episode, as in the PID demonstrations (#67),
    # and the evaluation keeps frame drops on, so both controllers play under the same conditions.
    if isinstance(controller, PIDController):
        return pid_action(controller, info, frame_period_s, max_tilt_deg)
    # ASSUMPTION (#68): the AI plays with the default runtime settings (full tilt scale, no smoothing). With
    # them the OutputShaper does not change the command, so it is not called.
    return controller.act(observation)


def _mean_abs_change(previous_deg: Sequence[float], command_deg: Sequence[float]) -> float:
    """The mean over both axes of the absolute change from the previous command."""
    # ASSUMPTION (#68): D.5 does not define tilt smoothness; it is the mean absolute change between
    # successive commands, lower is smoother. The first command, and the first one after frames without a
    # route, is compared with the level plate, as in AutoControllerApp.
    return statistics.fmean(abs(command - previous) for command, previous in zip(command_deg, previous_deg))
