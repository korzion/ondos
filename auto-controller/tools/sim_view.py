"""Sim view: the AI Controller and the PID Controller play the same episode of TrainEnv, side by side, for the Dec 4
demo (D.9 step 5: "the AI and the PID Controller on the demo maze").

Both play one D-T2 case: the demo maze and a seed, so the same start, physics, noise and camera timing. The episodes
are played first (TrainEnv runs faster than real time) and then shown at their own speed: the maze, the ball and its
trail, the route points the controller is given, and the target tilt it sends as an arrow (D4: a positive tilt_x
rolls the ball to +x, a positive tilt_y to +y). Under each maze: the time, the wall hits and, at the end, whether the
ball reached the exit.

From the repository root, with the venv active (needs the AI packages of auto-controller/ai/requirements.txt and
opencv-python, as Vision does); no broker:

    python auto-controller/tools/sim_view.py [--seed 1000] [--model MODEL_VERSION] [--speed 1.0]

Keys: n the next seed, r play again, q or Esc quit. The seed of a case is first_seed + its number in D-T2.

ASSUMPTION: a demo tool, not one of the parts in D.5. It plays the episodes the way the Evaluator does (ModelEnv,
pid_action, the PID settings of fixtures/D-T2/params.json), so what it shows is what D-T2 measures.
"""
from __future__ import annotations

import argparse
import json
import sys
import time
from dataclasses import dataclass
from pathlib import Path

import cv2
import numpy as np

MODULE_DIR = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(MODULE_DIR.parent))  # repo root, for `import shared`
sys.path.insert(0, str(MODULE_DIR))  # for `import ai` and `pid_controller`
sys.path.insert(0, str(Path(__file__).resolve().parent))  # for command_view

import command_view as view  # noqa: E402
from ai._model_env import ModelEnv, pid_action  # noqa: E402
from ai.ai_controller import AIController  # noqa: E402
from ai.common.action_scaling import FULL_TILT_SCALE_PCT, to_target_tilt_deg  # noqa: E402
from ai.common.observation_builder import ObservationBuilder  # noqa: E402
from ai.train_env import TrainEnv  # noqa: E402
from ai.train_env_config import load_train_env_config  # noqa: E402
from pid_controller import PIDController  # noqa: E402
from shared.mazes import MazeGrid  # noqa: E402

D_T2_PARAMS = MODULE_DIR / "fixtures" / "D-T2" / "params.json"
WINDOW_TITLE = "Ondos Auto Controller - TrainEnv: AI and PID"
FRAME_WAIT_MS = 15
QUIT_KEYS, NEXT_KEY, AGAIN_KEY = (ord("q"), 27), ord("n"), ord("r")
TRAIL_EVERY_FRAMES = 2  # every second ball position is drawn as the trail
PANEL_COLOURS = {"AI": (80, 230, 80), "PID": (255, 160, 60)}  # the arrow colours of command_view


@dataclass(frozen=True)
class Frame:
    """One camera frame of an episode: where the ball was, what the controller was given and what it sent."""
    time_s: float
    x_mm: float
    y_mm: float
    target_points_mm: tuple
    tilt_x_deg: float
    tilt_y_deg: float
    wall_hits: int  # since the start


@dataclass(frozen=True)
class Episode:
    name: str  # AI or PID
    detail: str  # model version or the PID gains
    frames: tuple[Frame, ...]
    reached_exit: bool
    max_tilt_deg: float


def play_episode(name: str, detail: str, controller, maze: MazeGrid, seed: int, config) -> Episode:
    """One episode from its reset to its end, as the Evaluator plays it (ai/evaluator.py, _play)."""
    builder = controller.observation_builder if isinstance(controller, AIController) else ObservationBuilder()
    env = ModelEnv(TrainEnv(config), builder, [maze])
    try:
        observation, info = env.reset(seed=seed)
        max_tilt_deg, frame_period_s = info["env_params"]["max_tilt_deg"], info["env_params"]["step_dt_s"]
        frames: list[Frame] = []
        frame_count = wall_hits = 0
        terminated = truncated = False
        while not (terminated or truncated):
            if isinstance(controller, PIDController):
                action = pid_action(controller, info, frame_period_s, max_tilt_deg)
            else:
                action = controller.act(observation)
            tilt_deg = to_target_tilt_deg(action, max_tilt_deg, FULL_TILT_SCALE_PCT)
            ball = info["ball"]
            frames.append(Frame(frame_count * frame_period_s, ball["x_mm"], ball["y_mm"],
                                tuple(map(tuple, info["target_points_mm"])), *tilt_deg, wall_hits))
            observation, _, terminated, truncated, info = env.step(action)
            frame_count += info["frames"]
            wall_hits += len(info["wall_hits"])
        ball = info["ball"]
        frames.append(Frame(frame_count * frame_period_s, ball["x_mm"], ball["y_mm"], (), 0.0, 0.0, wall_hits))
        return Episode(name, detail, tuple(frames), terminated, max_tilt_deg)
    finally:
        env.close()


def frame_at(episode: Episode, time_s: float) -> tuple[int, Frame]:
    """The index and the last frame of the episode at time_s (the last frame once the episode is over)."""
    times = [frame.time_s for frame in episode.frames]
    index = max(0, int(np.searchsorted(times, time_s, side="right")) - 1)
    return index, episode.frames[index]


