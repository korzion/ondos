"""Weight export (D.5): writes the policy network of a model as JSON, so the C++ AI Controller computes the
action without PyTorch, and golden vectors to check that network against.

Run it in auto-controller/:

    python -m ai.weight_export [MODEL_VERSION ...]    without a name: the newest model

ai/models/<model_version>.weights.json

    {"model_version": "ppo-20261201-2",
     "input_keys": ["target_points_mm", ...],
     "output_min": -1.0, "output_max": 1.0,
     "layers": [{"activation": "tanh", "biases": [...], "weights": [[...], ...]}, ...]}

The network input is the observation values in the order of input_keys; target_points_mm gives its points one
after another (x, y, x, y, x, y). Each layer computes weights · input + biases, then its activation; weights has
one row per output. The output of the last layer, limited to output_min … output_max, is the action (the model
limits it the same way). The numbers are float32.

cpp/tests/golden/mlp/<model_version>_golden.json

    {"model_version": "ppo-20261201-2",
     "cases": [{"name": ..., "observation": {...}, "network_input": [...], "action": [x, y]}, ...]}

action is what AIController.act() answers for observation; network_input is the same observation as the network
reads it. Nothing is written unless the exported network gives the action of every case.
"""
from __future__ import annotations

import argparse
import json
from collections.abc import Sequence
from pathlib import Path

import numpy as np
from stable_baselines3 import PPO
from torch import nn

from ai._golden_cases import golden_observations
from ai.ai_controller import AIController
from ai.common.observation_builder import OBSERVATION_DTYPE
from ai.model_versions import DEFAULT_MODELS_DIR, model_file, newest_model_version

WEIGHTS_FILE_SUFFIX = ".weights.json"
GOLDEN_FILE_SUFFIX = "_golden.json"
DEFAULT_GOLDEN_DIR = Path(__file__).resolve().parents[1] / "cpp" / "tests" / "golden" / "mlp"
MODEL_DEVICE = "cpu"
TANH = "tanh"
NO_ACTIVATION = "none"
ACTIVATION_NAMES = {nn.Tanh: TANH}
# float32 sums in another order differ in the last digits; a wrong weight, order or activation differs far more.
ACTION_TOLERANCE = 1e-5


class WeightExportError(RuntimeError):
    """The model cannot be written as a weight file: nothing was written."""


def weights_file(models_dir: Path, model_version: str) -> Path:
    return Path(models_dir) / f"{model_version}{WEIGHTS_FILE_SUFFIX}"


def golden_file(golden_dir: Path, model_version: str) -> Path:
    return Path(golden_dir) / f"{model_version}{GOLDEN_FILE_SUFFIX}"


def export_model(models_dir: Path, model_version: str, golden_dir: Path) -> None:
    """Write the weight file of model_version into models_dir and its golden vectors into golden_dir.

    Raises ModelLoadError for a model the AI Controller refuses and WeightExportError for a network the weight
    file cannot describe."""
    controller = AIController(models_dir)
    controller.load(model_version)
    model = PPO.load(model_file(models_dir, model_version), device=MODEL_DEVICE)
    weights = _weights(model, model_version)
    cases = [_golden_case(name, observation, controller, weights["input_keys"])
             for name, observation in golden_observations(controller.observation_builder)]
    _check_weights_give_the_actions(weights, cases)
    Path(golden_dir).mkdir(parents=True, exist_ok=True)
    _write(weights_file(models_dir, model_version), _weights_text(weights))
    _write(golden_file(golden_dir, model_version), _golden_text(model_version, cases))


def _write(path: Path, text: str) -> None:
    # newline="\n" keeps LF on Windows too, so the exporter writes the same file on every machine
    path.write_text(text, encoding="utf-8", newline="\n")


def _weights(model: PPO, model_version: str) -> dict:
    return {
        "model_version": model_version,
        "input_keys": list(model.policy.features_extractor.extractors),
        "output_min": float(model.action_space.low.min()),
        "output_max": float(model.action_space.high.max()),
        "layers": _layers(model.policy),
    }


def _layers(policy: nn.Module) -> list[dict]:
    """The layers from the observation to the action: the policy network, then the action layer."""
    layers: list[dict] = []
    for module in policy.mlp_extractor.policy_net:
        if isinstance(module, nn.Linear):
            layers.append(_layer(module))
        else:
            layers[-1]["activation"] = _activation_name(module)
    layers.append(_layer(policy.action_net))
    return layers


