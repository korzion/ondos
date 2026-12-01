import dataclasses

import numpy as np
import pytest
from stable_baselines3.common.env_checker import check_env

from ai._model_env import ModelEnv
from ai.common.action_scaling import ACTION_SPACE
from ai.common.observation_builder import ObservationBuilder
from ai.tests.test_train_env import CORRIDOR, ROOM
from ai.train_env import TrainEnv
from ai.train_env_config import load_train_env_config

MAX_TILT_DEG = 4.0
STEPS = 30  # one second at the slowest camera rate


class ScriptedTrainEnv:
    """Stands in for TrainEnv: gives the scripted reset and step outputs and keeps what it was given."""

    def __init__(self, reset_output: tuple, step_outputs: list[tuple] = ()) -> None:
        self.config = dataclasses.replace(load_train_env_config(), max_tilt_deg=MAX_TILT_DEG)
        self._reset_output = reset_output
        self._step_outputs = list(step_outputs)
        self.reset_calls: list[dict] = []
        self.actions_deg: list[list[float]] = []
        self.is_closed = False

    def reset(self, *, seed=None, options=None) -> tuple:
        self.reset_calls.append({"seed": seed, "options": options})
        return self._reset_output

    def step(self, action) -> tuple:
        self.actions_deg.append([float(value) for value in action])
        return self._step_outputs.pop(0)

    def close(self) -> None:
        self.is_closed = True


def raw_state(x_mm=0.0, y_mm=0.0, vx_mm_s=0.0, vy_mm_s=0.0, tilt_x_deg=0.0, tilt_y_deg=0.0) -> dict:
    """The fields of TrainEnv's raw state (IF-08) that the model's observation is built from."""
    return {"x_mm": x_mm, "y_mm": y_mm, "vx_mm_s": vx_mm_s, "vy_mm_s": vy_mm_s,
            "tilt_x_deg": tilt_x_deg, "tilt_y_deg": tilt_y_deg}


def model_env(train_env) -> ModelEnv:
    return ModelEnv(train_env, ObservationBuilder(), [ROOM, CORRIDOR])


def test_spaces_are_the_ones_the_ai_controller_checks():
    env = model_env(ScriptedTrainEnv(reset_output=(raw_state(), {"target_points_mm": [[25.0, 0.0]]})))
    assert env.observation_space == ObservationBuilder.observation_space()
    assert env.action_space == ACTION_SPACE


def test_reset_gives_the_observation_of_observation_builder():
    state = raw_state(x_mm=10.0, y_mm=-20.0, vx_mm_s=50.0, vy_mm_s=-100.0, tilt_x_deg=1.5, tilt_y_deg=-3.0)
    info = {"target_points_mm": [[35.0, -20.0], [35.0, 5.0]]}
    observation, returned_info = model_env(ScriptedTrainEnv(reset_output=(state, info))).reset(seed=1)
    # Default scales: 500 mm/s, 15 deg, 100 mm. Route points are relative to the ball; the last one is repeated.
    assert observation["vx_mm_s"] == pytest.approx([0.1])
    assert observation["vy_mm_s"] == pytest.approx([-0.2])
    assert observation["tilt_x_deg"] == pytest.approx([0.1])
    assert observation["tilt_y_deg"] == pytest.approx([-0.2])
    assert observation["target_tilt_x_deg"] == [0.0] and observation["target_tilt_y_deg"] == [0.0]
    assert observation["target_points_mm"] == pytest.approx(np.array([[0.25, 0.0], [0.25, 0.25], [0.25, 0.25]]))
    assert returned_info["target_points_mm"] == info["target_points_mm"]


def test_reset_starts_train_env_on_one_of_the_mazes_with_the_seed():
    train_env = ScriptedTrainEnv(reset_output=(raw_state(), {"target_points_mm": [[25.0, 0.0]]}))
    env = model_env(train_env)
    for seed in range(20):
        env.reset(seed=seed)
    assert [call["seed"] for call in train_env.reset_calls] == list(range(20))
    assert all(set(call["options"]) == {"maze"} for call in train_env.reset_calls)  # randomize: TrainEnv's default
    drawn_maze_ids = {id(call["options"]["maze"]) for call in train_env.reset_calls}
    assert drawn_maze_ids == {id(ROOM), id(CORRIDOR)}


def test_step_gives_train_env_the_action_in_degrees_and_shows_it_as_the_previous_command():
    route = {"target_points_mm": [[25.0, 0.0]], "wall_hits": []}
    train_env = ScriptedTrainEnv(reset_output=(raw_state(), route),
                                 step_outputs=[(raw_state(vx_mm_s=50.0), 0.25, False, False, route)])
    env = model_env(train_env)
    env.reset(seed=1)
    observation, reward, terminated, truncated, info = env.step(np.array([0.5, -1.0], dtype=np.float32))
    assert train_env.actions_deg == [[2.0, -4.0]]  # -1...1 times max_tilt_deg (4 deg)
    assert observation["target_tilt_x_deg"] == pytest.approx([2.0 / 15.0])
    assert observation["target_tilt_y_deg"] == pytest.approx([-4.0 / 15.0])
    assert observation["vx_mm_s"] == pytest.approx([0.1])
    assert (reward, terminated, truncated) == (0.25, False, False)
    assert info["target_points_mm"] == route["target_points_mm"]


