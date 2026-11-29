"""BCTrainer (D.5): imitation (behaviour cloning), step 1 of Learning.

    fit(observations, actions, source)    train the model on rows
    save(models_dir) -> model_version     write bc-<YYYYMMDD>-<n>.zip and its JSON

A row is an observation as ObservationBuilder builds it and the command given in that situation as a
normalized action (-1...1 per axis): the PID command for demonstrations of the PID Controller, the applied
tilt for recorded glove games (D.5 table). The model is a Stable-Baselines3 PPO model, so PPOTrainer can
start from its weights and the AI Controller loads it like every other model (ai/README.md, Model files).
"""
from __future__ import annotations

import datetime
import json
from collections.abc import Mapping, Sequence
from pathlib import Path

import gymnasium
import numpy as np
import torch
from stable_baselines3 import PPO

from ai.common.action_scaling import ACTION_SPACE
from ai.common.observation_builder import ObservationBuilder
from ai.common.observation_scales import ObservationScales
from ai.model_metadata import ModelMetadata
from ai.model_versions import DEFAULT_MODELS_DIR, metadata_file, model_file, next_model_version, policy_of

METHOD = "bc"
POLICY_CLASS = "MultiInputPolicy"  # the observation is a dict (ai/README.md, Model files)
MODEL_DEVICE = "cpu"  # a small MLP: it trains in seconds on the CPU
# STARTING VALUES, to be tuned with the first trained models.
DEFAULT_EPOCHS = 30
DEFAULT_BATCH_SIZE = 256
DEFAULT_LEARNING_RATE = 1e-3
VALIDATION_FRACTION = 0.1  # rows kept out of the training, to measure the error on rows the model has not seen
MIN_ROWS = 2  # one row to train on and one to validate
JSON_INDENT = 2


class _SpacesOnlyEnv(gymnasium.Env):
    """PPO builds its network from the spaces of an environment; behaviour cloning never steps one."""

    observation_space = ObservationBuilder.observation_space()
    action_space = ACTION_SPACE


class BCTrainer:
    """Trains the step 1 model on rows of observation and action."""

    def __init__(self, observation_scales: ObservationScales | None = None, seed: int = 0,
                 epochs: int = DEFAULT_EPOCHS, batch_size: int = DEFAULT_BATCH_SIZE,
                 learning_rate: float = DEFAULT_LEARNING_RATE) -> None:
        """observation_scales: the scales the observations of the rows were built with; saved with the model."""
        self._observation_scales = observation_scales or ObservationScales()
        self._seed = seed
        self._epochs = epochs
        self._batch_size = batch_size
        self._learning_rate = learning_rate
        self._model = PPO(POLICY_CLASS, _SpacesOnlyEnv(), device=MODEL_DEVICE, seed=seed)
        self._training: dict | None = None  # "training" of the model's JSON; None before fit()

    def fit(self, observations: Sequence[Mapping[str, np.ndarray]], actions: Sequence[Sequence[float]],
            source: Mapping) -> None:
        """Train the model to give the action of each row for its observation.

        source: where the rows come from (free-form); saved as training data in the model's JSON (D.5)."""
        inputs, labels = _as_tensors(observations, actions)
        generator = torch.Generator().manual_seed(self._seed)
        row_order = torch.randperm(len(labels), generator=generator)
        validation_count = max(1, round(len(labels) * VALIDATION_FRACTION))
        validation_rows, training_rows = row_order[:validation_count], row_order[validation_count:]
        policy = self._model.policy
        optimizer = torch.optim.Adam(policy.parameters(), lr=self._learning_rate)
        policy.set_training_mode(True)
        for _ in range(self._epochs):
            shuffled_rows = training_rows[torch.randperm(len(training_rows), generator=generator)]
            for batch_rows in shuffled_rows.split(self._batch_size):
                loss = self._loss(inputs, labels, batch_rows)
                optimizer.zero_grad()
                loss.backward()
                optimizer.step()
        policy.set_training_mode(False)
        with torch.no_grad():
            validation_loss = float(self._loss(inputs, labels, validation_rows))
        self._training = {
            "method": METHOD, "source": dict(source), "rows": len(labels), "validation_rows": validation_count,
            "validation_loss": validation_loss, "epochs": self._epochs, "batch_size": self._batch_size,
            "learning_rate": self._learning_rate, "seed": self._seed, "net_arch": policy.net_arch,
        }

    def save(self, models_dir: Path = DEFAULT_MODELS_DIR) -> str:
        """Write the model file and its JSON into models_dir; returns the new model_version."""
        if self._training is None:
            raise RuntimeError("call fit() before save()")
        models_dir = Path(models_dir)
        models_dir.mkdir(parents=True, exist_ok=True)
        model_version = next_model_version(METHOD, datetime.date.today(), models_dir)
        self._model.save(model_file(models_dir, model_version))
        metadata = ModelMetadata(model_version, policy_of(model_version), self._observation_scales, self._training)
        metadata_text = json.dumps(metadata.to_dict(), indent=JSON_INDENT)
        metadata_file(models_dir, model_version).write_text(metadata_text, encoding="utf-8")
        return model_version

    def _loss(self, inputs: dict[str, torch.Tensor], labels: torch.Tensor, rows: torch.Tensor) -> torch.Tensor:
        """Mean squared error between the model's action and the action of the rows. The model's action is
        the mean of its action distribution, which is what the AI Controller uses (deterministic)."""
        row_inputs = {key: values[rows] for key, values in inputs.items()}
        model_actions = self._model.policy.get_distribution(row_inputs).distribution.mean
        return torch.nn.functional.mse_loss(model_actions, labels[rows])


def _as_tensors(observations: Sequence[Mapping[str, np.ndarray]],
                actions: Sequence[Sequence[float]]) -> tuple[dict[str, torch.Tensor], torch.Tensor]:
    """The rows as one tensor for each observation key and one for the actions."""
    if len(observations) != len(actions) or len(actions) < MIN_ROWS:
        raise ValueError(f"fit() needs at least {MIN_ROWS} rows and one action for each observation, "
                         f"got {len(observations)} observations and {len(actions)} actions")
    inputs = {key: torch.as_tensor(np.stack([observation[key] for observation in observations]))
              for key in ObservationBuilder.observation_space().spaces}
    return inputs, torch.as_tensor(np.asarray(actions, dtype=np.float32))
