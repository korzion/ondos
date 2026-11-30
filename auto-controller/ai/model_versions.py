"""Model files in ai/models/ and their model_version names (D.5).

A model is <model_version>.zip (a Stable-Baselines3 PPO file) with <model_version>.json beside it.
model_version is <method>-<YYYYMMDD>-<n>, e.g. ppo-20261201-2; the method gives the policy kind.
n counts the models of one day across both methods (bc-20261201-1, then ppo-20261201-2), so the newest
model is the one with the latest date and, on that date, the highest n.
"""
from __future__ import annotations

import datetime
import re
from pathlib import Path

DEFAULT_MODELS_DIR = Path(__file__).resolve().parent / "models"
MODEL_FILE_SUFFIX = ".zip"
METADATA_FILE_SUFFIX = ".json"
DATE_FORMAT = "%Y%m%d"  # the <YYYYMMDD> of a model_version
MODEL_VERSION_PATTERN = re.compile(r"^(?P<method>ppo|bc)-(?P<date>\d{8})-(?P<number>\d+)$")
# ai/status policy (IF-06) of each training method: PPO = reinforcement learning, BC = behaviour cloning.
# ASSUMPTION (#64): D.5 only shows the method ppo; bc is the method name of the step 1 (imitation) models.
POLICY_BY_METHOD = {"ppo": "rl", "bc": "imitation"}


def is_model_version(text: str) -> bool:
    return MODEL_VERSION_PATTERN.match(text) is not None


def policy_of(model_version: str) -> str:
    """ai/status policy of a model: rl for ppo-…, imitation for bc-…"""
    match = MODEL_VERSION_PATTERN.match(model_version)
    if match is None:
        raise ValueError(f"{model_version!r} is not a model_version (<method>-<YYYYMMDD>-<n>)")
    return POLICY_BY_METHOD[match["method"]]


def model_file(models_dir: Path, model_version: str) -> Path:
    return Path(models_dir) / f"{model_version}{MODEL_FILE_SUFFIX}"


def metadata_file(models_dir: Path, model_version: str) -> Path:
    return Path(models_dir) / f"{model_version}{METADATA_FILE_SUFFIX}"


def list_model_versions(models_dir: Path = DEFAULT_MODELS_DIR) -> list[str]:
    """model_version of every complete model (model file and JSON) in models_dir, oldest first."""
    models_dir = Path(models_dir)
    if not models_dir.is_dir():
        return []
    versions = [path.stem for path in models_dir.glob(f"*{MODEL_FILE_SUFFIX}")
                if is_model_version(path.stem) and metadata_file(models_dir, path.stem).is_file()]
    return sorted(versions, key=_age_key)


def newest_model_version(models_dir: Path = DEFAULT_MODELS_DIR) -> str | None:
    """The model loaded on start when no model_version is set (D.5); None if there is no model."""
    versions = list_model_versions(models_dir)
    return versions[-1] if versions else None


def next_model_version(method: str, day: datetime.date, models_dir: Path = DEFAULT_MODELS_DIR) -> str:
    """The name of a new model trained on day: the next n of that day, counted across both methods.
    A model file or JSON that is there alone keeps its number, so a new model never overwrites it."""
    if method not in POLICY_BY_METHOD:
        raise ValueError(f"unknown training method {method!r}; known: {sorted(POLICY_BY_METHOD)}")
    date_text = day.strftime(DATE_FORMAT)
    matches = (MODEL_VERSION_PATTERN.match(path.stem) for path in Path(models_dir).glob("*"))
    numbers_of_day = [int(match["number"]) for match in matches if match and match["date"] == date_text]
    return f"{method}-{date_text}-{max(numbers_of_day, default=0) + 1}"


def _age_key(model_version: str) -> tuple[str, int, str]:
    match = MODEL_VERSION_PATTERN.match(model_version)
    return match["date"], int(match["number"]), match["method"]