def test_without_a_route_the_plate_is_levelled_until_the_ball_is_seen_again():
    route, no_route = {"target_points_mm": [[25.0, 0.0]], "wall_hits": []}, {"target_points_mm": [], "wall_hits": []}
    train_env = ScriptedTrainEnv(reset_output=(raw_state(), route), step_outputs=[
        (raw_state(), 0.5, False, False, no_route),
        (raw_state(), 0.25, False, False, no_route),
        (raw_state(x_mm=5.0), 0.125, False, False, route)])
    env = model_env(train_env)
    env.reset(seed=1)
    observation, reward, terminated, truncated, info = env.step(np.array([1.0, 1.0], dtype=np.float32))
    # The model is not asked while there is no route: it gets the next observation that has one.
    assert train_env.actions_deg == [[4.0, 4.0], [0.0, 0.0], [0.0, 0.0]]
    assert reward == 0.875
    assert observation["target_points_mm"][0] == pytest.approx([0.2, 0.0])
    # As at runtime after a ball that was not visible: the previous command is (0, 0) again.
    assert observation["target_tilt_x_deg"] == [0.0] and observation["target_tilt_y_deg"] == [0.0]
    assert not terminated and not truncated and info["target_points_mm"] == route["target_points_mm"]


@pytest.mark.parametrize("ending", [(True, False), (False, True)])  # (terminated, truncated)
def test_episode_that_ends_without_a_route_gives_the_last_observation_again(ending):
    route, no_route = {"target_points_mm": [[25.0, 0.0]], "wall_hits": []}, {"target_points_mm": [], "wall_hits": []}
    train_env = ScriptedTrainEnv(reset_output=(raw_state(vx_mm_s=50.0), route), step_outputs=[
        (raw_state(), 0.5, False, False, no_route),
        (raw_state(), 0.25, *ending, no_route)])
    env = model_env(train_env)
    first_observation, _ = env.reset(seed=1)
    observation, reward, terminated, truncated, _ = env.step(np.array([1.0, 0.0], dtype=np.float32))
    assert (terminated, truncated) == ending
    assert reward == 0.75
    assert train_env.actions_deg == [[4.0, 0.0], [0.0, 0.0]]
    for key, value in first_observation.items():
        assert np.array_equal(observation[key], value)


def test_info_has_the_ball_and_the_episode_start_for_the_pid_controller():
    route, no_route = {"target_points_mm": [[25.0, 0.0]], "wall_hits": []}, {"target_points_mm": [], "wall_hits": []}
    start = raw_state(x_mm=10.0, y_mm=-20.0, vx_mm_s=50.0, vy_mm_s=-100.0)
    train_env = ScriptedTrainEnv(reset_output=(start, route), step_outputs=[
        (raw_state(x_mm=11.0), 0.0, False, False, route),
        (raw_state(), 0.0, False, False, no_route),
        (raw_state(x_mm=12.0), 0.0, False, False, route)])
    env = model_env(train_env)
    action = np.zeros(2, dtype=np.float32)
    _, reset_info = env.reset(seed=1)
    *_, step_info = env.step(action)
    *_, info_after_no_route = env.step(action)
    assert reset_info["ball"] == {"x_mm": 10.0, "y_mm": -20.0, "vx_mm_s": 50.0, "vy_mm_s": -100.0}
    assert reset_info["is_episode_start"] is True
    assert step_info["ball"]["x_mm"] == 11.0 and step_info["is_episode_start"] is False
    # After steps without a route the controllers start again, as after a reset.
    assert info_after_no_route["ball"]["x_mm"] == 12.0 and info_after_no_route["is_episode_start"] is True


def test_info_has_the_wall_hits_and_the_frames_of_the_whole_model_step():
    hit_a, hit_b, hit_c = ({"wall_side": side} for side in ("e", "n", "w"))
    route = {"target_points_mm": [[25.0, 0.0]], "wall_hits": [hit_a]}
    no_route = {"target_points_mm": [], "wall_hits": [hit_b]}
    train_env = ScriptedTrainEnv(reset_output=(raw_state(), route), step_outputs=[
        (raw_state(), 0.0, False, False, no_route),
        (raw_state(), 0.0, False, False, {"target_points_mm": [], "wall_hits": [hit_c]}),
        (raw_state(), 0.0, False, False, {"target_points_mm": [[25.0, 0.0]], "wall_hits": []}),
        (raw_state(), 0.0, False, False, {"target_points_mm": [[25.0, 0.0]], "wall_hits": [hit_a]})])
    env = model_env(train_env)
    action = np.zeros(2, dtype=np.float32)
    env.reset(seed=1)
    *_, levelled_info = env.step(action)
    *_, plain_info = env.step(action)
    # The first TrainEnv step and the two of levelling, in order; frames is their number (each is a camera frame).
    assert levelled_info["wall_hits"] == [hit_b, hit_c]
    assert levelled_info["frames"] == 3
    assert plain_info["wall_hits"] == [hit_a] and plain_info["frames"] == 1


def test_close_frees_train_env():
    train_env = ScriptedTrainEnv(reset_output=(raw_state(), {"target_points_mm": [[25.0, 0.0]]}))
    model_env(train_env).close()
    assert train_env.is_closed


def real_model_env() -> ModelEnv:
    return ModelEnv(TrainEnv(), ObservationBuilder(), [ROOM, CORRIDOR])


def test_same_seed_repeats_the_episode_in_train_env():
    episodes = []
    for _ in range(2):
        env = real_model_env()
        observations = [env.reset(seed=7)[0]]
        observations += [env.step(np.array([0.5, -0.25], dtype=np.float32))[0] for _ in range(STEPS)]
        env.close()
        episodes.append(observations)
    for first, second in zip(*episodes, strict=True):
        for key in first:
            assert np.array_equal(first[key], second[key])


def test_stable_baselines3_accepts_the_environment():
    env = real_model_env()
    check_env(env, warn=False)  # raises when reset() or step() break the Gymnasium API or the spaces
    env.close()
