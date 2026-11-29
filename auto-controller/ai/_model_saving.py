"""Saving a trained model in the ai/models/ format (ai/README.md, Model files): an internal helper of
BCTrainer and PPOTrainer (#67), not a part of D.5."""
from __future__ import annotations

import datetime
import json
from pathlib import Path

from stable_baselines3 import PPO

from ai.common.observation_scales import ObservationScales
from ai.model_metadata import ModelMetadata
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
    metadata_text = json.dumps(metadata.to_dict(), indent=JSON_INDENT)
    metadata_file(models_dir, model_version).write_text(metadata_text, encoding="utf-8")
    return model_version
