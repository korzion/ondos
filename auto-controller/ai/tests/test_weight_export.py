"""The exported files are checked the way the C++ AI Controller will use them: a small network written here in
plain Python reads the weight file and must give the actions of the Stable-Baselines3 model."""
import json
import math
import shutil
from pathlib import Path

import numpy as np
import pytest
import torch
from stable_baselines3 import PPO

from ai.ai_controller import AIController
from ai.common.action_scaling import ACTION_SPACE
from ai.common.observation_builder import ObservationBuilder
from ai.model_versions import DEFAULT_MODELS_DIR, list_model_versions, metadata_file, model_file
from ai.tests.model_helpers import StubEnv, save_model
from ai.weight_export import DEFAULT_GOLDEN_DIR, WeightExportError, export_model, golden_file, weights_file

MODEL_VERSION = "ppo-20261201-1"
LARGE_ACTION_GAIN = 200.0  # enough to pass the limits; a far larger gain also enlarges the float32 rounding
BALL = {"x_mm": 12.0, "y_mm": -7.0, "vx_mm_s": 30.0, "vy_mm_s": -10.0}
TILT = {"tilt_x_deg": 1.0, "tilt_y_deg": -0.5}
PREVIOUS_ACTION = (0.8, -1.6)
TARGETS = [[40.0, 0.0], [40.0, 40.0], [80.0, 40.0]]
ACTION_TOLERANCE = 1e-6
FLOAT32_STEP = 1e-7  # a float32 near 1 written as text and read back


@pytest.fixture
def models_dir(tmp_path):
    return tmp_path / "models"


@pytest.fixture
def golden_dir(tmp_path):
    return tmp_path / "golden"


def loaded_controller(models_dir) -> AIController:
    controller = AIController(models_dir)
    controller.load(MODEL_VERSION)
    return controller


def save_model_with_large_actions(models_dir, **ppo_options) -> None:
    """An untrained model answers near 0; with a larger action layer its answers pass the action limits.
    ppo_options build another kind of network than the trainers do."""
    save_model(models_dir, MODEL_VERSION)
    env = StubEnv(ObservationBuilder.observation_space(), ACTION_SPACE)
    model = PPO("MultiInputPolicy", env, device="cpu", seed=0, **ppo_options)
    with torch.no_grad():
        model.policy.action_net.weight *= LARGE_ACTION_GAIN
    model.save(model_file(models_dir, MODEL_VERSION))


def nothing_was_written(models_dir, golden_dir) -> bool:
    return not weights_file(models_dir, MODEL_VERSION).exists() and not golden_dir.exists()


def read_json(path: Path) -> dict:
    return json.loads(path.read_text(encoding="utf-8"))


def exported_weights(models_dir, golden_dir) -> dict:
    export_model(models_dir, MODEL_VERSION, golden_dir)
    return read_json(weights_file(models_dir, MODEL_VERSION))


def network_action(weights: dict, network_input: list[float]) -> list[float]:
    """The action a reader of the weight file computes."""
    values = network_input
    for layer in weights["layers"]:
        values = [sum(weight * value for weight, value in zip(row, values, strict=True)) + bias
                  for row, bias in zip(layer["weights"], layer["biases"], strict=True)]
        if layer["activation"] == "tanh":
            values = [math.tanh(value) for value in values]
    return [min(max(value, weights["output_min"]), weights["output_max"]) for value in values]


def network_input(weights: dict, observation: dict) -> list[float]:
    return [float(value) for key in weights["input_keys"] for value in observation[key].reshape(-1)]


def as_observation(case_observation: dict) -> dict:
    """The observation of a golden case as ObservationBuilder gives it: float32 arrays."""
    spaces = ObservationBuilder.observation_space().spaces
    return {key: np.array(value, dtype=np.float32).reshape(spaces[key].shape)
            for key, value in case_observation.items()}


