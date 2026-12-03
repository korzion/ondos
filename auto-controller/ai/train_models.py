"""Training script: trains and evaluates the bc and the ppo model, and shows the learning curve of a ppo model.

Run it in auto-controller/:

    python -m ai.train_models                            train bc and ppo, evaluate both, save the results
    python -m ai.train_models --curve [MODEL_VERSION]    print the learning curve of a ppo model (the newest model)

It only calls the parts of D.5 in order: PID demonstrations, BCTrainer, PPOTrainer and Evaluator.
"""
from __future__ import annotations

import argparse
import dataclasses
import logging
from collections.abc import Mapping, Sequence
from pathlib import Path

from ai._model_env import ModelEnv
from ai._model_saving import save_evaluation
from ai._pid_demonstrations import collect_pid_demonstrations
from ai.ai_controller import AIController
from ai.bc_trainer import BCTrainer
from ai.common.observation_builder import ObservationBuilder
from ai.evaluator import Evaluator, Scenario
from ai.model_metadata import ModelLoadError, load_model_metadata
from ai.model_versions import DEFAULT_MODELS_DIR, metadata_file, newest_model_version
from ai.ppo_trainer import DEFAULT_ENV_COUNT, PPOTrainer
from ai.train_env import MAZES_DIR, TrainEnv
from ai.train_env_config import TrainEnvConfig, load_train_env_config
from pid_controller import PIDController
from shared.mazes import MazeGrid

log = logging.getLogger(__name__)

# The default gains of AutoControllerApp (DEFAULT_PID_SETTINGS), written out: importing the app would pull in the
# bus. A test keeps the two equal.
PID_SETTINGS = {
    "pid_kp_deg_per_mm": 0.05,
    "pid_ki_deg_per_mm_per_s": 0.05,
    "pid_kd_deg_per_mm_s": 0.02,
    "pid_integral_limit_deg": 2.0,
}
DEMO_EPISODES = 300
PPO_STEPS = 3_000_000
EVALUATION_RUNS = 100  # D-R1: the runs of the AI
COMPARISON_RUNS = 20   # D-R2: the cases that the AI and the PID Controller both play
# Above every seed that training gives to an environment (the demonstrations: DEMONSTRATION_SEED, once; PPO:
# PPO_SEED and the numbers after it, one per environment), so the models are not evaluated on cases they trained on.
EVALUATION_FIRST_SEED = 1000
DEMONSTRATION_SEED = 0
BC_SEED = 0
PPO_SEED = 0
CURVE_TABLE_ROWS = 20
# The columns of the curve table: the key of a curve point, the width of the column and the format of its value.
CURVE_COLUMNS = (("steps", 10, "d"), ("mean_reward", 12, ".3f"), ("mean_episode_steps", 18, ".1f"),
                 ("exit_rate", 9, ".3f"))
COLUMN_SEPARATOR = "  "
MISSING_VALUE = "-"
NEWEST = ""  # --curve without a model_version: the newest model
LOG_FORMAT = "%(asctime)s %(levelname)s %(name)s: %(message)s"


def load_mazes() -> list[MazeGrid]:
    """Every maze file of shared/mazes/, sorted by name."""
    # D.5: training has "random mazes"; every episode is played with one of these.
    # ASSUMPTION (#202): shared/mazes/ has only the demo maze until the other layouts are decided, so for now
    # the models are trained on one maze.
    return [MazeGrid.load(str(path)) for path in sorted(MAZES_DIR.glob("*.json"))]


