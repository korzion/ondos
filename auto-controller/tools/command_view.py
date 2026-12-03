"""Command view: a window that draws what the Auto Controller sees and answers, for the Dec 4 demo (D.9).

The maze (vision/maze), the ball (vision/ball) and the route that Vision gives for it (plan/route) are drawn from
above, with the answer of the Auto Controller on top: an arrow from the ball in the direction of the target tilt
(ai/target_tilt or control/target_tilt; D4: a positive tilt_x rolls the ball to +x, a positive tilt_y to +y), and the
point the controller aims at (ai/status target_points_mm). A ball sample that gets no command is marked with a red
cross and the reason from ai/status. A short log under the maze lists the outcomes:

    seq 102  answered on control/target_tilt | x -0.10 y +1.40 deg
    seq 105  NO COMMAND | e_stop

The window only listens: it publishes nothing, not even sys/online, so it never stands in for a program (that is
why it uses paho directly instead of shared.bus.Bus). Replayed messages (writer "replay") are not for the Auto
Controller: a replayed ball sample is drawn as not answered, the rest is ignored.

From the repository root, with the venv active and the broker running (needs opencv-python, as Vision does):

    python auto-controller/tools/command_view.py [--host HOST] [--port PORT] [--cases DIR | --no-cases]

Then play a sequence, for example the input of D-T4: python auto-controller/run_test.py D-T4. Close with q or Esc;
c clears the table, and it is cleared by itself when the first case of the input comes again (a second run).
Next to the maze a table lists the cases of the D-T4 input (d_t4_cases.py): what each case tries, what expected.json
expects, what came, OK or FAIL. --cases names another input folder (the one given to run_test.py D-T4 --input).

ASSUMPTION: a demo tool, not one of the parts in D.5; D.9 says "mosquitto_sub shows the answers".
"""
from __future__ import annotations

import argparse
import json
import queue
import sys
import time
from collections import deque
from dataclasses import dataclass, field
from pathlib import Path

import cv2
import numpy as np

REPO_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO_ROOT))  # so `import shared` works when started from any folder

import paho.mqtt.client as mqtt  # noqa: E402

from shared import topics as T  # noqa: E402
from shared.interfaces import ValidationError, validate  # noqa: E402
from shared.mazes import MazeGrid  # noqa: E402
from shared.mazes.maze_grid import WALL_E, WALL_N, WALL_S, WALL_W  # noqa: E402

sys.path.insert(0, str(Path(__file__).resolve().parent))
from d_t4_cases import CASE_POST_WINDOW_S, CASE_PRE_WINDOW_S, Case, got_text, is_ok, load_cases  # noqa: E402

D_T4_FOLDER = REPO_ROOT / "auto-controller" / "fixtures" / "D-T4"

PLATFORM_SPEC = T.variables_spec("platform")
ONLINE = T.sys_online("auto_controller")
COMMAND_TOPICS = (T.AI_TARGET_TILT, T.CONTROL_TARGET_TILT)
MAX_TILT_NAME = "max_tilt_deg"  # name from shared/interfaces/variables.json
REPLAY_WRITER = "replay"
REPLAYED_REASON = "replayed sample (D ignores replay)"

# When a ball sample counts as answered or not, and which ai/status is its reason: the timing that the command
# narrator (#249) measured on D-T4. The Auto Controller decides when the sample and its route are both there.
STATUS_DELAY_S = 0.05  # the latest ai/status this long after the decision is the reason
STATUS_PERIOD_S = 0.1  # ai/status comes at 10 Hz: a sample without a route is reported on within this time
ANSWER_WAIT_S = 0.3  # no command this long after the decision: not answered
ROUTE_WAIT_S = 0.5  # a sample without a route waits this long for it
STATUS_EVENTS = 100  # ai/status messages kept for the rule of D-T4: 10 s at 10 Hz
TRAIL_LENGTH = 60  # ball positions drawn as the trail
LOG_LENGTH = 8  # lines in the log under the maze

