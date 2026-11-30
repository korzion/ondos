"""Saving a trained model in the ai/models/ format (ai/README.md, Model files): an internal helper of
BCTrainer and PPOTrainer (#67), not a part of D.5. save_evaluation adds the evaluation to a saved model."""
from __future__ import annotations

import dataclasses
import datetime
import json
from pathlib import Path

from stable_baselines3 import PPO

from ai.common.observation_scales import ObservationScales
from ai.model_metadata import ModelMetadata, load_model_metadata
from ai.model_versions import metadata_file, model_file, next_model_version, policy_of

POLICY_CLASS = "MultiInputPolicy"  # the observation is a dict (ai/README.md, Model files)
MODEL_DEVICE = "cpu"  # a small MLP: the CPU is enough for training too
JSON_INDENT = 2


def save_model(model: PPO, method: str, observation_scales: ObservationScales, training: dict,
               models_dir: Path) -> str:
    """Write <model_version>.zip and its JSON into models_dir; returns the new model_version, which has
    today's date and the next number of the day."""
    models_dir = Path(models_dir)
    models_dir.mkdir(parents=True, exist_ok=True)
    model_version = next_model_version(method, datetime.date.today(), models_dir)
    model.save(model_file(models_dir, model_version))
    metadata = ModelMetadata(model_version, policy_of(model_version), observation_scales, training)
    _write_metadata(models_dir, metadata)
    return model_version


def save_evaluation(models_dir: Path, model_version: str, evaluation: dict) -> None:
    """Replace the evaluation in the JSON of a saved model; the other fields stay as they are."""
    path = metadata_file(models_dir, model_version)
    metadata = dataclasses.replace(load_model_metadata(path, model_version), evaluation=evaluation)
    _write_metadata(Path(models_dir), metadata)


def _write_metadata(models_dir: Path, metadata: ModelMetadata) -> None:
    metadata_text = json.dumps(metadata.to_dict(), indent=JSON_INDENT)
    metadata_file(models_dir, metadata.model_version).write_text(metadata_text, encoding="utf-8")