def train_models(mazes: Sequence[MazeGrid], models_dir: Path = DEFAULT_MODELS_DIR,
                 config: TrainEnvConfig | None = None, demo_episodes: int = DEMO_EPISODES,
                 ppo_steps: int = PPO_STEPS, env_count: int = DEFAULT_ENV_COUNT,
                 evaluation_runs: int = EVALUATION_RUNS, comparison_runs: int = COMPARISON_RUNS) -> tuple[str, str]:
    """Train the bc model on PID demonstrations and the ppo model from it, evaluate both and save the
    evaluation in their JSON. Returns the two model versions: bc and ppo.
    config: TrainEnv's configuration; config/train_env.json when it is not given.
    evaluation_runs: the runs of each model alone (D-R1). comparison_runs: the cases that each model and the
    PID Controller both play (D-R2)."""
    # ASSUMPTION (#68): D.5 has no training script among its parts; this file only calls the parts of D.5
    # (BCTrainer, PPOTrainer, Evaluator) in order, so that every member of the team trains the models with the
    # same procedure.
    config = config or load_train_env_config()
    bc_version = _train_bc(mazes, models_dir, config, demo_episodes)
    ppo_version = _train_ppo(mazes, bc_version, models_dir, config, env_count, ppo_steps)
    _evaluate((bc_version, ppo_version), mazes, models_dir, config, evaluation_runs, comparison_runs)
    return bc_version, ppo_version


def _train_bc(mazes: Sequence[MazeGrid], models_dir: Path, config: TrainEnvConfig, demo_episodes: int) -> str:
    """Step 1: collect the PID demonstrations, train the bc model on them and save it."""
    # ASSUMPTION (#67, #68): the PID demonstrations are played without frame drops, so that the dt of the PID
    # is right in every row (IF-08 describes the environment with occasional frame drops). PPO training and
    # the evaluation keep the frame drops on.
    demo_config = dataclasses.replace(config, frame_drop_chance=0.0)
    observation_builder = ObservationBuilder()
    env = ModelEnv(TrainEnv(demo_config), observation_builder, mazes)
    try:
        observations, actions, kept_episodes = collect_pid_demonstrations(
            env, PID_SETTINGS, demo_episodes, DEMONSTRATION_SEED)
    finally:
        env.close()
    log.info("PID demonstrations: %d of %d episodes kept, %d rows", kept_episodes, demo_episodes, len(actions))
    source = {"kind": "pid_demonstrations", "episodes": demo_episodes, "kept_episodes": kept_episodes,
              "seed": DEMONSTRATION_SEED, "mazes": _maze_ids(mazes), "pid_settings": PID_SETTINGS,
              "train_env": demo_config.to_dict()}
    trainer = BCTrainer(observation_builder.scales, seed=BC_SEED)
    trainer.fit(observations, actions, source)
    bc_version = trainer.save(models_dir)
    log.info("saved %s", bc_version)
    return bc_version


def _train_ppo(mazes: Sequence[MazeGrid], bc_version: str, models_dir: Path, config: TrainEnvConfig,
               env_count: int, ppo_steps: int) -> str:
    """Step 2: train the ppo model from the bc model and save it."""
    trainer = PPOTrainer(mazes, bc_version, models_dir, env_count=env_count, seed=PPO_SEED, config=config)
    trainer.train(ppo_steps)
    ppo_version = trainer.save()
    log.info("saved %s", ppo_version)
    return ppo_version


def _evaluate(model_versions: Sequence[str], mazes: Sequence[MazeGrid], models_dir: Path, config: TrainEnvConfig,
              evaluation_runs: int, comparison_runs: int) -> None:
    """Play the D-R1 runs with each model, and the D-R2 cases with each model and with the PID Controller;
    save the reports in the JSON of the models."""
    evaluator = Evaluator(config)
    d_r1_scenarios = _scenarios(mazes, evaluation_runs)
    d_r2_scenarios = _scenarios(mazes, comparison_runs)
    pid_report = evaluator.report(evaluator.run(PIDController(PID_SETTINGS, config.max_tilt_deg), d_r2_scenarios))
    log.info("PID Controller, D-R2 cases: %s", pid_report)
    for model_version in model_versions:
        controller = AIController(models_dir)
        controller.load(model_version)
        d_r1_report = evaluator.report(evaluator.run(controller, d_r1_scenarios))
        d_r2_report = evaluator.report(evaluator.run(controller, d_r2_scenarios))
        log.info("%s, D-R1 runs: %s", model_version, d_r1_report)
        log.info("%s, D-R2 cases: %s", model_version, d_r2_report)
        # ASSUMPTION (#68): D.5 says "evaluation results" for the model's JSON but not their form. Saved are
        # TrainEnv's configuration, the PID settings, the runs of the AI for D-R1, and for D-R2 the AI and the
        # PID on the same cases, which are the first cases of D-R1 (as in D-T2).
        save_evaluation(models_dir, model_version, {
            "train_env": config.to_dict(), "pid_settings": PID_SETTINGS,
            "d_r1": {"scenarios": _scenarios_summary(mazes, evaluation_runs), "ai": d_r1_report},
            "d_r2": {"scenarios": _scenarios_summary(mazes, comparison_runs), "ai": d_r2_report,
                     "pid": pid_report}})