# Drawing (pixels, BGR colours).
MAZE_PX = 640
MARGIN_PX = 30
HEADER_PX = 85
LOG_LINE_PX = 22
ARROW_FULL_TILT_PX = 160  # arrow length at max_tilt_deg
MIN_ARROW_PX = 25  # a small tilt still gets an arrow that can be seen
DEFAULT_LIMIT_DEG = 10.0  # until platform/variables_spec gives max_tilt_deg
MIN_BALL_RADIUS_PX = 7
MAX_BALL_RADIUS_PX = 18  # in a small maze (the 2 x 2 of D-T4) the ball at scale would hide the arrow
FONT = cv2.FONT_HERSHEY_SIMPLEX
WHITE, GREY, DARK = (255, 255, 255), (130, 130, 130), (40, 40, 40)
WALL_COLOUR, EXIT_COLOUR, BALL_COLOUR = (230, 230, 230), (80, 200, 80), (0, 140, 255)
ROUTE_COLOUR, AIM_COLOUR, NO_COMMAND_COLOUR = (230, 200, 60), (0, 230, 255), (60, 60, 240)
CURRENT_ROW = (70, 60, 40)  # the background of the case that is played now
CASES_WIDTH_PX = 760
CASES_TOP_PX = 85
CASE_ROW_PX = 31
ARROW_COLOURS = {T.AI_TARGET_TILT: (80, 230, 80), T.CONTROL_TARGET_TILT: (255, 160, 60)}


@dataclass
class Sample:
    """One ball sample and what became of it."""
    seq: int
    x_mm: float
    y_mm: float
    is_visible: bool
    ball_at_s: float
    decided_at_s: float | None = None  # when the sample and its route were both there
    reason: str | None = None  # why there is no command
    command_topic: str | None = None
    tilt_x_deg: float = 0.0
    tilt_y_deg: float = 0.0
    statuses_seen: tuple[str, ...] = ()  # every ai/status around the decision, by the rule of D-T4 (d_t4_cases)

    def anchor_s(self) -> float:
        """The moment D-T4 judges a case from: the later of the ball sample and its route."""
        return self.ball_at_s if self.decided_at_s is None else self.decided_at_s

    def is_done(self, now_s: float) -> bool:
        if self.command_topic is not None:
            return True
        start_s, wait_s = (self.ball_at_s, ROUTE_WAIT_S) if self.decided_at_s is None else (self.decided_at_s,
                                                                                             ANSWER_WAIT_S)
        return now_s >= start_s + wait_s


