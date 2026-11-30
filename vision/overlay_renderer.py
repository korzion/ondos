"""OverlayRenderer (C.5): draws the maze, the ball and the markers on a small copy of the camera frame (vision/image).

The overlay is drawn in the camera's view: board positions on the plate plane go through the inverse of the marker
homography (BoardCalibrator.to_image_px), so a wrong calibration shows as walls that miss the real ones.

ASSUMPTIONS (#52):
- render(frame, state, maze) keeps the C.5 signature and takes an optional OverlayExtras with what the demo also
  shows (route, distance map, is_on_exit, differing walls, a failed scan). render() = encode(draw()): draw() gives
  the image before the JPEG encoding, for the local window and the tests.
- show_wall_hits() is an addition to C.5: a wall hit is drawn for WALL_HIT_SHOW_S after it was found.
- The ball size comes from the maze and from the ball_diameter_mm variable before the first maze, as in BallTracker.
"""
from __future__ import annotations

import math
from collections.abc import Callable, Sequence
from dataclasses import dataclass

import cv2
import numpy as np

from shared.bus import now_s
from shared.mazes import MazeGrid
from shared.mazes.maze_grid import WALL_E, WALL_N, WALL_S, WALL_W, Cell
from vision.ball_state import BallState
from vision.board_calibrator import BoardCalibrator
from vision.maze_scan_path import DifferingWall
from vision.vision_config import MARKER_COUNT, VisionConfig
from vision.vision_variables import VisionVariables

IMAGE_WIDTH_PX = 640  # IF-04: vision/image is 640 px wide
JPEG_QUALITY = 80
WALL_HIT_SHOW_S = 0.5
CIRCLE_POINTS = 32  # a circle on the plate is drawn as a polygon, so it is projected like the walls
HALF = 0.5
UNREACHABLE_STEPS = -1  # plan/distance_map: the cell cannot reach the exit

# Colours (BGR) and sizes, chosen to be seen on the black plate with white walls.
MARKERS_FOUND_BGR = (0, 200, 0)
MARKERS_MISSING_BGR = (0, 0, 255)
WALL_BGR = (255, 160, 0)
DIFFERING_WALL_BGR = (0, 0, 255)
WALL_HIT_BGR = (0, 140, 255)
EXIT_BGR = (0, 230, 0)
ROUTE_BGR = (255, 0, 255)
BALL_VISIBLE_BGR = (0, 255, 255)
BALL_PREDICTED_BGR = (0, 160, 255)
BALL_LOST_BGR = (160, 160, 160)
DISTANCE_BGR = (200, 200, 200)
TEXT_BGR = (255, 255, 255)
TEXT_SHADOW_BGR = (0, 0, 0)
WARNING_BGR = (0, 0, 255)
LINE_PX = 2
THICK_LINE_PX = 4
FILLED = -1
MEASURED_MARK_PX = 4
FONT = cv2.FONT_HERSHEY_SIMPLEX
FONT_SCALE = 0.5
SMALL_FONT_SCALE = 0.35
TEXT_PX = 1
TEXT_SHADOW_PX = 3
TEXT_MARGIN_PX = 8
TEXT_LINE_PX = 18

# Each side of a cell as (x0, y0, x1, y1) in cell units from the cell's origin corner (-x, -y).
SIDE_ENDS = {"n": (0, 1, 1, 1), "e": (1, 0, 1, 1), "s": (0, 0, 1, 0), "w": (0, 0, 0, 1)}
SIDE_FLAGS = (("n", WALL_N), ("e", WALL_E), ("s", WALL_S), ("w", WALL_W))


@dataclass(frozen=True)
class OverlayExtras:
    """What VisionNode knows besides the frame, the ball and the maze."""

    route_points_mm: tuple[tuple[float, float], ...] = ()
    distance_steps: list[list[int]] | None = None
    is_on_exit: bool = False
    differing_walls: tuple[DifferingWall, ...] = ()
    scan_failure_reason: str | None = None


