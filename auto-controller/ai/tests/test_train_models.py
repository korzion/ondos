import dataclasses
import datetime
import json
import multiprocessing
from pathlib import Path
from types import SimpleNamespace

import pytest

import ai.train_models as train_models_module
from ai._model_saving import save_evaluation
from ai._pid_demonstrations import collect_pid_demonstrations
from ai.ai_controller import AIController
from ai.common.observation_scales import ObservationScales
from ai.evaluator import Evaluator
from ai.model_metadata import load_model_metadata
from ai.model_versions import metadata_file
from ai.ppo_trainer import DEFAULT_ENV_COUNT, STEPS_PER_ENV, PPOTrainer
from ai.randomised_parameter import RandomisedParameter
from ai.tests.model_helpers import save_model
from ai.tests.test_train_env import CORRIDOR, ROOM
from ai.train_env import TrainEnv
from ai.train_env_config import load_train_env_config
from ai.train_models import (CURVE_TABLE_ROWS, DEMONSTRATION_SEED, EVALUATION_FIRST_SEED, PID_SETTINGS, PPO_SEED,
                             curve_table, load_mazes, main, saved_curve_table, train_models)
from pid_controller import PIDController
from shared.mazes import MazeGrid

MAZES_DIR = Path(__file__).resolve().parents[3] / "shared" / "mazes"
FIXTURES_DIR = Path(__file__).resolve().parents[2] / "fixtures"
ENV_COUNT = 2
DEMO_EPISODES = 4
EVALUATION_RUNS = 3
COMPARISON_RUNS = 2
SHORT_TIME_LIMIT_S = 4.0  # the PID reaches the exit of the test mazes in about 2 s, the untrained models do not
# With these values (config/train_env.json before #442) the PID misses the exit in one demonstration.
CONFIG = dataclasses.replace(load_train_env_config(), time_limit_s=SHORT_TIME_LIMIT_S, max_tilt_deg=4.0,
                             latency_ms=RandomisedParameter(nominal=100.0, random_min=70.0, random_max=130.0),
                             noise_std_mm=RandomisedParameter(nominal=1.0, random_min=0.5, random_max=2.0))
D_R1_SCENARIOS = [(ROOM, EVALUATION_FIRST_SEED), (CORRIDOR, EVALUATION_FIRST_SEED + 1),
                  (ROOM, EVALUATION_FIRST_SEED + 2)]
D_R2_SCENARIOS = D_R1_SCENARIOS[:COMPARISON_RUNS]  # the first cases of D-R1
MAZE_IDS = ["test-open", "test-open"]  # ROOM and CORRIDOR have the same maze_id
SAVED_MODEL = "bc-20261101-1"
TRAINING = {"method": "bc", "rows": 7}
EVALUATION = {"scenarios": {"runs": 2}, "ai": {"success_rate": 0.5}, "pid": {"success_rate": 1.0}}
OTHER_EVALUATION = {"scenarios": {"runs": 3}, "ai": {"success_rate": 1.0}, "pid": {"success_rate": 0.0}}


def set_training(models_dir: Path, model_version: str, training: dict) -> None:
    """Give a model saved by the test helper the training data of a trained one."""
    path = metadata_file(models_dir, model_version)
    path.write_text(json.dumps({**json.loads(path.read_text(encoding="utf-8")), "training": training}),
                    encoding="utf-8")


def test_save_evaluation_replaces_only_the_evaluation_of_a_saved_model(tmp_path):
    scales = ObservationScales(velocity_mm_s=250.0)
    save_model(tmp_path, SAVED_MODEL, scales=scales)
    set_training(tmp_path, SAVED_MODEL, TRAINING)
    path = metadata_file(tmp_path, SAVED_MODEL)
    save_evaluation(tmp_path, SAVED_MODEL, EVALUATION)
    metadata = load_model_metadata(path, SAVED_MODEL)
    assert metadata.evaluation == EVALUATION
    assert (metadata.training, metadata.observation_scales, metadata.policy) == (TRAINING, scales, "imitation")
    controller = AIController(tmp_path)
    controller.load(SAVED_MODEL)  # the model is still usable
    assert controller.model_version == SAVED_MODEL
    save_evaluation(tmp_path, SAVED_MODEL, OTHER_EVALUATION)
    assert load_model_metadata(path, SAVED_MODEL).evaluation == OTHER_EVALUATION


def test_pid_settings_are_the_defaults_of_the_auto_controller_app():
    from auto_controller_app import DEFAULT_PID_SETTINGS  # not imported by the script: it pulls in the bus
    assert PID_SETTINGS == DEFAULT_PID_SETTINGS


