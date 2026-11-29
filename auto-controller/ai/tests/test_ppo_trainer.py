import dataclasses
import datetime
import logging
import multiprocessing
from types import SimpleNamespace

import pytest
from stable_baselines3 import PPO

from ai.ai_controller import AIController
from ai.common.observation_scales import ObservationScales
from ai.model_metadata import ModelLoadError, load_model_metadata
from ai.model_versions import metadata_file, model_file
from ai.ppo_trainer import START_LOG_STD, STEPS_PER_ENV, PPOTrainer, _curve_point
from ai.tests.model_helpers import save_model
from ai.tests.test_train_env import CORRIDOR, ROOM
from ai.train_env_config import load_train_env_config

START_MODEL = "bc-20261101-1"
ENV_COUNT = 2
ONE_ROLLOUT = STEPS_PER_ENV * ENV_COUNT
SEED = 5  # not the seed of the start model, so a new network differs from the start model
SHORT_TIME_LIMIT_S = 1.0  # episodes end after at most 60 steps (60 frames per second), so a rollout has many
LONGEST_EPISODE_STEPS = 61
BALL = {"x_mm": 0.0, "y_mm": 0.0, "vx_mm_s": 30.0, "vy_mm_s": -10.0}
TILT = {"tilt_x_deg": 1.0, "tilt_y_deg": 0.5}
TARGETS = [[40.0, 0.0], [40.0, 40.0]]


@pytest.fixture
def models_dir(tmp_path):
    return tmp_path / "models"


def trainer_on(models_dir, **options) -> PPOTrainer:
    return PPOTrainer([ROOM, CORRIDOR], START_MODEL, models_dir, env_count=ENV_COUNT, seed=SEED, **options)


def action_of(models_dir, model_version) -> tuple[float, float]:
    """The action of a saved model for one fixed situation."""
    controller = AIController(models_dir)
    controller.load(model_version)
    return controller.act(controller.observation_builder.build(BALL, TILT, (0.0, 0.0), TARGETS))


def test_trained_model_is_saved_as_a_ppo_model_that_the_ai_controller_loads(models_dir):
    scales = ObservationScales(velocity_mm_s=250.0)
    save_model(models_dir, START_MODEL, scales=scales)
    config = dataclasses.replace(load_train_env_config(), time_limit_s=SHORT_TIME_LIMIT_S)
    trainer = trainer_on(models_dir, warmup_steps=0, config=config)
    trainer.train(total_steps=1)  # training goes on in whole rollouts, so this is one rollout
    assert multiprocessing.active_children() == []  # the environment processes are closed
    model_version = trainer.save(models_dir)
    assert model_version == f"ppo-{datetime.date.today():%Y%m%d}-1"
    controller = AIController(models_dir)
    controller.load()  # the newest model
    assert controller.model_version == model_version and controller.policy == "rl"
    metadata = load_model_metadata(metadata_file(models_dir, model_version), model_version)
    assert metadata.observation_scales == scales  # the scales of the model it started from
    training = metadata.training
    assert training["start_model_version"] == START_MODEL
    assert training["mazes"] == [ROOM.maze_id, CORRIDOR.maze_id]
    assert training["steps"] == ONE_ROLLOUT and training["env_count"] == ENV_COUNT and training["seed"] == SEED
    assert training["train_env"]["time_limit_s"] == SHORT_TIME_LIMIT_S  # TrainEnv's configuration is saved (IF-08)
    assert training["net_arch"]
    (point,) = training["curve"]
    assert point["steps"] == ONE_ROLLOUT
    assert 1.0 <= point["mean_episode_steps"] <= LONGEST_EPISODE_STEPS
    assert 0.0 <= point["exit_rate"] <= 1.0
    assert isinstance(point["mean_reward"], float)
    assert action_of(models_dir, model_version) != action_of(models_dir, START_MODEL)


def test_training_starts_from_the_start_model_and_keeps_its_policy_during_the_warmup(models_dir):
    save_model(models_dir, START_MODEL)
    trainer = trainer_on(models_dir, warmup_steps=ONE_ROLLOUT)
    trainer.train(total_steps=ONE_ROLLOUT)
    warmed_up_only = trainer.save()  # into the folder of the start model
    assert action_of(models_dir, warmed_up_only) == action_of(models_dir, START_MODEL)
    # The action noise starts small: a step 1 model comes with the noise of an untrained network (log_std 0).
    log_std = PPO.load(model_file(models_dir, warmed_up_only), device="cpu").policy.log_std
    assert log_std.tolist() == [START_LOG_STD, START_LOG_STD]


def test_policy_learns_in_the_rollouts_after_the_warmup(models_dir, caplog):
    save_model(models_dir, START_MODEL)
    trainer = trainer_on(models_dir, warmup_steps=ONE_ROLLOUT)
    with caplog.at_level(logging.INFO, logger="ai.ppo_trainer"):
        trainer.train(total_steps=ONE_ROLLOUT + 1)
    model_version = trainer.save(models_dir)
    training = load_model_metadata(metadata_file(models_dir, model_version), model_version).training
    assert [point["steps"] for point in training["curve"]] == [ONE_ROLLOUT, 2 * ONE_ROLLOUT]
    # One progress line per rollout, so a long training shows that it is alive.
    assert [str(point["steps"]) in message for point, message in zip(training["curve"], caplog.messages, strict=True)
            ] == [True, True]
    assert training["warmup_steps"] == ONE_ROLLOUT
    assert action_of(models_dir, model_version) != action_of(models_dir, START_MODEL)


def test_curve_point_has_the_means_of_the_last_episodes():
    """Stable-Baselines3 keeps the reward r and the length l of each ended episode, with the monitored keys."""
    episodes = [{"r": 1.0, "l": 10, "is_on_exit": True}, {"r": 3.0, "l": 30, "is_on_exit": False}]
    point = _curve_point(SimpleNamespace(num_timesteps=5, ep_info_buffer=episodes))
    assert point == {"steps": 5, "mean_reward": 2.0, "mean_episode_steps": 20.0, "exit_rate": 0.5}


def test_curve_point_has_no_means_before_an_episode_has_ended():
    point = _curve_point(SimpleNamespace(num_timesteps=5, ep_info_buffer=[]))
    assert point == {"steps": 5, "mean_reward": None, "mean_episode_steps": None, "exit_rate": None}


def test_missing_start_model_is_reported_before_training(models_dir):
    with pytest.raises(ModelLoadError):
        trainer_on(models_dir)


def test_save_before_train_is_refused(models_dir):
    save_model(models_dir, START_MODEL)
    with pytest.raises(RuntimeError):
        trainer_on(models_dir).save(models_dir)