class OverlayRenderer:
    """Draws the overlay on a 640 px wide copy of the frame and encodes it as JPEG."""

    def __init__(self, calibrator: BoardCalibrator, config: VisionConfig, variables: VisionVariables,
                 clock: Callable[[], float] = now_s) -> None:
        self._calibrator = calibrator
        self._markers = config.markers
        self._marker_size_mm = config.marker_size_mm
        self._variables = variables
        self._clock = clock
        self._wall_hits: list[tuple[float, Cell, str]] = []  # (time found, cell, side)

    def render(self, frame: np.ndarray, state: BallState, maze: MazeGrid | None,
               extras: OverlayExtras | None = None) -> bytes:
        """The overlay as JPEG bytes (the vision/image payload)."""
        return self.encode(self.draw(frame, state, maze, extras))

    @staticmethod
    def encode(image: np.ndarray) -> bytes:
        """A drawn overlay as JPEG bytes; VisionNode draws once and both shows and publishes the image."""
        is_encoded, jpeg = cv2.imencode(".jpg", image, [cv2.IMWRITE_JPEG_QUALITY, JPEG_QUALITY])
        if not is_encoded:
            raise RuntimeError("the overlay could not be encoded as JPEG")
        return jpeg.tobytes()

    def draw(self, frame: np.ndarray, state: BallState, maze: MazeGrid | None,
             extras: OverlayExtras | None = None) -> np.ndarray:
        """The 640 px wide colour copy of the frame with the overlay."""
        extras = extras or OverlayExtras()
        image, scale = _small_colour_copy(frame)
        if not self._calibrator.is_calibrated:
            _draw_text_lines(image, [f"markers not seen ({self._calibrator.markers_found}/{MARKER_COUNT})"],
                             WARNING_BGR)
            return image
        canvas = _Canvas(image, scale, self._calibrator)
        self._draw_markers(canvas)
        if maze is not None:
            self._draw_maze(canvas, maze, extras)
        self._draw_ball(canvas, state, maze, extras.route_points_mm)
        _draw_text_lines(image, self._status_lines(maze), TEXT_BGR)
        if extras.scan_failure_reason is not None:
            _draw_text_lines(image, [f"scan failed: {extras.scan_failure_reason}"], WARNING_BGR, from_bottom=True)
        return image

    def show_wall_hits(self, events: Sequence[dict]) -> None:
        """vision/event wall hits found now; each is drawn for WALL_HIT_SHOW_S."""
        found_s = self._clock()
        self._wall_hits += [(found_s, (event["cell"]["row"], event["cell"]["col"]), event["wall_side"])
                            for event in events]

    # ------------------------------------------------------------ parts
    def _draw_markers(self, canvas: _Canvas) -> None:
        is_complete = self._calibrator.markers_found == MARKER_COUNT
        colour = MARKERS_FOUND_BGR if is_complete else MARKERS_MISSING_BGR
        half_mm = self._marker_size_mm * HALF
        for marker in self._markers:
            x_mm, y_mm = marker.centre_x_mm, marker.centre_y_mm
            corners_mm = [(x_mm - half_mm, y_mm + half_mm), (x_mm + half_mm, y_mm + half_mm),
                          (x_mm + half_mm, y_mm - half_mm), (x_mm - half_mm, y_mm - half_mm)]
            canvas.polygon(corners_mm, colour, LINE_PX)

    def _draw_maze(self, canvas: _Canvas, maze: MazeGrid, extras: OverlayExtras) -> None:
        if extras.distance_steps is not None:
            _draw_distances(canvas, maze, extras.distance_steps)
        for cell, side in _wall_sides(maze):
            canvas.line(*_side_ends_mm(maze, cell, side), WALL_BGR, LINE_PX)
        for cell, side in extras.differing_walls:
            canvas.line(*_side_ends_mm(maze, cell, side), DIFFERING_WALL_BGR, THICK_LINE_PX)
        for cell, side in self._recent_wall_hits():
            canvas.line(*_side_ends_mm(maze, cell, side), WALL_HIT_BGR, THICK_LINE_PX)
        exit_thickness = FILLED if extras.is_on_exit else LINE_PX
        canvas.circle((maze.exit_x_mm, maze.exit_y_mm), maze.exit_radius_mm, EXIT_BGR, exit_thickness)
        if maze.start_cell is not None:
            canvas.text(maze.cell_centre_mm(*maze.start_cell), "S", TEXT_BGR, FONT_SCALE)

    def _draw_ball(self, canvas: _Canvas, state: BallState, maze: MazeGrid | None,
                   route_points_mm: Sequence[tuple[float, float]]) -> None:
        ball_mm = (state.x_mm, state.y_mm)
        if route_points_mm and state.is_visible:
            canvas.polyline([ball_mm, *route_points_mm], ROUTE_BGR, LINE_PX)
        diameter_mm = maze.ball_diameter_mm if maze is not None else self._variables.get("ball_diameter_mm")
        canvas.circle(ball_mm, diameter_mm * HALF, _ball_colour(state), LINE_PX)
        if state.meas_x_mm is not None and state.meas_y_mm is not None:
            canvas.cross((state.meas_x_mm, state.meas_y_mm), _ball_colour(state))

    def _recent_wall_hits(self) -> list[tuple[Cell, str]]:
        oldest_s = self._clock() - WALL_HIT_SHOW_S
        self._wall_hits = [hit for hit in self._wall_hits if hit[0] >= oldest_s]
        return [(cell, side) for _, cell, side in self._wall_hits]

    def _status_lines(self, maze: MazeGrid | None) -> list[str]:
        calibrator = self._calibrator
        lines = [f"markers {calibrator.markers_found}/{MARKER_COUNT}  "
                 f"error {calibrator.reprojection_error_mm:.2f} mm"]
        lines.append("no maze" if maze is None else f"maze {maze.maze_id}")
        return lines


