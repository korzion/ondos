"""Stands in for Vision, the platform bridge and the glove in GameManager tests (E-T10, E-T11, E-T13).

GameWorld publishes what GameManager reads, at fixed rates, from valid example messages: the maze and its
distance map, ball and route, edit state, platform and glove state. A test changes one field at a time
(a hand in the playfield, a new maze, an E-stop, a stream that stops) and watches what GameManager does.
"""
import threading
import time

from shared import topics as T
from shared.bus import Bus

EDIT_STATE_PERIOD_S = 1.0  # IF-04: vision/edit_state on every change + 1 Hz
VALID_ROUTE = "valid"
INVALID_ROUTE = "invalid"
KEEP_EXAMPLE = object()  # publish_ball_frame: keep the example message's distance_to_exit_cells

HEALTHY_WORLD = {
    "maze_id": "demo",
    "edit_state": "clear",
    "is_edit_state_publishing": True,
    "is_ball_publishing": True,
    "is_ball_visible": True,
    "route_status": VALID_ROUTE,
    "is_glove_connected": True,
    "is_platform_publishing": True,
    "is_e_stop": False,
    "fault": "none",
}


class GameWorld:
    """A healthy game world on the bus, changed field by field from a test."""

    def __init__(self, host: str, port: int, examples: dict[str, dict], rate_hz: float) -> None:
        self._examples = examples
        self._period_s = 1.0 / rate_hz
        self._vision = Bus("vision", host, port)
        self._bridge = Bus("bridge", host, port)
        self._fields = dict(HEALTHY_WORLD)
        self._lock = threading.Lock()
        self._stop = threading.Event()
        self._thread = threading.Thread(target=self._run, daemon=True)
        self._last_edit_state_s = 0.0

    def start(self) -> None:
        """Connect (sys/online/vision = true), publish the maze, then keep every stream coming."""
        self._vision.connect()
        self._bridge.connect()
        self.publish_scan()
        self._thread.start()

    def close(self) -> None:
        """Stop every stream and take both stand-ins offline (sys/online/vision and sys/online/bridge = false).
        A second call does nothing, so a test may take the world offline mid-game (E-T15) and
        running_game_manager() still closes it at the end."""
        if self._stop.is_set():
            return
        self._stop.set()
        self._thread.join()
        self._vision.close()
        self._bridge.close()

    def change(self, changes: dict) -> None:
        """Change world fields (keys of HEALTHY_WORLD). A new maze_id is published as a new scan."""
        unknown = set(changes) - set(HEALTHY_WORLD)
        if unknown:
            raise KeyError(f"unknown world fields: {sorted(unknown)}")
        with self._lock:
            is_new_maze = changes.get("maze_id", self._fields["maze_id"]) != self._fields["maze_id"]
            self._fields.update(changes)
        if is_new_maze:
            self.publish_scan()
        if "edit_state" in changes or "is_edit_state_publishing" in changes:
            self._publish_edit_state()

    def reset(self) -> None:
        """Back to the healthy world."""
        self.change(HEALTHY_WORLD)

    def publish_scan(self) -> None:
        """vision/maze and plan/distance_map of the current maze_id, as Vision sends after a validated scan."""
        maze_id = self._field("maze_id")
        self._vision.publish(T.VISION_MAZE, {**self._examples[T.VISION_MAZE], "maze_id": maze_id})
        self._vision.publish(T.PLAN_DISTANCE_MAP, {**self._examples[T.PLAN_DISTANCE_MAP], "maze_id": maze_id})

    def _field(self, name: str):
        with self._lock:
            return self._fields[name]

    def _run(self) -> None:
        while not self._stop.wait(self._period_s):
            self._publish_frame()
            if self._is_edit_state_due():
                self._publish_edit_state()

    def _is_edit_state_due(self) -> bool:
        with self._lock:
            return time.monotonic() - self._last_edit_state_s >= EDIT_STATE_PERIOD_S

    def _publish_frame(self) -> None:
        with self._lock:
            fields = dict(self._fields)
        if fields["is_ball_publishing"]:
            self._publish_ball(fields, {"is_on_exit": False}, {})
        self._bridge.publish(T.GLOVE_STATE, {**self._examples[T.GLOVE_STATE],
                                             "is_connected": fields["is_glove_connected"]})
        if fields["is_platform_publishing"]:
            self._bridge.publish(T.PLATFORM_STATE, {**self._examples[T.PLATFORM_STATE],
                                                    "is_e_stop": fields["is_e_stop"], "fault": fields["fault"]})

    def publish_ball_frame(self, is_on_exit: bool = False, position_mm: tuple[float, float] | None = None,
                           distance_to_exit_cells: int | None | object = KEEP_EXAMPLE,
                           is_visible: bool | None = None) -> None:
        """One camera frame from the test (E-T11, E-T13), while is_ball_publishing is off. Without a position the
        frame keeps the example's; without a distance (KEEP_EXAMPLE) too, and None sends an unknown distance.
        Without is_visible the world's own value is used."""
        with self._lock:
            fields = dict(self._fields)
        ball_changes = {"is_on_exit": is_on_exit}
        if position_mm is not None:
            ball_changes.update(x_mm=position_mm[0], y_mm=position_mm[1])
        if is_visible is not None:
            ball_changes["is_visible"] = is_visible
        is_distance_given = distance_to_exit_cells is not KEEP_EXAMPLE
        route_changes = {"distance_to_exit_cells": distance_to_exit_cells} if is_distance_given else {}
        self._publish_ball(fields, ball_changes, route_changes)

    def _publish_ball(self, fields: dict, ball_changes: dict, route_changes: dict) -> None:
        # Vision sends plan/route for each vision/ball, so both stop together.
        ball = {**self._examples[T.VISION_BALL], "is_visible": fields["is_ball_visible"], **ball_changes}
        if not ball["is_visible"]:
            # IF-04: while the ball is not visible its velocity is 0 and the route is invalid.
            ball.update(vx_mm_s=0.0, vy_mm_s=0.0)
            fields = {**fields, "route_status": INVALID_ROUTE}
            route_changes = {}
        ball = self._vision.publish(T.VISION_BALL, ball)
        self._vision.publish(T.PLAN_ROUTE, {**self._route(fields, ball["seq"]), **route_changes})

    def _route(self, fields: dict, ball_seq: int) -> dict:
        """The example route for the current maze; without a valid route there are no points (IF-04)."""
        route = {**self._examples[T.PLAN_ROUTE], "maze_id": fields["maze_id"], "ball_seq": ball_seq,
                 "status": fields["route_status"]}
        if fields["route_status"] != VALID_ROUTE:
            route.update(target_points_mm=[], distance_to_exit_cells=None)
        return route

    def _publish_edit_state(self) -> None:
        with self._lock:
            if not self._fields["is_edit_state_publishing"]:
                return
            state, maze_id = self._fields["edit_state"], self._fields["maze_id"]
            self._last_edit_state_s = time.monotonic()
        self._vision.publish(T.VISION_EDIT_STATE, {**self._examples[T.VISION_EDIT_STATE],
                                                   "state": state, "maze_id": maze_id})