def test_evaluation_seeds_are_above_every_seed_that_training_gives_to_an_environment():
    """The demonstrations seed their environment once, and PPO seeds its environments with PPO_SEED and the
    numbers after it; the evaluation cases must not be among them."""
    assert EVALUATION_FIRST_SEED > max(DEMONSTRATION_SEED, PPO_SEED + DEFAULT_ENV_COUNT - 1)


def test_mazes_are_all_the_files_of_shared_mazes_sorted_by_name():
    maze_ids = [maze.maze_id for maze in load_mazes()]
    assert maze_ids == sorted(path.stem for path in MAZES_DIR.glob("*.json"))
    assert "demo" in maze_ids


def fixture_params(test_id: str) -> dict:
    return json.loads((FIXTURES_DIR / test_id / "params.json").read_text(encoding="utf-8"))


def assert_fixture_plays_the_demo_maze_of_the_evaluation(params: dict) -> None:
    [demo] = [maze for maze in load_mazes() if maze.maze_id == "demo"]
    assert MazeGrid.load(str(MAZES_DIR.parents[1] / params["maze_file"])) == demo
    assert params["model_version"] is None  # the newest model, the one the script has just evaluated
    assert params["first_seed"] == EVALUATION_FIRST_SEED


def test_d_t1_fixture_has_the_runs_that_the_training_script_evaluates_on_the_demo_maze():
    params = fixture_params("D-T1")
    assert_fixture_plays_the_demo_maze_of_the_evaluation(params)
    assert params["runs"] == train_models_module.EVALUATION_RUNS


def test_d_t2_fixture_has_the_cases_and_the_pid_settings_that_the_training_script_evaluates():
    params = fixture_params("D-T2")
    assert_fixture_plays_the_demo_maze_of_the_evaluation(params)
    assert params["cases"] == train_models_module.COMPARISON_RUNS
    assert params["pid_settings"] == PID_SETTINGS


def curve_point(steps: int, mean_reward, mean_episode_steps, exit_rate) -> dict:
    return {"steps": steps, "mean_reward": mean_reward, "mean_episode_steps": mean_episode_steps,
            "exit_rate": exit_rate}


def test_curve_table_has_a_header_and_one_aligned_row_per_point_with_a_dash_for_a_missing_value():
    curve = [curve_point(16384, -1.5, 120.0, 0.0), curve_point(32768, 0.25, 98.5, 0.5),
             curve_point(49152, None, None, None)]
    assert curve_table(curve) == "\n".join([
        "     steps   mean_reward  mean_episode_steps  exit_rate",
        "     16384        -1.500               120.0      0.000",
        "     32768         0.250                98.5      0.500",
        "     49152             -                   -          -",
    ])


def test_curve_table_of_a_long_curve_shows_equally_spaced_points_with_the_first_and_the_last():
    curve = [curve_point(1000 * (number + 1), 0.0, 1.0, 0.0) for number in range(50)]
    lines = curve_table(curve).splitlines()
    assert len(lines) == 1 + CURVE_TABLE_ROWS
    shown_steps = [int(line.split()[0]) for line in lines[1:]]
    assert shown_steps == [1000, 4000, 6000, 9000, 11000, 14000, 16000, 19000, 22000, 24000,
                           27000, 29000, 32000, 35000, 37000, 40000, 42000, 45000, 47000, 50000]


def test_curve_table_shows_every_point_of_a_curve_up_to_the_row_limit_and_no_more_rows_than_it():
    as_long_as_the_limit = [curve_point(number, 0.0, 1.0, 0.0) for number in range(CURVE_TABLE_ROWS)]
    one_point_longer = [*as_long_as_the_limit, curve_point(CURVE_TABLE_ROWS, 0.0, 1.0, 0.0)]
    assert len(curve_table(as_long_as_the_limit).splitlines()) == 1 + CURVE_TABLE_ROWS
    assert len(curve_table(one_point_longer).splitlines()) == 1 + CURVE_TABLE_ROWS


def test_curve_table_of_a_curve_without_points_is_refused():
    with pytest.raises(ValueError):
        curve_table([])


OLDER_CURVE = [curve_point(2048, -3.0, 61.0, 0.0)]
NEWER_CURVE = [curve_point(2048, -2.0, 40.0, 0.25), curve_point(4096, -1.0, 30.0, 0.5)]
OLDER_PPO, NEWER_PPO = "ppo-20261101-2", "ppo-20261102-1"
UNSAVED_PPO = "ppo-20261103-1"
ARGUMENT_ERROR_EXIT_CODE = 2  # argparse ends with this code after an argument it cannot use


def models_with_curves(models_dir: Path) -> None:
    """A bc model without a curve and two ppo models, the newer one last."""
    save_model(models_dir, SAVED_MODEL)
    for model_version, curve in ((OLDER_PPO, OLDER_CURVE), (NEWER_PPO, NEWER_CURVE)):
        save_model(models_dir, model_version)
        set_training(models_dir, model_version, {"method": "ppo", "curve": curve})


