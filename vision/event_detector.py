"""EventDetector (C.5): decides is_on_exit in each frame and detects wall hits (IF-04 vision/ball, vision/event)."""
from __future__ import annotations

import math
from dataclasses import dataclass

from shared.mazes import MazeGrid
from shared.mazes.maze_grid import WALL_E, WALL_N, WALL_S, WALL_W, Cell
from vision.ball_state import BallState
from vision.vision_variables import VisionVariables

WALL_HIT_KIND = "wall_hit"  # vision/event kind (IF-04)
# ASSUMPTION (#51): IF-04 asks for "a sudden drop of the speed towards that wall" without a number. A drop counts when
# the speed towards the wall falls to this share of the highest speed towards it since the ball came within reach.
HIT_SPEED_DROP_FRACTION = 0.5
HALF = 0.5  # a ball radius is half its diameter; a wall face lies half the wall thickness inside the cell border


@dataclass(frozen=True)
class WallSide:
    """One side of a cell: its vision/event name, its wall bit flag and the direction towards it."""

    name: str
    wall_flag: int
    is_x_axis: bool  # E and W walls stand across x, N and S walls across y
    sign: int  # +1 for the +x or +y side


WALL_SIDES = (
    WallSide("n", WALL_N, is_x_axis=False, sign=1),
    WallSide("e", WALL_E, is_x_axis=True, sign=1),
    WallSide("s", WALL_S, is_x_axis=False, sign=-1),
    WallSide("w", WALL_W, is_x_axis=True, sign=-1),
)


@dataclass
class WallContact:
    """The ball is within reach of one wall: the highest speed towards it so far, and whether it was a hit."""

    peak_speed_mm_s: float
    is_hit: bool = False


class EventDetector:
    """Decides is_on_exit for every ball sample and reports each wall hit once per contact."""

    def __init__(self, variables: VisionVariables) -> None:
        self._variables = variables
        self._cell: Cell | None = None
        self._contacts: dict[str, WallContact] = {}  # side name -> contact, while the ball is within reach
        self._speed_before_mm_s: dict[str, float] = {}  # side name -> speed towards it in the previous frame

    def update(self, state: BallState, maze: MazeGrid) -> tuple[bool, list[dict]]:
        """is_on_exit for this sample, and the vision/event fields of the wall hits found in it."""
        if not _is_measured(state):
            return False, []
        return _is_on_exit(state, maze), self._wall_hits(state, maze)

    def _wall_hits(self, state: BallState, maze: MazeGrid) -> list[dict]:
        cell = maze.cell_of(state.meas_x_mm, state.meas_y_mm)
        if cell != self._cell:
            self._start_cell(cell)
        if cell is None:
            return []
        hits = []
        for side in WALL_SIDES:
            impact_speed_mm_s = self._update_side(side, state, maze, cell)
            if impact_speed_mm_s is not None:
                hits.append(_wall_hit_fields(state, cell, side, impact_speed_mm_s))
        return hits

    def _start_cell(self, cell: Cell | None) -> None:
        """The walls of a new cell are other walls: what was in reach before does not count there."""
        self._cell = cell
        self._contacts.clear()
        self._speed_before_mm_s.clear()

    def _update_side(self, side: WallSide, state: BallState, maze: MazeGrid, cell: Cell) -> float | None:
        """Follow the contact with the wall on one side; the impact speed when this frame is its hit, else None."""
        speed_mm_s = _speed_towards_mm_s(state, side)
        speed_before_mm_s = self._speed_before_mm_s.get(side.name, speed_mm_s)
        self._speed_before_mm_s[side.name] = speed_mm_s
        if not _is_within_reach(state, maze, cell, side, self._variables.get("wall_hit_margin_mm")):
            self._contacts.pop(side.name, None)
            return None
        # the speed of the frame before the ball came within reach is part of the approach
        contact = self._contacts.setdefault(side.name, WallContact(peak_speed_mm_s=speed_before_mm_s))
        contact.peak_speed_mm_s = max(contact.peak_speed_mm_s, speed_mm_s)
        if contact.is_hit or not self._is_hit(contact, speed_mm_s):
            return None
        contact.is_hit = True  # one event per contact (IF-04)
        return contact.peak_speed_mm_s

    def _is_hit(self, contact: WallContact, speed_mm_s: float) -> bool:
        """IF-04: fast enough before the contact, then a sudden drop; a ball rolling slowly along a wall is no hit."""
        is_fast_enough = contact.peak_speed_mm_s >= self._variables.get("wall_hit_min_speed_mm_s")
        return is_fast_enough and speed_mm_s <= HIT_SPEED_DROP_FRACTION * contact.peak_speed_mm_s


def _is_measured(state: BallState) -> bool:
    """IF-04: is_on_exit and wall hits use the measured centre, which a predicted or lost ball does not have."""
    has_measurement = state.meas_x_mm is not None and state.meas_y_mm is not None
    return state.is_visible and not state.is_predicted and has_measurement


def _is_on_exit(state: BallState, maze: MazeGrid) -> bool:
    """IF-04: the measured ball centre is inside the exit marker."""
    distance_mm = math.hypot(state.meas_x_mm - maze.exit_x_mm, state.meas_y_mm - maze.exit_y_mm)
    return distance_mm <= maze.exit_radius_mm


def _speed_towards_mm_s(state: BallState, side: WallSide) -> float:
    """Filtered speed towards the wall on this side; negative while the ball moves away from it."""
    # ASSUMPTION (#51): IF-04 names the unfiltered centre for the distance only; the speed is the filtered one.
    speed_mm_s = state.vx_mm_s if side.is_x_axis else state.vy_mm_s
    return side.sign * speed_mm_s


def _is_within_reach(state: BallState, maze: MazeGrid, cell: Cell, side: WallSide, margin_mm: float) -> bool:
    """IF-04: a wall on this side, and the measured centre at most ball radius + margin from its face."""
    row, col = cell
    if not maze.walls[row][col] & side.wall_flag:
        return False
    return _distance_to_face_mm(state, maze, cell, side) <= HALF * maze.ball_diameter_mm + margin_mm


def _distance_to_face_mm(state: BallState, maze: MazeGrid, cell: Cell, side: WallSide) -> float:
    """Distance from the measured centre to the face of the wall on this side of its cell."""
    # ASSUMPTION (#51): only the walls of the ball's own cell are checked. A wall stands on the cell border, so its
    # face lies half the wall thickness inside the cell.
    centre_x_mm, centre_y_mm = maze.cell_centre_mm(*cell)
    centre_mm, ball_mm = (centre_x_mm, state.meas_x_mm) if side.is_x_axis else (centre_y_mm, state.meas_y_mm)
    face_mm = centre_mm + side.sign * HALF * (maze.cell_size_mm - maze.wall_thickness_mm)
    return side.sign * (face_mm - ball_mm)


def _wall_hit_fields(state: BallState, cell: Cell, side: WallSide, impact_speed_mm_s: float) -> dict:
    row, col = cell
    return {
        "kind": WALL_HIT_KIND,
        "cell": {"row": row, "col": col},
        "x_mm": state.meas_x_mm,
        "y_mm": state.meas_y_mm,
        "wall_side": side.name,
        "impact_speed_mm_s": impact_speed_mm_s,
    }