@dataclass
class ViewState:
    """What the window shows, built from the bus messages. Knows nothing of MQTT or drawing, so it is tested alone."""
    maze: MazeGrid | None = None
    route_points_mm: list[list[float]] = field(default_factory=list)
    route_status: str | None = None
    route_maze_id: str | None = None
    aim_points_mm: list[list[float]] = field(default_factory=list)
    status: str | None = None
    controller: str | None = None
    model_version: str | None = None
    game_text: str = "game/state -"
    limit_deg: float | None = None
    is_online: bool | None = None
    current: Sample | None = None  # the latest ball sample
    shown: Sample | None = None  # the latest sample whose outcome is known: its arrow or cross is drawn
    trail: deque = field(default_factory=lambda: deque(maxlen=TRAIL_LENGTH))
    log: deque = field(default_factory=lambda: deque(maxlen=LOG_LENGTH))
    outcomes: dict = field(default_factory=dict)  # ball seq -> its closed Sample (the latest one)
    answered_count: int = 0
    not_answered_count: int = 0
    first_seq: int | None = None  # the ball seq that starts the input: when it comes again, a new run starts
    _status_events: deque = field(default_factory=lambda: deque(maxlen=STATUS_EVENTS))  # (time, ai/status)
    _pending: dict = field(default_factory=dict)  # seq -> Sample still waiting for its outcome
    _early_routes: set = field(default_factory=set)  # ball seqs whose route came before the ball

    def message(self, topic: str, payload: bytes, now_s: float) -> None:
        self.tick(now_s)  # before this message can change the status
        try:
            msg = json.loads(payload)
            validate(topic, msg)
        except (ValueError, ValidationError) as error:
            self.log.append(f"!! bad {topic}: {str(error).splitlines()[0]}"[:90])
            return
        if topic == ONLINE:
            self.is_online = msg
            return
        if topic == T.VISION_BALL and msg["seq"] == self.first_seq and self.outcomes:
            self.clear_results()  # the input is played again (demo step 4): the table starts empty
        if msg["writer"] == REPLAY_WRITER:
            if topic == T.VISION_BALL:
                self._add_sample(msg, now_s, decided_at_s=now_s, reason=REPLAYED_REASON)
            return
        handler = {T.VISION_MAZE: self._on_maze, T.VISION_BALL: self._on_ball, T.PLAN_ROUTE: self._on_route,
                   T.AI_STATUS: self._on_status, T.GAME_STATE: self._on_game_state,
                   PLATFORM_SPEC: self._on_platform_spec}.get(topic, self._on_command)
        handler(topic, msg, now_s)

    def tick(self, now_s: float) -> None:
        """Gives waiting samples their reason and closes the samples whose outcome is known by now."""
        for sample in self._pending.values():
            if sample.reason is None and now_s >= _reason_known_at_s(sample):
                sample.reason = f"ai/status {self.status}" if self.status else "no ai/status yet"
        for seq in [seq for seq, sample in self._pending.items() if sample.is_done(now_s)]:
            self._close(self._pending.pop(seq))

    def clear_results(self) -> None:
        """Forgets the outcomes of the samples, for a new run of the input (also the c key)."""
        self.outcomes, self._pending = {}, {}
        self.answered_count = self.not_answered_count = 0
        self.shown = self.current = None
        self.trail.clear()
        self.log.clear()

    def _close(self, sample: Sample) -> None:
        anchor_s = sample.anchor_s()
        sample.statuses_seen = tuple(status for at_s, status in self._status_events
                                     if anchor_s - CASE_PRE_WINDOW_S <= at_s <= anchor_s + CASE_POST_WINDOW_S)
        self.shown = sample
        self.outcomes[sample.seq] = sample
        if sample.command_topic is not None:
            self.answered_count += 1
            self.log.append(f"seq {sample.seq}  answered on {sample.command_topic} | "
                            f"x {sample.tilt_x_deg:+.2f} y {sample.tilt_y_deg:+.2f} deg")
            return
        self.not_answered_count += 1
        reason = sample.reason or "no ai/status yet"
        self.log.append(f"seq {sample.seq}  NO COMMAND | {reason}")
        sample.reason = reason

    def _add_sample(self, msg: dict, now_s: float, decided_at_s: float | None = None,
                    reason: str | None = None) -> None:
        sample = Sample(msg["seq"], msg["x_mm"], msg["y_mm"], msg["is_visible"], now_s, decided_at_s, reason)
        previous = self._pending.pop(sample.seq, None)
        if previous is not None:
            self._close(previous)  # the same seq again: the older sample is finished
        self._pending[sample.seq] = sample
        self.current = sample
        if sample.is_visible:
            self.trail.append((sample.x_mm, sample.y_mm))

    def _on_maze(self, topic: str, msg: dict, now_s: float) -> None:
        self.maze = maze_from_message(msg)
        self.trail.clear()

    def _on_ball(self, topic: str, msg: dict, now_s: float) -> None:
        has_route = msg["seq"] in self._early_routes
        self._early_routes.discard(msg["seq"])
        self._add_sample(msg, now_s, decided_at_s=now_s if has_route else None)

    def _on_route(self, topic: str, msg: dict, now_s: float) -> None:
        self.route_points_mm, self.route_status, self.route_maze_id = (msg["target_points_mm"], msg["status"],
                                                                       msg["maze_id"])
        sample = self._pending.get(msg["ball_seq"])
        if sample is None:
            self._early_routes.add(msg["ball_seq"])
        elif sample.decided_at_s is None:
            sample.decided_at_s, sample.reason = now_s, None  # a late route: the decision is now

    def _on_command(self, topic: str, msg: dict, now_s: float) -> None:
        sample = self._pending.get(msg["ball_seq"])
        if sample is None or sample.command_topic is not None:
            return
        sample.command_topic = topic
        sample.tilt_x_deg, sample.tilt_y_deg = msg["target_tilt_x_deg"], msg["target_tilt_y_deg"]
        self._close(self._pending.pop(sample.seq))

    def _on_status(self, topic: str, msg: dict, now_s: float) -> None:
        self._status_events.append((now_s, msg["status"]))
        self.status, self.controller, self.model_version = msg["status"], msg["active_controller"], \
            msg["model_version"]
        self.aim_points_mm = msg["target_points_mm"]

    def _on_game_state(self, topic: str, msg: dict, now_s: float) -> None:
        self.game_text = f"game {msg['state']} | mode {msg['mode']} | maze {msg['maze_id'] or '-'}"

    def _on_platform_spec(self, topic: str, msg: dict, now_s: float) -> None:
        values = {variable["name"]: variable["value"] for variable in msg["variables"]}
        if MAX_TILT_NAME in values:
            self.limit_deg = float(values[MAX_TILT_NAME])