def render_panel(episode: Episode, maze: MazeGrid, time_s: float) -> np.ndarray:
    """One episode at time_s, laid out like the command view: header, maze, a line of results."""
    height = view.HEADER_PX + view.MAZE_PX + 3 * view.MARGIN_PX + 40
    image = np.full((height, view.MAZE_PX + 2 * view.MARGIN_PX, 3), view.DARK, dtype=np.uint8)
    colour = PANEL_COLOURS[episode.name]
    view.draw_text(image, episode.name, (view.MARGIN_PX, 35), colour, 1.0)
    view.draw_text(image, episode.detail, (view.MARGIN_PX + 90, 32), view.GREY, 0.55)
    to_px = view.BoardToPixels(maze)
    view.draw_maze(image, maze, to_px)
    index, frame = frame_at(episode, time_s)
    for past in episode.frames[:index:TRAIL_EVERY_FRAMES]:
        cv2.circle(image, to_px.point(past.x_mm, past.y_mm), 2, view.GREY, -1)
    centre = to_px.point(frame.x_mm, frame.y_mm)
    points = [centre] + [to_px.point(*point) for point in frame.target_points_mm]
    if len(points) > 1:
        cv2.polylines(image, [np.array(points, dtype=np.int32)], False, view.ROUTE_COLOUR, 2)
        for point in points[1:]:
            cv2.circle(image, point, 5, view.ROUTE_COLOUR, -1)
    radius = max(view.MIN_BALL_RADIUS_PX, round(maze.ball_diameter_mm / 2 * to_px.px_per_mm))
    cv2.circle(image, centre, radius, view.BALL_COLOUR, -1)
    start, tip = view.arrow_px(centre, radius, frame.tilt_x_deg, frame.tilt_y_deg, episode.max_tilt_deg)
    if start != tip:
        cv2.arrowedLine(image, start, tip, colour, 3, tipLength=0.3)
    is_over = index == len(episode.frames) - 1
    view.draw_text(image, _result_line(episode, frame, is_over), (view.MARGIN_PX, height - 25),
                   view.EXIT_COLOUR if is_over and episode.reached_exit else view.WHITE, 0.6)
    return image


def _result_line(episode: Episode, frame: Frame, is_over: bool) -> str:
    tilt = f"tilt x {frame.tilt_x_deg:+.1f} y {frame.tilt_y_deg:+.1f} deg (limit {episode.max_tilt_deg})"
    line = f"{frame.time_s:5.1f} s | wall hits {frame.wall_hits}"
    if not is_over:
        return f"{line} | {tilt}"
    return f"{line} | " + ("REACHED THE EXIT" if episode.reached_exit else "did not reach the exit (time limit)")


def render(episodes: list[Episode], maze: MazeGrid, seed: int, time_s: float) -> np.ndarray:
    panels = np.hstack([render_panel(episode, maze, time_s) for episode in episodes])
    view.draw_text(panels, f"TrainEnv | maze {maze.maze_id} | seed {seed} | same start and physics for both | "
                           "n next seed, r again, q quit", (view.MARGIN_PX, 65), view.GREY, 0.5)
    return panels


def load_controllers(model_version: str | None, max_tilt_deg: float) -> list[tuple[str, str, object]]:
    """The AI Controller with the model and the PID Controller with the settings of D-T2."""
    ai = AIController()
    ai.load(model_version)
    pid_settings = json.loads(D_T2_PARAMS.read_text(encoding="utf-8"))["pid_settings"]
    gains = ", ".join(f"{name.split('_')[1]} {value}" for name, value in pid_settings.items())
    return [("AI", f"model {ai.model_version}", ai), ("PID", gains, PIDController(pid_settings, max_tilt_deg))]


def play_seed(controllers, maze: MazeGrid, seed: int, config) -> list[Episode]:
    print(f"playing seed {seed} ...", flush=True)
    episodes = [play_episode(name, detail, controller, maze, seed, config) for name, detail, controller in controllers]
    for episode in episodes:
        result = "reached the exit" if episode.reached_exit else "did not reach the exit"
        print(f"  {episode.name}: {result} after {episode.frames[-1].time_s:.1f} s, "
              f"{episode.frames[-1].wall_hits} wall hits", flush=True)
    return episodes


def parse_args(argv: list[str] | None) -> argparse.Namespace:
    params = json.loads(D_T2_PARAMS.read_text(encoding="utf-8"))
    parser = argparse.ArgumentParser(description="The AI and the PID Controller on the same TrainEnv episode.")
    parser.add_argument("--seed", type=int, default=params["first_seed"], help="seed of the episode (D-T2 cases "
                        f"start at {params['first_seed']})")
    parser.add_argument("--model", default=params["model_version"], help="model version; default the newest")
    parser.add_argument("--maze", type=Path, default=MODULE_DIR.parent / params["maze_file"], help="maze file")
    parser.add_argument("--speed", type=float, default=1.0, help="playback speed, 1.0 is real time")
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    config = load_train_env_config()
    maze = MazeGrid.load(str(args.maze))
    controllers = load_controllers(args.model, config.max_tilt_deg)
    seed = args.seed
    episodes = play_seed(controllers, maze, seed, config)
    cv2.namedWindow(WINDOW_TITLE, cv2.WINDOW_NORMAL | cv2.WINDOW_KEEPRATIO)  # can be made smaller on a small screen
    started_s = time.monotonic()
    try:
        while True:
            time_s = (time.monotonic() - started_s) * args.speed
            cv2.imshow(WINDOW_TITLE, render(episodes, maze, seed, time_s))
            key = cv2.waitKey(FRAME_WAIT_MS) & 0xFF
            if key in QUIT_KEYS or cv2.getWindowProperty(WINDOW_TITLE, cv2.WND_PROP_VISIBLE) < 1:
                break
            if key == NEXT_KEY:
                seed += 1
                episodes = play_seed(controllers, maze, seed, config)
            if key in (NEXT_KEY, AGAIN_KEY):
                started_s = time.monotonic()
    except KeyboardInterrupt:
        pass
    finally:
        cv2.destroyAllWindows()
    return 0


if __name__ == "__main__":
    sys.exit(main())