def test_exported_weights_give_the_action_of_the_model(models_dir, golden_dir):
    save_model(models_dir, MODEL_VERSION)
    controller = loaded_controller(models_dir)
    observation = controller.observation_builder.build(BALL, TILT, PREVIOUS_ACTION, TARGETS)

    weights = exported_weights(models_dir, golden_dir)

    assert weights["model_version"] == MODEL_VERSION
    assert weights["input_keys"] == ["target_points_mm", "target_tilt_x_deg", "target_tilt_y_deg",
                                     "tilt_x_deg", "tilt_y_deg", "vx_mm_s", "vy_mm_s"]
    assert (weights["output_min"], weights["output_max"]) == (-1.0, 1.0)
    action = network_action(weights, network_input(weights, observation))
    assert action == pytest.approx(controller.act(observation), abs=ACTION_TOLERANCE)


def test_golden_vectors_are_the_answers_of_the_ai_controller_clipped_ones_too(models_dir, golden_dir):
    save_model_with_large_actions(models_dir)
    controller = loaded_controller(models_dir)

    weights = exported_weights(models_dir, golden_dir)
    golden = read_json(golden_file(golden_dir, MODEL_VERSION))

    assert golden["model_version"] == MODEL_VERSION
    for case in golden["cases"]:
        observation = as_observation(case["observation"])
        assert case["action"] == pytest.approx(controller.act(observation), abs=FLOAT32_STEP), case["name"]
        as_float32 = np.array(case["network_input"], dtype=np.float32).tolist()
        assert as_float32 == network_input(weights, observation), case["name"]
        assert network_action(weights, case["network_input"]) == pytest.approx(case["action"],
                                                                                abs=ACTION_TOLERANCE), case["name"]
    sizes = [abs(value) for case in golden["cases"] for value in case["action"]]
    assert 1.0 in sizes and min(sizes) < 1.0, "the cases must hold clipped and unclipped actions"


@pytest.mark.parametrize("model_version", list_model_versions())
def test_the_committed_files_of_a_model_are_what_the_exporter_writes(model_version, models_dir, golden_dir):
    """A retrained or changed model needs `python -m ai.weight_export <model_version>` again."""
    models_dir.mkdir()
    shutil.copy(model_file(DEFAULT_MODELS_DIR, model_version), models_dir)
    shutil.copy(metadata_file(DEFAULT_MODELS_DIR, model_version), models_dir)

    export_model(models_dir, model_version, golden_dir)

    committed_weights = weights_file(DEFAULT_MODELS_DIR, model_version).read_text(encoding="utf-8")
    assert weights_file(models_dir, model_version).read_text(encoding="utf-8") == committed_weights
    cases = read_json(golden_file(golden_dir, model_version))["cases"]
    committed_cases = read_json(golden_file(DEFAULT_GOLDEN_DIR, model_version))["cases"]
    for case, committed in zip(cases, committed_cases, strict=True):
        assert case["name"] == committed["name"]
        assert case["network_input"] == committed["network_input"], case["name"]
        assert case["action"] == pytest.approx(committed["action"], abs=ACTION_TOLERANCE), case["name"]


def test_an_activation_the_weight_file_does_not_know_is_refused(models_dir, golden_dir):
    save_model_with_large_actions(models_dir, policy_kwargs={"activation_fn": torch.nn.ReLU})
    with pytest.raises(WeightExportError, match="ReLU"):
        export_model(models_dir, MODEL_VERSION, golden_dir)
    assert nothing_was_written(models_dir, golden_dir)


def test_a_model_that_limits_its_action_another_way_is_refused(models_dir, golden_dir):
    save_model_with_large_actions(models_dir, use_sde=True, policy_kwargs={"squash_output": True})
    with pytest.raises(WeightExportError, match="the exported network answers"):
        export_model(models_dir, MODEL_VERSION, golden_dir)
    assert nothing_was_written(models_dir, golden_dir)