def _reason_known_at_s(sample: Sample) -> float:
    """When the latest ai/status is the reason of a sample: shortly after the decision, or one ai/status period
    after a sample whose route has not come."""
    if sample.decided_at_s is None:
        return sample.ball_at_s + STATUS_PERIOD_S
    return sample.decided_at_s + STATUS_DELAY_S


def maze_from_message(msg: dict) -> MazeGrid:
    """The maze of a vision/maze message (the same fields as a maze file, IF-04)."""
    def cell(value: dict | None) -> tuple[int, int] | None:
        return None if value is None else (value["row"], value["col"])

    return MazeGrid(maze_id=msg["maze_id"], cell_size_mm=float(msg["cell_size_mm"]), rows=msg["rows"],
                    cols=msg["cols"], origin_x_mm=float(msg["origin_x_mm"]), origin_y_mm=float(msg["origin_y_mm"]),
                    walls=tuple(tuple(row) for row in msg["walls"]), wall_thickness_mm=float(msg["wall_thickness_mm"]),
                    wall_height_mm=float(msg["wall_height_mm"]), start_cell=cell(msg["start_cell"]),
                    exit_cell=cell(msg["exit_cell"]), exit_x_mm=float(msg["exit_x_mm"]),
                    exit_y_mm=float(msg["exit_y_mm"]), exit_radius_mm=float(msg["exit_radius_mm"]),
                    ball_diameter_mm=float(msg["ball_diameter_mm"]))


class BoardToPixels:
    """Board frame (mm, +y away from the operator) to image pixels (+y down): the far row is drawn on top."""

    def __init__(self, maze: MazeGrid) -> None:
        width_mm, height_mm = maze.cols * maze.cell_size_mm, maze.rows * maze.cell_size_mm
        self.px_per_mm = MAZE_PX / max(width_mm, height_mm)
        self._x0_mm, self._top_mm = maze.origin_x_mm, maze.origin_y_mm + height_mm

    def point(self, x_mm: float, y_mm: float) -> tuple[int, int]:
        return (round(MARGIN_PX + (x_mm - self._x0_mm) * self.px_per_mm),
                round(HEADER_PX + MARGIN_PX + (self._top_mm - y_mm) * self.px_per_mm))


def render(state: ViewState, cases: list[Case] | None = None) -> np.ndarray:
    """The whole window as an image; with cases, their table on the right."""
    image = _render_live(state)
    if not cases:
        return image
    return np.hstack([image, _render_cases(state, cases, image.shape[0])])