def test_saved_curve_table_is_the_table_of_the_curve_of_the_given_model(tmp_path):
    models_with_curves(tmp_path)
    assert saved_curve_table(tmp_path, OLDER_PPO) == curve_table(OLDER_CURVE)


def test_saved_curve_table_without_a_model_version_is_the_one_of_the_newest_model(tmp_path):
    models_with_curves(tmp_path)
    assert saved_curve_table(tmp_path) == curve_table(NEWER_CURVE)
    assert saved_curve_table(tmp_path) != curve_table(OLDER_CURVE)


def test_saved_curve_table_of_a_model_without_a_curve_is_refused(tmp_path):
    models_with_curves(tmp_path)
    with pytest.raises(ValueError, match="curve"):
        saved_curve_table(tmp_path, SAVED_MODEL)


def test_saved_curve_table_without_any_model_is_refused(tmp_path):
    with pytest.raises(ValueError, match="no model"):
        saved_curve_table(tmp_path)


def test_main_prints_the_curve_of_the_newest_model_or_of_the_given_one_and_does_not_train(
        tmp_path, monkeypatch, capsys):
    models_with_curves(tmp_path)
    monkeypatch.setattr("ai.train_models.DEFAULT_MODELS_DIR", tmp_path)
    monkeypatch.setattr("ai.train_models.train_models", lambda *args, **options: pytest.fail("trained"))
    main(["--curve"])
    assert capsys.readouterr().out == curve_table(NEWER_CURVE) + "\n"
    main(["--curve", OLDER_PPO])
    assert capsys.readouterr().out == curve_table(OLDER_CURVE) + "\n"


@pytest.mark.parametrize("has_models, arguments, message", [
    (False, ["--curve"], "no model"),
    (True, ["--curve", SAVED_MODEL], "no learning curve"),
    (True, ["--curve", UNSAVED_PPO], "not found"),
])
def test_main_ends_with_an_error_message_when_it_cannot_show_the_curve(
        has_models, arguments, message, tmp_path, monkeypatch, capsys):
    if has_models:
        models_with_curves(tmp_path)
    monkeypatch.setattr("ai.train_models.DEFAULT_MODELS_DIR", tmp_path)
    monkeypatch.setattr("ai.train_models.train_models", lambda *args, **options: pytest.fail("trained"))
    with pytest.raises(SystemExit) as exit_info:
        main(arguments)
    assert exit_info.value.code == ARGUMENT_ERROR_EXIT_CODE
    printed = capsys.readouterr()
    assert printed.out == ""
    assert "error: " in printed.err and message in printed.err


def test_main_without_arguments_trains_once_with_all_the_mazes(monkeypatch):
    calls = []
    monkeypatch.setattr("ai.train_models.train_models", lambda mazes, **options: calls.append((list(mazes), options)))
    main([])
    [(mazes, options)] = calls
    assert [maze.maze_id for maze in mazes] == [maze.maze_id for maze in load_mazes()]
    assert options == {}


class RecordingTrainEnv(TrainEnv):
    """A TrainEnv that remembers its configuration and if it was closed."""

    created = []

    def __init__(self, config) -> None:
        super().__init__(config)
        self.is_closed = False
        RecordingTrainEnv.created.append(self)

    def close(self) -> None:
        self.is_closed = True
        super().close()


class TrainingWithoutWarmup(PPOTrainer):
    """The policy of the default warm-up is kept as it is, so one rollout would not change what the model does."""

    def __init__(self, *args, **options) -> None:
        super().__init__(*args, warmup_steps=0, **options)


@pytest.fixture(scope="module")
def training(tmp_path_factory):
    """One short run of the whole script: 4 demonstration episodes, one PPO rollout, 3 evaluation runs and
    2 comparison cases."""
    models_dir = tmp_path_factory.mktemp("models")
    RecordingTrainEnv.created = []
    collected = []

    def recording_collect(env, pid_settings, episodes, seed):
        result = collect_pid_demonstrations(env, pid_settings, episodes, seed)
        collected.append(SimpleNamespace(pid_settings=pid_settings, episodes=episodes, seed=seed,
                                         kept_episodes=result[2]))
        return result

    today = datetime.date.today()
    with pytest.MonkeyPatch.context() as patch:
        patch.setattr("ai.train_models.TrainEnv", RecordingTrainEnv)
        patch.setattr("ai.train_models.collect_pid_demonstrations", recording_collect)
        patch.setattr("ai.train_models.PPOTrainer", TrainingWithoutWarmup)
        versions = train_models([ROOM, CORRIDOR], models_dir, config=CONFIG, demo_episodes=DEMO_EPISODES,
                                ppo_steps=1, env_count=ENV_COUNT, evaluation_runs=EVALUATION_RUNS,
                                comparison_runs=COMPARISON_RUNS)
    return SimpleNamespace(models_dir=models_dir, versions=versions, today=today,
                           demonstration_envs=list(RecordingTrainEnv.created), collected=collected)


