import datetime
import math

import numpy as np
import pytest

from ai.ai_controller import AIController
from ai.bc_trainer import BCTrainer
from ai.common.observation_builder import ObservationBuilder
from ai.common.observation_scales import ObservationScales
from ai.model_metadata import load_model_metadata
from ai.model_versions import metadata_file

SOURCE = {"kind": "test rows"}
SCALES = ObservationScales()  # rows() does not divide by scales, so any scales fit its observations
ROWS = 2000
NEW_ROWS = 200
SMALL_ROWS = 100
SMALL_VALIDATION_ROWS = 10  # a tenth of the rows is kept out of the training
EPOCHS = 60  # enough for the small network to learn the simple rule of rows()
CLOSE_ACTION_ERROR = 0.05  # mean error per axis; a model that has learned nothing is at about 0.5
SMALL_BATCH = 10  # many updates per epoch also with SMALL_ROWS
LARGE_LOSS = 0.25  # squared error of an action that is half the action range away


def rows(count: int, seed: int = 0) -> tuple[list[dict], list[tuple[float, float]]]:
    """Random observations, and as action twice the offset of the first route point, limited to -1...1."""
    rng = np.random.default_rng(seed)
    boxes = ObservationBuilder.observation_space().spaces
    observations, actions = [], []
    for _ in range(count):
        observation = {key: rng.uniform(-0.5, 0.5, box.shape).astype(np.float32) for key, box in boxes.items()}
        action_x, action_y = np.clip(2.0 * observation["target_points_mm"][0], -1.0, 1.0)
        observations.append(observation)
        actions.append((float(action_x), float(action_y)))
    return observations, actions


def mean_action_error(controller: AIController, observations: list[dict], actions: list) -> float:
    model_actions = np.array([controller.act(observation) for observation in observations])
    return float(np.mean(np.abs(model_actions - np.array(actions))))


@pytest.fixture
def models_dir(tmp_path):
    return tmp_path / "models"


def test_saved_model_acts_like_the_rows_it_was_fitted_to(models_dir):
    trainer = BCTrainer(SCALES, seed=0, epochs=EPOCHS)
    trainer.fit(*rows(ROWS), SOURCE)
    model_version = trainer.save(models_dir)
    controller = AIController(models_dir)
    controller.load()
    assert controller.model_version == model_version
    assert controller.policy == "imitation"
    assert mean_action_error(controller, *rows(NEW_ROWS, seed=1)) < CLOSE_ACTION_ERROR


def test_save_names_the_model_by_method_date_and_number_and_writes_its_json(models_dir):
    scales = ObservationScales(velocity_mm_s=250.0)
    trainer = BCTrainer(scales, seed=3, epochs=1)
    trainer.fit(*rows(SMALL_ROWS), SOURCE)
    today = datetime.date.today().strftime("%Y%m%d")
    assert trainer.save(models_dir) == f"bc-{today}-1"
    assert trainer.save(models_dir) == f"bc-{today}-2"
    assert sorted(path.name for path in models_dir.iterdir()) == [
        f"bc-{today}-1.json", f"bc-{today}-1.zip", f"bc-{today}-2.json", f"bc-{today}-2.zip"]
    metadata = load_model_metadata(metadata_file(models_dir, f"bc-{today}-1"), f"bc-{today}-1")
    assert metadata.observation_scales == scales
    assert metadata.training["source"] == SOURCE
    assert metadata.training["rows"] == SMALL_ROWS and metadata.training["validation_rows"] == SMALL_VALIDATION_ROWS
    assert metadata.training["seed"] == 3 and metadata.training["epochs"] == 1
    assert metadata.training["validation_loss"] > 0.0
    assert metadata.training["net_arch"]  # the network size is saved with the model (D.5)


def test_same_seed_and_rows_give_the_same_model(models_dir):
    observations, actions = rows(SMALL_ROWS)
    model_actions = []
    for number in (1, 2):
        trainer = BCTrainer(SCALES, seed=4, epochs=2)
        trainer.fit(observations, actions, SOURCE)
        controller = AIController(models_dir / str(number))
        controller.load(trainer.save(models_dir / str(number)))
        model_actions.append(controller.act(observations[0]))
    assert model_actions[0] == model_actions[1]


def test_two_rows_are_enough_one_to_train_on_and_one_to_validate(models_dir):
    observations, actions = rows(2)
    trainer = BCTrainer(SCALES, epochs=1)
    trainer.fit(observations, actions, SOURCE)
    model_version = trainer.save(models_dir)
    training = load_model_metadata(metadata_file(models_dir, model_version), model_version).training
    assert training["rows"] == 2 and training["validation_rows"] == 1
    assert math.isfinite(training["validation_loss"])


def test_validation_rows_are_the_last_rows_and_are_not_trained_on(models_dir):
    """The last tenth gets the opposite action; a model trained on these rows would follow it."""
    observations, actions = rows(SMALL_ROWS)
    usual_action = np.array(actions[-1])
    opposite_action = np.where(usual_action > 0.0, -1.0, 1.0)
    for row in range(SMALL_ROWS - SMALL_VALIDATION_ROWS, SMALL_ROWS):
        observations[row] = observations[-1]
        actions[row] = tuple(opposite_action)
    trainer = BCTrainer(SCALES, seed=0, epochs=EPOCHS, batch_size=SMALL_BATCH)
    trainer.fit(observations, actions, SOURCE)
    model_version = trainer.save(models_dir)
    controller = AIController(models_dir)
    controller.load(model_version)
    model_action = np.array(controller.act(observations[-1]))
    assert np.abs(model_action - usual_action).sum() < np.abs(model_action - opposite_action).sum()
    # The validation loss is measured on these rows, so it shows that the model does not follow them.
    training = load_model_metadata(metadata_file(models_dir, model_version), model_version).training
    assert training["validation_loss"] > LARGE_LOSS


def test_fit_needs_one_action_for_each_observation_and_two_rows():
    observations, actions = rows(SMALL_ROWS)
    with pytest.raises(ValueError):
        BCTrainer(SCALES).fit(observations, actions[:-1], SOURCE)
    with pytest.raises(ValueError):
        BCTrainer(SCALES).fit(observations[:1], actions[:1], SOURCE)


def test_save_before_fit_is_refused(models_dir):
    with pytest.raises(RuntimeError):
        BCTrainer(SCALES).save(models_dir)
    assert not models_dir.exists()


def test_trainer_is_not_built_without_the_observation_scales():
    """Default scales would be saved with a model whose rows were built with other scales."""
    with pytest.raises(TypeError):
        BCTrainer()