class _Canvas:
    """Draws board positions (mm, plate plane) on the small image."""

    def __init__(self, image: np.ndarray, scale: float, calibrator: BoardCalibrator) -> None:
        self.image = image
        self._scale = scale
        self._calibrator = calibrator

    def px(self, point_mm: tuple[float, float]) -> tuple[int, int]:
        u_px, v_px = self._calibrator.to_image_px(*point_mm)
        return round(u_px * self._scale), round(v_px * self._scale)

    def line(self, start_mm: tuple[float, float], end_mm: tuple[float, float], colour: tuple, thickness: int) -> None:
        cv2.line(self.image, self.px(start_mm), self.px(end_mm), colour, thickness, cv2.LINE_AA)

    def polyline(self, points_mm: Sequence[tuple[float, float]], colour: tuple, thickness: int) -> None:
        points_px = np.array([self.px(point) for point in points_mm], dtype=np.int32)
        cv2.polylines(self.image, [points_px], False, colour, thickness, cv2.LINE_AA)

    def polygon(self, points_mm: Sequence[tuple[float, float]], colour: tuple, thickness: int) -> None:
        points_px = np.array([self.px(point) for point in points_mm], dtype=np.int32)
        if thickness == FILLED:
            cv2.fillPoly(self.image, [points_px], colour, cv2.LINE_AA)
        else:
            cv2.polylines(self.image, [points_px], True, colour, thickness, cv2.LINE_AA)

    def circle(self, centre_mm: tuple[float, float], radius_mm: float, colour: tuple, thickness: int) -> None:
        """A circle on the plate, drawn as a projected polygon (it looks like an ellipse when the plate tilts)."""
        x_mm, y_mm = centre_mm
        angles = np.linspace(0.0, 2 * math.pi, CIRCLE_POINTS, endpoint=False)
        self.polygon([(x_mm + radius_mm * math.cos(a), y_mm + radius_mm * math.sin(a)) for a in angles],
                     colour, thickness)

    def cross(self, centre_mm: tuple[float, float], colour: tuple) -> None:
        u_px, v_px = self.px(centre_mm)
        cv2.drawMarker(self.image, (u_px, v_px), colour, cv2.MARKER_CROSS, 2 * MEASURED_MARK_PX, LINE_PX)

    def text(self, centre_mm: tuple[float, float], text: str, colour: tuple, font_scale: float) -> None:
        """Text centred on a board position."""
        (width_px, height_px), _ = cv2.getTextSize(text, FONT, font_scale, TEXT_PX)
        u_px, v_px = self.px(centre_mm)
        origin = (u_px - width_px // 2, v_px + height_px // 2)
        cv2.putText(self.image, text, origin, FONT, font_scale, colour, TEXT_PX, cv2.LINE_AA)


def _small_colour_copy(frame: np.ndarray) -> tuple[np.ndarray, float]:
    """The frame scaled to IMAGE_WIDTH_PX wide, in colour, and the scale from frame to image pixels."""
    height_px, width_px = frame.shape[:2]
    scale = IMAGE_WIDTH_PX / width_px
    size = (IMAGE_WIDTH_PX, round(height_px * scale))
    image = cv2.resize(frame, size, interpolation=cv2.INTER_AREA) if size != (width_px, height_px) else frame.copy()
    if image.ndim == 2:
        image = cv2.cvtColor(image, cv2.COLOR_GRAY2BGR)
    return image, scale


def _wall_sides(maze: MazeGrid) -> list[tuple[Cell, str]]:
    """Every wall once: the N and E sides of each cell, the S sides of row 0 and the W sides of column 0."""
    sides = []
    for row in range(maze.rows):
        for col in range(maze.cols):
            for side, flag in SIDE_FLAGS:
                is_own_side = side in ("n", "e") or (side == "s" and row == 0) or (side == "w" and col == 0)
                if is_own_side and maze.walls[row][col] & flag:
                    sides.append(((row, col), side))
    return sides


def _side_ends_mm(maze: MazeGrid, cell: Cell, side: str) -> tuple[tuple[float, float], tuple[float, float]]:
    row, col = cell
    x0, y0, x1, y1 = SIDE_ENDS[side]
    corner_x_mm = maze.origin_x_mm + col * maze.cell_size_mm
    corner_y_mm = maze.origin_y_mm + row * maze.cell_size_mm
    return ((corner_x_mm + x0 * maze.cell_size_mm, corner_y_mm + y0 * maze.cell_size_mm),
            (corner_x_mm + x1 * maze.cell_size_mm, corner_y_mm + y1 * maze.cell_size_mm))


def _draw_distances(canvas: _Canvas, maze: MazeGrid, steps: list[list[int]]) -> None:
    """The steps to the exit in each cell; '-' where the exit cannot be reached."""
    for row in range(maze.rows):
        for col in range(maze.cols):
            text = "-" if steps[row][col] == UNREACHABLE_STEPS else str(steps[row][col])
            canvas.text(maze.cell_centre_mm(row, col), text, DISTANCE_BGR, SMALL_FONT_SCALE)


def _ball_colour(state: BallState) -> tuple:
    if not state.is_visible:
        return BALL_LOST_BGR
    return BALL_PREDICTED_BGR if state.is_predicted else BALL_VISIBLE_BGR


def _draw_text_lines(image: np.ndarray, lines: Sequence[str], colour: tuple, from_bottom: bool = False) -> None:
    """Lines of text in the top-left corner (or the bottom-left one), with a dark outline to be read on any image."""
    for index, line in enumerate(lines):
        offset_px = TEXT_MARGIN_PX + (index + 1) * TEXT_LINE_PX
        origin = (TEXT_MARGIN_PX, image.shape[0] - offset_px + TEXT_LINE_PX if from_bottom else offset_px)
        cv2.putText(image, line, origin, FONT, FONT_SCALE, TEXT_SHADOW_BGR, TEXT_SHADOW_PX, cv2.LINE_AA)
        cv2.putText(image, line, origin, FONT, FONT_SCALE, colour, TEXT_PX, cv2.LINE_AA)