def metadata_of(training, model_version: str):
    return load_model_metadata(metadata_file(training.models_dir, model_version), model_version)


def test_training_saves_a_bc_model_and_then_a_ppo_model(training):
    assert training.versions == (f"bc-{training.today:%Y%m%d}-1", f"ppo-{training.today:%Y%m%d}-2")
    assert multiprocessing.active_children() == []  # the environment processes are closed


def test_bc_model_says_where_its_rows_come_from(training):
    bc_version, _ = training.versions
    [demonstrations] = training.collected  # collected once
    assert (demonstrations.pid_settings, demonstrations.episodes, demonstrations.seed) == (
        PID_SETTINGS, DEMO_EPISODES, DEMONSTRATION_SEED)
    assert 0 < demonstrations.kept_episodes < DEMO_EPISODES  # so that the kept and the played episodes differ
    assert metadata_of(training, bc_version).training["source"] == {
        "kind": "pid_demonstrations", "episodes": DEMO_EPISODES, "kept_episodes": demonstrations.kept_episodes,
        "seed": DEMONSTRATION_SEED, "mazes": MAZE_IDS, "pid_settings": PID_SETTINGS,
        "train_env": {**CONFIG.to_dict(), "frame_drop_chance": 0.0}}


def test_demonstrations_are_collected_without_frame_drops_and_their_environment_is_closed(training):
    assert CONFIG.frame_drop_chance > 0.0  # so that the next line sees a difference
    assert [env.config for env in training.demonstration_envs] == [dataclasses.replace(CONFIG, frame_drop_chance=0.0)]
    assert all(env.is_closed for env in training.demonstration_envs)


def test_ppo_model_starts_from_the_bc_model_and_trains_with_frame_drops(training):
    bc_version, ppo_version = training.versions
    trained = metadata_of(training, ppo_version).training
    assert trained["start_model_version"] == bc_version
    assert trained["mazes"] == MAZE_IDS
    assert trained["train_env"] == CONFIG.to_dict()
    assert trained["steps"] == STEPS_PER_ENV * ENV_COUNT
    assert trained["seed"] == 0
    assert trained["env_count"] == ENV_COUNT


def test_both_models_have_the_evaluation_of_the_same_scenarios_and_settings(training):
    for model_version in training.versions:
        evaluation = metadata_of(training, model_version).evaluation
        assert set(evaluation) == {"train_env", "pid_settings", "d_r1", "d_r2"}
        assert evaluation["train_env"] == CONFIG.to_dict()
        assert evaluation["pid_settings"] == PID_SETTINGS
        assert set(evaluation["d_r1"]) == {"scenarios", "ai"}  # D-R1 is about the AI alone
        assert evaluation["d_r1"]["scenarios"] == {"mazes": MAZE_IDS, "first_seed": EVALUATION_FIRST_SEED,
                                                   "runs": EVALUATION_RUNS}
        assert set(evaluation["d_r2"]) == {"scenarios", "ai", "pid"}
        assert evaluation["d_r2"]["scenarios"] == {"mazes": MAZE_IDS, "first_seed": EVALUATION_FIRST_SEED,
                                                   "runs": COMPARISON_RUNS}


def report_of(controller, scenarios) -> dict:
    evaluator = Evaluator(CONFIG)
    return evaluator.report(evaluator.run(controller, scenarios))


def test_each_model_has_the_reports_of_its_own_play_and_both_have_the_report_of_the_pid(training):
    pid_report = report_of(PIDController(PID_SETTINGS, CONFIG.max_tilt_deg), D_R2_SCENARIOS)
    assert pid_report["reached_exit"] == COMPARISON_RUNS  # the PID reaches the exit in both cases
    d_r1_reports = []
    for model_version in training.versions:
        controller = AIController(training.models_dir)
        controller.load(model_version)
        evaluation = metadata_of(training, model_version).evaluation
        assert evaluation["d_r1"]["ai"] == report_of(controller, D_R1_SCENARIOS)
        assert evaluation["d_r2"]["ai"] == report_of(controller, D_R2_SCENARIOS)  # the same cases as the PID
        assert evaluation["d_r2"]["pid"] == pid_report
        d_r1_reports.append(evaluation["d_r1"]["ai"])
    assert d_r1_reports[0] != d_r1_reports[1]  # the two models play differently, so a swap of the reports would show
