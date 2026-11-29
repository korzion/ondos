"""Test data for the maze scan: the six maze layouts of the team, and top-down images drawn from them.

The layouts are copied from the team's maze sheet (labirentler_hepsi.txt): '#' wall, '.' open, 'x' start,
'E' exit; the top line is the back (+y). Cell (row r, col c) is text line 2*(7-r)+1, character 2*c+1.
The expected MazeGrid of every test comes from this text, never from MazeReader.
"""
from __future__ import annotations

import cv2
import numpy as np

from shared.mazes import MazeGrid
from shared.mazes.maze_grid import WALL_E, WALL_N, WALL_S, WALL_W
from vision.vision_config import MazeGridConfig

LAYOUTS = {
    "maze-1": """
#################
#x..#.....#...#.#
###.#.###.#.#.#.#
#...#.#.#.#.#...#
#.###.#.#.#.###.#
#...#.#...#...#.#
###.#.#.#####.#.#
#.#...#...#...#.#
#.#######.#.###.#
#.....#...#...#.#
#.###.#.#####.#.#
#...#.#...#...#.#
###.#.###.#.###.#
#...#.....#.#...#
#.#########.#.###
#...........#...#
###############E#""",
    "maze-2": """
#################
#x......#.......#
#####.#.###.###.#
#.#.#.#...#...#.#
#.#.#####.#.#####
#...#.#.........#
###.#.#.#########
#.#.........#...#
#.#.#.#########.#
#...#.#.#...#.#.#
#.#####.#.###.#.#
#.#.#...#.......#
#.#.###.#.###.#.#
#...#.#.#...#.#.#
###.#.#.#.#.#.#.#
#.........#.#.#.#
###############E#""",
    "maze-3": """
#################
#x#.....#.......#
#.#####.#######.#
#.#.#.........#.#
#.#.#.#####.###.#
#.#...#.....#...#
#.#######.#.#.###
#.#.....#.#.....#
#.###.#.#.###.###
#.#...#.....#...#
#.###.#.###.#.###
#...#.#...#.#...#
#.#####.#.#####.#
#.....#.#.#.....#
#####.###.#.#####
#.........#.....#
###############E#""",
    "maze-4": """
#################
#x..........#...#
#####.#.#.###.###
#...#.#.#.....#.#
###.#.#.#####.#.#
#...#.#.#.#...#.#
#.#.#####.#.#.#.#
#.#.......#.#...#
#######.#.#####.#
#.......#...#...#
#######.###.#.###
#.#.#...#.#.....#
#.#.###.#.#####.#
#...#...#.#...#.#
#.#.#.###.#.#.###
#.#.........#...#
###############E#""",
    "maze-5": """
#################
#x..............#
#.#.###.###.###.#
#.#...#...#.#...#
#.###.#.#####.#.#
#...#.#...#...#.#
###.###.###.#####
#.....#.#.......#
#.#.#####.#####.#
#.#.#.........#.#
#.###.#.#.###.#.#
#.#...#.#.#...#.#
###.#.#####.#.###
#...#.....#.#...#
#.#.#############
#.#.............#
###############E#""",
    "maze-6": """
#################
#x..............#
###############.#
#.....#.....#...#
#...#.#.###.#.###
#...#.#.#.#.#.#.#
#.###.#.#.#.#.#.#
#...#...#.#...#.#
###.#####.#####.#
#...#.....#.....#
#.#####.#.#.###.#
#.#.....#...#...#
#.#.#########...#
#.#.#...#.......#
#.#.#.###.#######
#...#...........#
###############E#""",
}

GRID = MazeGridConfig(rows=8, cols=8, cell_size_mm=25.0, origin_x_mm=-100.0, origin_y_mm=-100.0,
                      wall_thickness_mm=2.0, wall_height_mm=10.0, exit_marker_side_mm=15.0)
PLATE_SIZE_MM = (300.0, 300.0)
PX_PER_MM = 2.0  # the scan resolution of MazeReader, written out again so the test does not import it
BALL_DIAMETER_MM = 14.0

WALL_CHAR = "#"
START_CHAR = "x"
EXIT_CHAR = "E"