def _render_cases(state: ViewState, cases: list[Case], height: int) -> np.ndarray:
    """Two lines per case: what it tries; what is expected, what came and whether that is right."""
    image = np.full((height, CASES_WIDTH_PX, 3), DARK, dtype=np.uint8)
    results = [(case, state.outcomes.get(case.seq)) for case in cases]
    done = [(case, sample) for case, sample in results if sample is not None]
    ok_count = sum(is_ok(case, sample.command_topic, sample.statuses_seen) for case, sample in done)
    draw_text(image, f"D-T4 cases: {len(done)}/{len(cases)} done, {ok_count} OK, {len(done) - ok_count} FAIL",
              (0, 25), WHITE, 0.6)
    draw_text(image, "The test is run_test.py D-T4: its PASS and FAIL lines count. This table only shows it, with",
              (0, 45), GREY, 0.42)
    draw_text(image, "the rule of the test (any ai/status from 40 ms before to 250 ms after the case). c clears it.",
              (0, 62), GREY, 0.42)
    current_seq = state.current.seq if state.current is not None else None
    for index, (case, sample) in enumerate(results):
        top = CASES_TOP_PX + index * CASE_ROW_PX
        if case.seq == current_seq:
            cv2.rectangle(image, (0, top - 14), (CASES_WIDTH_PX - MARGIN_PX, top + CASE_ROW_PX - 14), CURRENT_ROW, -1)
        draw_text(image, f"{case.number:>2}  seq {case.seq}  {case.description}", (0, top), WHITE, 0.45)
        expected = f"      expected: {case.expected_text()}"
        if sample is None:
            draw_text(image, expected, (0, top + 16), GREY, 0.42)
            continue
        is_right = is_ok(case, sample.command_topic, sample.statuses_seen)
        line = f"{expected} | got: {got_text(sample.command_topic, sample.reason)}"
        draw_text(image, line, (0, top + 16), WHITE, 0.42)
        draw_text(image, "OK" if is_right else "FAIL", (CASES_WIDTH_PX - MARGIN_PX - 45, top + 8),
                  EXIT_COLOUR if is_right else NO_COMMAND_COLOUR, 0.6)
    return image