def _scenarios(mazes: Sequence[MazeGrid], runs: int) -> list[Scenario]:
    # ASSUMPTION (#68): the scenarios take the mazes in turn and count the seeds up from EVALUATION_FIRST_SEED
    # (D.5 says "fixed maze/seed pairs" but not which).
    return [(mazes[number % len(mazes)], EVALUATION_FIRST_SEED + number) for number in range(runs)]


def _scenarios_summary(mazes: Sequence[MazeGrid], runs: int) -> dict:
    return {"mazes": _maze_ids(mazes), "first_seed": EVALUATION_FIRST_SEED, "runs": runs}


def _maze_ids(mazes: Sequence[MazeGrid]) -> list[str]:
    return [maze.maze_id for maze in mazes]


def saved_curve_table(models_dir: Path, model_version: str | None = None) -> str:
    """The curve table of a saved ppo model; of the newest model when model_version is not given."""
    model_version = model_version or newest_model_version(models_dir)
    if model_version is None:
        raise ValueError(f"no model in {models_dir}")
    training = load_model_metadata(metadata_file(models_dir, model_version), model_version).training
    if "curve" not in training:
        raise ValueError(f"{model_version} has no learning curve: only a ppo model has one")
    return curve_table(training["curve"])


def main(argv: Sequence[str] | None = None) -> None:
    """Train and evaluate the models, or with --curve print the learning curve of a saved model."""
    parser = argparse.ArgumentParser(prog="python -m ai.train_models", description=__doc__.splitlines()[0])
    parser.add_argument("--curve", nargs="?", const=NEWEST, metavar="MODEL_VERSION",
                        help="print the learning curve of a saved ppo model and do not train; without "
                             "MODEL_VERSION the newest model (a bc model has no curve)")
    arguments = parser.parse_args(argv)
    if arguments.curve is not None:
        try:
            print(saved_curve_table(DEFAULT_MODELS_DIR, None if arguments.curve == NEWEST else arguments.curve))
        except (ValueError, ModelLoadError) as error:
            parser.error(str(error))
        return
    logging.basicConfig(level=logging.INFO, format=LOG_FORMAT)
    train_models(load_mazes())


def curve_table(curve: Sequence[Mapping]) -> str:
    """The learning curve as a text table: a header and one row per point, at most CURVE_TABLE_ROWS of them."""
    if not curve:
        raise ValueError("the learning curve has no points")
    header = COLUMN_SEPARATOR.join(f"{name:>{width}}" for name, width, _ in CURVE_COLUMNS)
    return "\n".join([header, *(_curve_row(point) for point in _shown_points(curve))])


def _shown_points(curve: Sequence[Mapping]) -> list[Mapping]:
    """All the points, or CURVE_TABLE_ROWS equally spaced ones that include the first and the last."""
    if len(curve) <= CURVE_TABLE_ROWS:
        return list(curve)
    last_row = CURVE_TABLE_ROWS - 1
    return [curve[round(row * (len(curve) - 1) / last_row)] for row in range(CURVE_TABLE_ROWS)]


def _curve_row(point: Mapping) -> str:
    cells = []
    for name, width, value_format in CURVE_COLUMNS:
        text = MISSING_VALUE if point[name] is None else format(point[name], value_format)
        cells.append(f"{text:>{width}}")
    return COLUMN_SEPARATOR.join(cells)


if __name__ == "__main__":
    main()