FLOOR_BGR = (25, 25, 25)  # the black plate
WALL_BGR = (235, 235, 235)  # the white walls
EXIT_HSV = (72, 198, 204)  # the green of the exit square (about #2ECC71)
# A light red ball, inside the default ball_* range of config/variables.json: as bright as a wall in grey, so only
# its colour keeps it out of the walls (the ball must not be white, green or black). Red lies on both ends of the
# hue circle, so the tests use a hue below 179 and one past 0.
BALL_HSV = (176, 125, 255)
BALL_HSV_PAST_ZERO = (3, 125, 255)
PIECE_GAP_MM = 0.5  # wall pieces meet with a small gap at the grid nodes


def maze_from_text(maze_id: str, text: str) -> MazeGrid:
    """The MazeGrid of a text layout, with the team's grid numbers; the perimeter (and its exit gap) is closed."""
    lines = text.strip().splitlines()
    rows, cols = GRID.rows, GRID.cols
    walls, start_cell = [], None
    for row in range(rows):
        row_flags = []
        for col in range(cols):
            line, char = 2 * (rows - 1 - row) + 1, 2 * col + 1
            flags = 0
            flags |= WALL_N if lines[line - 1][char] == WALL_CHAR else 0
            flags |= WALL_S if lines[line + 1][char] in (WALL_CHAR, EXIT_CHAR) else 0
            flags |= WALL_E if lines[line][char + 1] == WALL_CHAR else 0
            flags |= WALL_W if lines[line][char - 1] == WALL_CHAR else 0
            row_flags.append(flags)
            if lines[line][char] == START_CHAR:
                start_cell = (row, col)
        walls.append(tuple(row_flags))
    exit_cell = (0, (lines[-1].index(EXIT_CHAR) - 1) // 2)
    exit_x_mm = GRID.origin_x_mm + (exit_cell[1] + 0.5) * GRID.cell_size_mm
    exit_y_mm = GRID.origin_y_mm + (exit_cell[0] + 0.5) * GRID.cell_size_mm
    return MazeGrid(maze_id=maze_id, cell_size_mm=GRID.cell_size_mm, rows=rows, cols=cols,
                    origin_x_mm=GRID.origin_x_mm, origin_y_mm=GRID.origin_y_mm, walls=tuple(walls),
                    wall_thickness_mm=GRID.wall_thickness_mm, wall_height_mm=GRID.wall_height_mm,
                    start_cell=start_cell, exit_cell=exit_cell, exit_x_mm=exit_x_mm, exit_y_mm=exit_y_mm,
                    exit_radius_mm=GRID.exit_marker_side_mm / 2, ball_diameter_mm=BALL_DIAMETER_MM)


def all_mazes() -> list[MazeGrid]:
    return [maze_from_text(maze_id, text) for maze_id, text in LAYOUTS.items()]


def image_size_px() -> tuple[int, int]:
    return round(PLATE_SIZE_MM[0] * PX_PER_MM), round(PLATE_SIZE_MM[1] * PX_PER_MM)


def to_px(x_mm: float, y_mm: float) -> tuple[float, float]:
    """(column, row) in the rectified image, from the layout in BoardCalibrator.rectify's docstring."""
    column = (x_mm + PLATE_SIZE_MM[0] / 2) * PX_PER_MM - 0.5
    row = (PLATE_SIZE_MM[1] / 2 - y_mm) * PX_PER_MM - 0.5
    return column, row


def bgr_of(hsv: tuple[int, int, int]) -> tuple[int, int, int]:
    pixel = np.array([[hsv]], dtype=np.uint8)
    return tuple(int(channel) for channel in cv2.cvtColor(pixel, cv2.COLOR_HSV2BGR)[0, 0])


def scene(maze: MazeGrid, camera_height_mm: float | None = None, ball_mm: tuple[float, float] | None = None,
          exit_mm: tuple[float, float] | None = None, exit_side_mm: float | None = None,
          noise_sigma: float = 0.0, seed: int = 0, ball_hsv: tuple[int, int, int] = BALL_HSV) -> np.ndarray:
    """A rectified top-down colour image of the maze plate.

    camera_height_mm: only the white wall tops are drawn, shifted outward as a camera above the board centre
    sees them; their sides stay dark, as under a lamp above the plate (None: the walls as seen straight down).
    exit_mm / exit_side_mm move or shrink the green square (default: the maze's exit)."""
    width_px, height_px = image_size_px()
    image = np.full((height_px, width_px, 3), FLOOR_BGR, dtype=np.uint8)
    for start_mm, end_mm in inner_wall_segments(maze):
        _draw_wall(image, start_mm, end_mm, camera_height_mm)
    centre_mm = exit_mm or (maze.exit_x_mm, maze.exit_y_mm)
    _draw_square(image, centre_mm, exit_side_mm or GRID.exit_marker_side_mm, bgr_of(EXIT_HSV))
    if ball_mm is not None:
        _draw_disc(image, ball_mm, BALL_DIAMETER_MM, bgr_of(ball_hsv))
    if noise_sigma > 0:
        noise = np.random.default_rng(seed).normal(0.0, noise_sigma, image.shape)
        image = np.clip(image.astype(np.float64) + noise, 0, 255).astype(np.uint8)
    return image


def inner_wall_segments(maze: MazeGrid) -> list[tuple[tuple[float, float], tuple[float, float]]]:
    """Each inner wall as one segment per cell edge (start, end) in mm, shortened by the gap at the nodes."""
    segments = []
    size = maze.cell_size_mm
    for row in range(maze.rows):
        for col in range(maze.cols):
            x_mm, y_mm = maze.origin_x_mm + col * size, maze.origin_y_mm + row * size
            if col < maze.cols - 1 and maze.walls[row][col] & WALL_E:
                segments.append(((x_mm + size, y_mm + PIECE_GAP_MM), (x_mm + size, y_mm + size - PIECE_GAP_MM)))
            if row < maze.rows - 1 and maze.walls[row][col] & WALL_N:
                segments.append(((x_mm + PIECE_GAP_MM, y_mm + size), (x_mm + size - PIECE_GAP_MM, y_mm + size)))
    return segments


def _draw_wall(image: np.ndarray, start_mm: tuple[float, float], end_mm: tuple[float, float],
               camera_height_mm: float | None) -> None:
    """The white top of a wall, seen from above: shifted away from the board centre by the parallax."""
    half = GRID.wall_thickness_mm / 2
    is_vertical = start_mm[0] == end_mm[0]
    across_mm = start_mm[0] if is_vertical else start_mm[1]
    shift_mm = 0.0 if camera_height_mm is None else GRID.wall_height_mm * across_mm / camera_height_mm
    low, high = across_mm + shift_mm - half, across_mm + shift_mm + half
    if is_vertical:
        corners = ((low, start_mm[1]), (high, end_mm[1]))
    else:
        corners = ((start_mm[0], low), (end_mm[0], high))
    _fill_rect_mm(image, corners, WALL_BGR)


def _draw_square(image: np.ndarray, centre_mm: tuple[float, float], side_mm: float, bgr: tuple) -> None:
    half = side_mm / 2
    _fill_rect_mm(image, ((centre_mm[0] - half, centre_mm[1] - half), (centre_mm[0] + half, centre_mm[1] + half)), bgr)


def _draw_disc(image: np.ndarray, centre_mm: tuple[float, float], diameter_mm: float, bgr: tuple) -> None:
    column, row = to_px(*centre_mm)
    cv2.circle(image, (round(column), round(row)), round(diameter_mm / 2 * PX_PER_MM), bgr, thickness=cv2.FILLED)


def _fill_rect_mm(image: np.ndarray, corners_mm: tuple[tuple[float, float], tuple[float, float]], bgr: tuple) -> None:
    (x0, y0), (x1, y1) = corners_mm
    column0, row0 = to_px(min(x0, x1), max(y0, y1))
    column1, row1 = to_px(max(x0, x1), min(y0, y1))
    cv2.rectangle(image, (round(column0), round(row0)), (round(column1), round(row1)), bgr, thickness=cv2.FILLED)


class StubCalibrator:
    """What MazeReader needs of BoardCalibrator; rectify() gives back the prepared top-down image."""

    def __init__(self, is_calibrated: bool = True, camera_height_mm: float | None = None) -> None:
        self.is_calibrated = is_calibrated
        self.camera_height_mm = camera_height_mm
        self.plate_size_mm = PLATE_SIZE_MM

    def rectified_px_per_mm(self, size_px: tuple[int, int]) -> tuple[float, float]:
        return size_px[0] / PLATE_SIZE_MM[0], size_px[1] / PLATE_SIZE_MM[1]

    def rectify(self, frame: np.ndarray, size_px: tuple[int, int]) -> np.ndarray:
        assert (frame.shape[1], frame.shape[0]) == size_px, "the test image must have the scan size"
        return frame