def _render_live(state: ViewState) -> np.ndarray:
    """The maze, the ball and the answer, with the header and the log."""
    height = HEADER_PX + MAZE_PX + 2 * MARGIN_PX + LOG_LENGTH * LOG_LINE_PX + MARGIN_PX
    image = np.full((height, MAZE_PX + 2 * MARGIN_PX, 3), DARK, dtype=np.uint8)
    _draw_header(image, state)
    if state.maze is None:
        draw_text(image, "waiting for vision/maze ...", (MARGIN_PX, HEADER_PX + MAZE_PX // 2), GREY, 0.8)
    else:
        to_px = BoardToPixels(state.maze)
        draw_maze(image, state.maze, to_px)
        _draw_route(image, state, to_px)
        _draw_ball_and_answer(image, state, to_px)
    log_top = HEADER_PX + MAZE_PX + 2 * MARGIN_PX
    for index, line in enumerate(state.log):
        colour = NO_COMMAND_COLOUR if "NO COMMAND" in line or line.startswith("!!") else WHITE
        draw_text(image, line, (MARGIN_PX, log_top + index * LOG_LINE_PX), colour, 0.5)
    return image


def _draw_header(image: np.ndarray, state: ViewState) -> None:
    online = {None: "-", True: "online", False: "OFFLINE"}[state.is_online]
    controller = f"{state.controller or '-'}" + (f" ({state.model_version})" if state.model_version else "")
    draw_text(image, f"{state.game_text} | limit {state.limit_deg if state.limit_deg is not None else '-'} deg",
              (MARGIN_PX, 25), WHITE, 0.55)
    draw_text(image, f"auto_controller {online} | ai/status {state.status or '-'} | controller {controller}",
              (MARGIN_PX, 50), WHITE, 0.55)
    draw_text(image, f"ball samples: answered {state.answered_count} | no command {state.not_answered_count}",
              (MARGIN_PX, 75), GREY, 0.5)


def draw_maze(image: np.ndarray, maze: MazeGrid, to_px: BoardToPixels) -> None:
    """The walls and the exit marker (also used by sim_view.py)."""
    thickness = max(2, round(maze.wall_thickness_mm * to_px.px_per_mm))
    for row in range(maze.rows):
        for col in range(maze.cols):
            x0, y0 = maze.origin_x_mm + col * maze.cell_size_mm, maze.origin_y_mm + row * maze.cell_size_mm
            x1, y1 = x0 + maze.cell_size_mm, y0 + maze.cell_size_mm
            sides = {WALL_N: ((x0, y1), (x1, y1)), WALL_E: ((x1, y0), (x1, y1)),
                     WALL_S: ((x0, y0), (x1, y0)), WALL_W: ((x0, y0), (x0, y1))}
            for flag, (start, end) in sides.items():
                if maze.walls[row][col] & flag:
                    cv2.line(image, to_px.point(*start), to_px.point(*end), WALL_COLOUR, thickness)
    exit_px = to_px.point(maze.exit_x_mm, maze.exit_y_mm)
    cv2.circle(image, exit_px, max(4, round(maze.exit_radius_mm * to_px.px_per_mm)), EXIT_COLOUR, -1)
    draw_text(image, "EXIT", (exit_px[0] - 18, exit_px[1] - 14), EXIT_COLOUR, 0.45)


def _draw_route(image: np.ndarray, state: ViewState, to_px: BoardToPixels) -> None:
    for x_mm, y_mm in state.trail:
        cv2.circle(image, to_px.point(x_mm, y_mm), 2, GREY, -1)
    if state.current is None:
        return
    if state.maze is not None and state.route_maze_id not in (None, state.maze.maze_id):
        draw_text(image, f"plan/route is for maze {state.route_maze_id}", (MARGIN_PX, HEADER_PX + 20),
                  NO_COMMAND_COLOUR, 0.55)
    points = [to_px.point(state.current.x_mm, state.current.y_mm)] + [to_px.point(*p) for p in state.route_points_mm]
    if len(points) > 1:
        cv2.polylines(image, [np.array(points, dtype=np.int32)], False, ROUTE_COLOUR, 2)
        for point in points[1:]:
            cv2.circle(image, point, 5, ROUTE_COLOUR, -1)
    if state.route_status not in (None, "valid"):
        draw_text(image, f"plan/route {state.route_status}", (MARGIN_PX, HEADER_PX + 40), NO_COMMAND_COLOUR, 0.55)
    for x_mm, y_mm in state.aim_points_mm[:1]:  # the point the controller aims at
        cv2.circle(image, to_px.point(x_mm, y_mm), 11, AIM_COLOUR, 2)


def _draw_ball_and_answer(image: np.ndarray, state: ViewState, to_px: BoardToPixels) -> None:
    ball = state.current
    if ball is None:
        return
    centre = to_px.point(ball.x_mm, ball.y_mm)
    radius = min(MAX_BALL_RADIUS_PX,
                 max(MIN_BALL_RADIUS_PX, round(state.maze.ball_diameter_mm / 2 * to_px.px_per_mm)))
    cv2.circle(image, centre, radius, BALL_COLOUR if ball.is_visible else GREY, -1 if ball.is_visible else 2)
    shown = state.shown
    if shown is None or shown.seq != ball.seq:
        return  # the outcome of the latest sample is not known yet
    if shown.command_topic is None:
        size = radius + 6
        cv2.line(image, (centre[0] - size, centre[1] - size), (centre[0] + size, centre[1] + size),
                 NO_COMMAND_COLOUR, 3)
        cv2.line(image, (centre[0] - size, centre[1] + size), (centre[0] + size, centre[1] - size),
                 NO_COMMAND_COLOUR, 3)
        draw_text(image, f"NO COMMAND: {shown.reason}", (centre[0] + size + 6, centre[1] + 5), NO_COMMAND_COLOUR,
                  0.55)
        return
    start, tip = arrow_px(centre, radius, shown.tilt_x_deg, shown.tilt_y_deg, state.limit_deg or DEFAULT_LIMIT_DEG)
    colour = ARROW_COLOURS[shown.command_topic]
    if start != tip:
        cv2.arrowedLine(image, start, tip, colour, 3, tipLength=0.3)
    draw_text(image, f"{shown.command_topic}  x {shown.tilt_x_deg:+.1f} y {shown.tilt_y_deg:+.1f} deg",
              (tip[0] + 8, tip[1]), colour, 0.5)


def arrow_px(centre: tuple[int, int], radius_px: int, tilt_x_deg: float, tilt_y_deg: float,
             limit_deg: float) -> tuple[tuple[int, int], tuple[int, int]]:
    """The arrow of a target tilt: from the edge of the ball, ARROW_FULL_TILT_PX long at the limit (screen y is
    down, so +tilt_y points up)."""
    size_deg = float(np.hypot(tilt_x_deg, tilt_y_deg))
    if size_deg == 0.0:
        return centre, centre
    unit_x, unit_y = tilt_x_deg / size_deg, -tilt_y_deg / size_deg
    length_px = max(MIN_ARROW_PX, size_deg / limit_deg * ARROW_FULL_TILT_PX)
    start = (centre[0] + unit_x * radius_px, centre[1] + unit_y * radius_px)
    return ((round(start[0]), round(start[1])),
            (round(start[0] + unit_x * length_px), round(start[1] + unit_y * length_px)))


def draw_text(image: np.ndarray, text: str, origin: tuple[int, int], colour: tuple[int, int, int],
              scale: float) -> None:
    cv2.putText(image, text, origin, FONT, scale, colour, 1, cv2.LINE_AA)


def parse_args(argv: list[str] | None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="Draw what the Auto Controller sees and answers.")
    parser.add_argument("--host", default=T.BROKER_HOST, help="MQTT broker host")
    parser.add_argument("--port", type=int, default=T.BROKER_TCP_PORT, help="MQTT broker port")
    parser.add_argument("--cases", type=Path, default=D_T4_FOLDER,
                        help="D-T4 input folder whose cases are listed (the --input of run_test.py D-T4)")
    parser.add_argument("--no-cases", action="store_true", help="only the maze, no case table")
    return parser.parse_args(argv)


WINDOW_TITLE = "Ondos Auto Controller"
FRAME_WAIT_MS = 20  # the window is drawn about 50 times a second
QUIT_KEYS = (ord("q"), 27)
CLEAR_KEY = ord("c")
TOPICS = (T.VISION_MAZE, T.VISION_BALL, T.PLAN_ROUTE, *COMMAND_TOPICS, T.AI_STATUS, T.GAME_STATE, PLATFORM_SPEC,
          ONLINE)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    inbox: queue.Queue = queue.Queue()  # paho's thread puts, the window's loop takes: the state has one owner
    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=f"ondos-command-view-{id(inbox):x}")
    client.on_connect = lambda c, *_: [c.subscribe(topic) for topic in TOPICS]
    client.on_message = lambda c, u, m: inbox.put((m.topic, m.payload, time.monotonic())) if m.payload else None
    try:
        client.connect(args.host, args.port)
    except OSError as error:
        print(f"no broker at {args.host}:{args.port} ({error}); start it with "
              "mosquitto -c shared/bus/mosquitto.conf", file=sys.stderr)
        return 1
    client.loop_start()  # paho reconnects by itself when the broker comes back
    state = ViewState()
    cases = None if args.no_cases else load_cases(args.cases)
    state.first_seq = cases[0].seq if cases else None
    cv2.namedWindow(WINDOW_TITLE, cv2.WINDOW_NORMAL | cv2.WINDOW_KEEPRATIO)  # can be made smaller on a small screen
    try:
        while True:
            while not inbox.empty():
                state.message(*inbox.get_nowait())
            state.tick(time.monotonic())
            cv2.imshow(WINDOW_TITLE, render(state, cases))
            key = cv2.waitKey(FRAME_WAIT_MS) & 0xFF
            if key == CLEAR_KEY:
                state.clear_results()
            if key in QUIT_KEYS or cv2.getWindowProperty(WINDOW_TITLE, cv2.WND_PROP_VISIBLE) < 1:
                break
    except KeyboardInterrupt:
        pass
    finally:
        client.loop_stop()
        client.disconnect()
        cv2.destroyAllWindows()
    return 0


if __name__ == "__main__":
    sys.exit(main())
