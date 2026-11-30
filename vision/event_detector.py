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
STEP_SAMPLES = 2  # measured centres kept: enough for the step between the last two frames
# ASSUMPTION (#51): the filtered speed drops a frame or two after a bounce. A contact that is out of reach lasts at
# most this many frames, so a ball that leaves a wall and brakes later, away from any wall, is no hit.
MAX_FRAMES_OUT_OF_REACH = 2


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
    """The ball came within reach of the wall on one side: the last cell where it was within reach of it, the
    highest speed towards it while within reach, the frames since it was last within reach, and whether it was a
    hit."""

    cell: Cell
    peak_speed_mm_s: float
    frames_out_of_reach: int = 0
    is_hit: bool = False


class EventDetector:
    """Decides is_on_exit for every ball sample and reports each wall hit once per contact."""

    def __init__(self, variables: VisionVariables) -> None:
        self._variables = variables
        self._maze: MazeGrid | None = None
        self._contacts: dict[str, WallContact] = {}  # side name -> contact, from within reach until it ends
        self._speed_before_mm_s: dict[str, float] = {}  # side name -> speed towards it in the previous frame
        self._measured_mm: tuple[tuple[float, float], ...] = ()  # the last measured centres
        self._step_ahead_mm: tuple[float, float] | None = None  # where the ball would be had it kept its last step

    def update(self, state: BallState, maze: MazeGrid) -> tuple[bool, list[dict]]:
        """is_on_exit for this sample, and the vision/event fields of the wall hits found in it."""
        if maze is not self._maze:
            self._start_maze(maze)
        if not _is_measured(state):
            return False, []
        return _is_on_exit(state, maze), self._wall_hits(state, maze)

    def _start_maze(self, maze: MazeGrid) -> None:
        """Contacts and steps belong to the walls of one maze; a new maze starts without them."""
        self._maze = maze
        self._contacts.clear()
        self._speed_before_mm_s.clear()
        self._measured_mm = ()

    def _wall_hits(self, state: BallState, maze: MazeGrid) -> list[dict]:
        self._step_ahead_mm = _step_ahead_mm(self._measured_mm)
        self._measured_mm = (*self._measured_mm, (state.meas_x_mm, state.meas_y_mm))[-STEP_SAMPLES:]
        cell = maze.cell_of(state.meas_x_mm, state.meas_y_mm)
        if cell is None:
            return []
        hits = []
        for side in WALL_SIDES:
            hit_contact = self._update_side(side, state, maze, cell)
            if hit_contact is not None:
                hits.append(_wall_hit_fields(state, hit_contact.cell, side, hit_contact.peak_speed_mm_s))
        return hits

    def _update_side(self, side: WallSide, state: BallState, maze: MazeGrid, cell: Cell) -> WallContact | None:
        """Follow the contact with the wall on one side; the contact when this frame is its hit, else None."""
        speed_mm_s = _speed_towards_mm_s(state, side)
        speed_before_mm_s = self._speed_before_mm_s.get(side.name, speed_mm_s)
        self._speed_before_mm_s[side.name] = speed_mm_s
        is_within_reach = self._is_within_reach(side, state, maze, cell)
        contact = self._contacts.get(side.name)
        if contact is None:
            if not is_within_reach:
                return None
            # the speed of the frame before the ball came within reach is part of the approach
            contact = self._contacts[side.name] = WallContact(cell, peak_speed_mm_s=speed_before_mm_s)
        if not self._follow_contact(contact, side, cell, is_within_reach, speed_mm_s):
            return None
        is_hit_now = not contact.is_hit and self._is_hit(contact, speed_mm_s)
        contact.is_hit = contact.is_hit or is_hit_now  # one event per contact (IF-04)
        if not is_within_reach and speed_mm_s <= 0:
            del self._contacts[side.name]  # out of reach and moving away: the contact is over
        return contact if is_hit_now else None

    def _follow_contact(self, contact: WallContact, side: WallSide, cell: Cell, is_within_reach: bool,
                        speed_mm_s: float) -> bool:
        """Update a contact with this frame; False when the contact is over."""
        if is_within_reach:
            contact.cell = cell  # a ball running along a wall reaches it in the next cell too
            contact.frames_out_of_reach = 0
            contact.peak_speed_mm_s = max(contact.peak_speed_mm_s, speed_mm_s)
            return True
        # ASSUMPTION (#51): the filtered speed drops a frame or two after the bounce, when the ball can already be out
        # of reach again, even back in the cell it came from. A contact therefore lasts up to MAX_FRAMES_OUT_OF_REACH
        # frames out of reach, while the ball does not move away, and the hit names the last cell within reach.
        contact.frames_out_of_reach += 1
        if contact.frames_out_of_reach > MAX_FRAMES_OUT_OF_REACH:
            del self._contacts[side.name]
            return False
        return True

    def _is_within_reach(self, side: WallSide, state: BallState, maze: MazeGrid, cell: Cell) -> bool:
        """IF-04: a wall on this side and the measured centre at most ball radius + margin from its face."""
        row, col = cell
        if not maze.walls[row][col] & side.wall_flag:
            return False
        reach_mm = HALF * maze.ball_diameter_mm + self._variables.get("wall_hit_margin_mm")
        if _distance_to_face_mm(state.meas_x_mm, state.meas_y_mm, maze, cell, side) <= reach_mm:
            return True
        # ASSUMPTION (#51): at 30 frames per second a fast ball can bounce between two frames, with no frame within
        # reach. It also counts as within reach when it would touch the wall now had it kept its step between the
        # last two measured centres.
        if self._step_ahead_mm is None:
            return False
        return _distance_to_face_mm(*self._step_ahead_mm, maze, cell, side) <= HALF * maze.ball_diameter_mm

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


def _step_ahead_mm(measured_mm: tuple[tuple[float, float], ...]) -> tuple[float, float] | None:
    """The last measured centre moved on by the step between the last two, or None without two centres."""
    if len(measured_mm) < STEP_SAMPLES:
        return None
    (x_before_mm, y_before_mm), (x_mm, y_mm) = measured_mm[-STEP_SAMPLES:]
    return x_mm + (x_mm - x_before_mm), y_mm + (y_mm - y_before_mm)


def _speed_towards_mm_s(state: BallState, side: WallSide) -> float:
    """Filtered speed towards the wall on this side; negative while the ball moves away from it."""
    # ASSUMPTION (#51): IF-04 names the unfiltered centre for the distance only; the speed is the filtered one.
    speed_mm_s = state.vx_mm_s if side.is_x_axis else state.vy_mm_s
    return side.sign * speed_mm_s


def _distance_to_face_mm(x_mm: float, y_mm: float, maze: MazeGrid, cell: Cell, side: WallSide) -> float:
    """Distance from a ball centre to the face of the wall on this side of the cell; negative beyond the face."""
    # ASSUMPTION (#51): only the walls of the ball's own cell are checked. A wall stands on the cell border, so its
    # face lies half the wall thickness inside the cell.
    centre_x_mm, centre_y_mm = maze.cell_centre_mm(*cell)
    centre_mm, ball_mm = (centre_x_mm, x_mm) if side.is_x_axis else (centre_y_mm, y_mm)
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
