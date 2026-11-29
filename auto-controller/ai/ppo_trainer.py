"""PPOTrainer (D.5): reinforcement learning (PPO), step 2 of Learning.

    train(total_steps)                    train in TrainEnv, starting from the weights of a step 1 model
    save(models_dir) -> model_version     write ppo-<YYYYMMDD>-<n>.zip and its JSON

Several copies of TrainEnv run in parallel processes. Every episode has one of the given mazes and random
physics (IF-08), so the model does not fit one maze or one exact platform.
"""
from __future__ import annotations

import functools
import logging
from collections.abc import Sequence
from pathlib import Path

import torch
from stable_baselines3 import PPO
from stable_baselines3.common.env_util import make_vec_env
from stable_baselines3.common.vec_env import SubprocVecEnv, VecEnv

from ai._model_env import _ModelEnv
from ai._model_saving import MODEL_DEVICE, POLICY_CLASS, save_model
from ai.common.observation_builder import ObservationBuilder
from ai.common.observation_scales import ObservationScales
from ai.model_metadata import load_model_metadata
from ai.model_versions import DEFAULT_MODELS_DIR, metadata_file, model_file
from ai.train_env import TrainEnv
from ai.train_env_config import TrainEnvConfig, load_train_env_config
from shared.mazes import MazeGrid

log = logging.getLogger(__name__)

METHOD = "ppo"
# ASSUMPTION (#67): the environment processes start with "spawn", the only way on Windows, so that training
# runs the same on every laptop. A script that calls train() needs the usual `if __name__ == "__main__":`.
START_METHOD = "spawn"
EXIT_KEY = "is_on_exit"  # TrainEnv's step info (IF-08); true at the end of an episode that reached the exit
# STARTING VALUES, to be tuned with the first trained models.
DEFAULT_ENV_COUNT = 8
DEFAULT_WARMUP_STEPS = 100_000
STEPS_PER_ENV = 1024    # steps of each environment in one rollout
BATCH_SIZE = 2048
LEARNING_RATE = 1e-4    # below the Stable-Baselines3 default, so the first updates keep what step 1 learned
# ASSUMPTION (#67): a step 1 model has no trained action noise (it comes with 1.0, the whole range), so
# the noise starts at exp(-1.0) = 0.37 of -1...1 and PPO tunes it from there.
START_LOG_STD = -1.0


class PPOTrainer:
    """Trains the step 2 model in parallel copies of TrainEnv, starting from a step 1 model."""

    def __init__(self, mazes: Sequence[MazeGrid], start_model_version: str, models_dir: Path = DEFAULT_MODELS_DIR,
                 env_count: int = DEFAULT_ENV_COUNT, seed: int = 0, warmup_steps: int = DEFAULT_WARMUP_STEPS,
                 config: TrainEnvConfig | None = None) -> None:
        """start_model_version: the step 1 model in models_dir whose weights and observation scales are used.
        warmup_steps: only the value network learns in the rollouts that start before this many steps.
        config: TrainEnv's configuration; config/train_env.json when it is not given."""
        self._mazes = list(mazes)
        self._start_model_version = start_model_version
        self._models_dir = Path(models_dir)
        self._config = config or load_train_env_config()
        self._env_count = env_count
        self._seed = seed
        self._warmup_steps = warmup_steps
        # Read here, so a missing or wrong start model is reported before any process is started.
        start_metadata = load_model_metadata(metadata_file(self._models_dir, start_model_version), start_model_version)
        self._observation_scales = start_metadata.observation_scales
        self._model: PPO | None = None
        self._curve: list[dict] = []

    def train(self, total_steps: int) -> None:
        """Train a new model from the start model, in whole rollouts, until total_steps are reached."""
        env = self._parallel_envs()
        try:
            self._model = self._start_model(env)
            self._curve = []
            rollout_steps = STEPS_PER_ENV * self._env_count
            while self._model.num_timesteps < total_steps:
                # ASSUMPTION (#67): a step 1 model has no trained value network, and its poor values would
                # spoil the policy in the first updates. So the policy is kept as it is during the warm-up.
                _set_policy_trainable(self._model, self._model.num_timesteps >= self._warmup_steps)
                self._model.learn(rollout_steps, reset_num_timesteps=False)
                self._curve.append(_curve_point(self._model))
                log.info("PPO training: %s", self._curve[-1])
        finally:
            env.close()

    def save(self, models_dir: Path | None = None) -> str:
        """Write the model file and its JSON into models_dir (the folder of the start model when it is not
        given); returns the new model_version."""
        if self._model is None:
            raise RuntimeError("call train() before save()")
        training = {
            "method": METHOD, "start_model_version": self._start_model_version,
            "mazes": [maze.maze_id for maze in self._mazes], "train_env": self._config.to_dict(),
            "env_count": self._env_count, "seed": self._seed, "steps": self._model.num_timesteps,
            "warmup_steps": self._warmup_steps, "steps_per_env": STEPS_PER_ENV, "batch_size": BATCH_SIZE,
            "learning_rate": LEARNING_RATE, "start_log_std": START_LOG_STD,
            "net_arch": self._model.policy.net_arch, "curve": self._curve,
        }
        return save_model(self._model, METHOD, self._observation_scales, training, models_dir or self._models_dir)

    def _parallel_envs(self) -> VecEnv:
        make_env = functools.partial(_make_env, self._config, self._observation_scales, self._mazes)
        return make_vec_env(make_env, n_envs=self._env_count, vec_env_cls=SubprocVecEnv,
                            vec_env_kwargs={"start_method": START_METHOD},
                            monitor_kwargs={"info_keywords": (EXIT_KEY,)})

    def _start_model(self, env: VecEnv) -> PPO:
        """A PPO model on env with the policy weights of the start model."""
        model = PPO(POLICY_CLASS, env, learning_rate=LEARNING_RATE, n_steps=STEPS_PER_ENV, batch_size=BATCH_SIZE,
                    seed=self._seed, device=MODEL_DEVICE)
        start_model = PPO.load(model_file(self._models_dir, self._start_model_version), device=MODEL_DEVICE)
        model.policy.load_state_dict(start_model.policy.state_dict())
        with torch.no_grad():
            model.policy.log_std.fill_(START_LOG_STD)
        return model


def _make_env(config: TrainEnvConfig, observation_scales: ObservationScales, mazes: Sequence[MazeGrid]) -> _ModelEnv:
    """One copy of the training environment; called in its own process."""
    return _ModelEnv(TrainEnv(config), ObservationBuilder(observation_scales), mazes)


def _set_policy_trainable(model: PPO, is_trainable: bool) -> None:
    """Let the updates change the part of the network that chooses the action, or keep it as it is."""
    policy = model.policy
    action_parameters = [*policy.mlp_extractor.policy_net.parameters(), *policy.action_net.parameters(),
                         policy.log_std]
    for parameter in action_parameters:
        parameter.requires_grad_(is_trainable)


def _curve_point(model: PPO) -> dict:
    """One point of the learning curve: means over the episodes that ended lately (Stable-Baselines3 keeps
    the last 100). The values are None until an episode has ended."""
    episodes = list(model.ep_info_buffer)
    return {
        "steps": model.num_timesteps,
        "mean_reward": _mean([episode["r"] for episode in episodes]),
        "mean_episode_steps": _mean([episode["l"] for episode in episodes]),
        "exit_rate": _mean([float(episode[EXIT_KEY]) for episode in episodes]),
    }


def _mean(values: list[float]) -> float | None:
    return sum(values) / len(values) if values else None