def _activation_name(module: nn.Module) -> str:
    name = ACTIVATION_NAMES.get(type(module))
    if name is None:
        raise WeightExportError(f"the weight file has no name for the activation {type(module).__name__}; "
                                f"known: {sorted(ACTIVATION_NAMES.values())}")
    return name


def _layer(linear: nn.Linear) -> dict:
    return {
        "activation": NO_ACTIVATION,
        "biases": _numbers(linear.bias.detach().numpy()),
        "weights": [_numbers(row) for row in linear.weight.detach().numpy()],
    }


def _numbers(values: np.ndarray) -> list[float]:
    # str() of a float32 is its shortest decimal form, which reads back as the same float32; float() alone would
    # write the 17 digits of the nearest double and double the file size.
    return [float(str(value)) for value in values]


def _golden_case(name: str, observation: dict[str, np.ndarray], controller: AIController,
                 input_keys: list[str]) -> dict:
    action = np.array(controller.act(observation), dtype=OBSERVATION_DTYPE)
    return {
        "name": name,
        "observation": {key: _observation_value(observation[key]) for key in input_keys},
        "network_input": _numbers(np.concatenate([observation[key].reshape(-1) for key in input_keys])),
        "action": _numbers(action),
    }


def _observation_value(values: np.ndarray) -> float | list[list[float]]:
    """A single value as a number (vx_mm_s), points as [x, y] pairs (target_points_mm)."""
    return _numbers(values)[0] if values.size == 1 else [_numbers(point) for point in values]


def _check_weights_give_the_actions(weights: dict, cases: list[dict]) -> None:
    for case in cases:
        action = _network_action(weights, case["network_input"])
        if not np.allclose(action, case["action"], rtol=0.0, atol=ACTION_TOLERANCE):
            raise WeightExportError(
                f"{weights['model_version']}: for the case {case['name']!r} the exported network answers "
                f"{action.tolist()}, the model {case['action']}")


def _network_action(weights: dict, network_input: list[float]) -> np.ndarray:
    """The action computed from the weight file contents alone, as its reader will."""
    values = np.array(network_input, dtype=OBSERVATION_DTYPE)
    for layer in weights["layers"]:
        values = (np.array(layer["weights"], dtype=OBSERVATION_DTYPE) @ values
                  + np.array(layer["biases"], dtype=OBSERVATION_DTYPE))
        if layer["activation"] == TANH:
            values = np.tanh(values)
    return np.clip(values, weights["output_min"], weights["output_max"])


def _weights_text(weights: dict) -> str:
    """JSON with one matrix row per line, so the file can be read and a retrained model gives a line diff."""
    head = "".join(f" {json.dumps(key)}: {json.dumps(value)},\n" for key, value in weights.items() if key != "layers")
    layers = ",\n".join(_layer_text(layer) for layer in weights["layers"])
    return f'{{\n{head} "layers": [\n{layers}\n ]\n}}\n'


def _layer_text(layer: dict) -> str:
    rows = ",\n".join(f"    {json.dumps(row)}" for row in layer["weights"])
    return (f'  {{"activation": {json.dumps(layer["activation"])},\n'
            f'   "biases": {json.dumps(layer["biases"])},\n'
            f'   "weights": [\n{rows}\n   ]}}')


def _golden_text(model_version: str, cases: list[dict]) -> str:
    """JSON with one case per line."""
    case_lines = ",\n".join(f"  {json.dumps(case)}" for case in cases)
    return f'{{\n "model_version": {json.dumps(model_version)},\n "cases": [\n{case_lines}\n ]\n}}\n'


def main(argv: Sequence[str] | None = None) -> None:
    parser = argparse.ArgumentParser(prog="python -m ai.weight_export", description=__doc__.splitlines()[0])
    parser.add_argument("model_version", nargs="*", help="models to export (default: the newest model)")
    arguments = parser.parse_args(argv)
    model_versions = arguments.model_version or [newest_model_version(DEFAULT_MODELS_DIR)]
    for model_version in model_versions:
        export_model(DEFAULT_MODELS_DIR, model_version, DEFAULT_GOLDEN_DIR)
        print(f"{weights_file(DEFAULT_MODELS_DIR, model_version)}\n{golden_file(DEFAULT_GOLDEN_DIR, model_version)}")


if __name__ == "__main__":
    main()
