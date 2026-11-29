"""MazeReader (C.5): reads the walls and the exit of the maze plate in one frame and finds the matching maze file.

It works on the top-down image of BoardCalibrator.rectify(): the plate is black, the inner walls are white
and the exit marker is a green square. It does not decide when to scan or what to publish: that is the scan
path (MazeScanPath) and VisionNode.
"""
from __future__ import annotations

import dataclasses
import math
from dataclasses import dataclass

import cv2
import numpy as np

from shared.mazes import MazeGrid
from shared.mazes.maze_grid import WALL_E, WALL_N, WALL_S, WALL_W
from vision.board_calibrator import BoardCalibrator
from vision.vision_config import MazeGridConfig
from vision.vision_variables import VisionVariables

REASON_MARKERS_HIDDEN = "markers_hidden"
REASON_EXIT_HIDDEN = "exit_hidden"
REASON_SCAN_INVALID = "scan_invalid"
SCANNED_MAZE_ID = "scan"  # placeholder: the scan path gives every published maze its real id

SCAN_PX_PER_MM = 2.0  # resolution of the rectified image: a 2 mm wall is about 4 px wide
HALF = 0.5
PIXEL_CENTRE_OFFSET = 0.5  # the rectify() layout counts pixel areas, OpenCV pixel centres
MAX_GREY_LEVEL = 255
MAX_HUE = 179  # OpenCV hue runs 0-179; red lies on both ends

# STARTING VALUES, to be tuned on the real plate and camera (C-T3).
# ASSUMPTION (#48): the exit marker counts as hidden (ball or hand on it) when less than this part of its area is seen.
EXIT_VISIBLE_AREA_FRACTION = 0.8
EDGE_SAMPLE_FRACTION = 0.6  # the middle part of an edge is read; its ends, where wall pieces meet, are not
EDGE_MARGIN_MM = 1.0  # extra width on each side of the band read for a wall
WALL_FILL_FRACTION = 0.5  # an edge has a wall when at least this part of its length is white
MIN_WALL_GREY_LEVEL = 100  # below this nothing is a wall, also when the plate has no wall to split from the floor
# ASSUMPTION (#48): before calibrate_camera the camera height is not known; this low height gives a wide band.
FALLBACK_CAMERA_HEIGHT_MM = 300.0

EXIT_COLOUR_VARIABLES = (("exit_h_min", "exit_s_min", "exit_v_min"), ("exit_h_max", "exit_s_max", "exit_v_max"))
BALL_COLOUR_VARIABLES = (("ball_h_min", "ball_s_min", "ball_v_min"), ("ball_h_max", "ball_s_max", "ball_v_max"))


class MazeReader:
    """Scans the walls and the exit marker of the maze plate and compares the scan with the maze files."""

    def __init__(self, grid: MazeGridConfig, variables: VisionVariables, calibrator: BoardCalibrator) -> None:
        self._grid = grid
        self._variables = variables
        self._calibrator = calibrator
        self._last_failure_reason: str | None = None

    @property
    def last_failure_reason(self) -> str | None:
        """Why the last scan() gave None (an edit_state reason, IF-04); None after a valid scan.

        ASSUMPTION (#48): an addition to C.5, so that the reason reaches vision/edit_state."""
        return self._last_failure_reason

    def scan(self, frame: np.ndarray) -> MazeGrid | None:
        """The maze seen in this frame (plate level), or None with last_failure_reason set.

        The maze_id is a placeholder and start_cell is None: there is no start marker (IF-04)."""
        self._last_failure_reason = None
        if not self._calibrator.is_calibrated:
            return self._fail(REASON_MARKERS_HIDDEN)
        layout = self._layout()
        image = self._calibrator.rectify(frame, layout.size_px)
        hsv = cv2.cvtColor(image, cv2.COLOR_BGR2HSV)
        exit_mask = _colour_mask(hsv, self._variables, EXIT_COLOUR_VARIABLES)
        exit_centre_mm = self._find_exit_mm(exit_mask, layout)
        if exit_centre_mm is None:
            return self._fail(REASON_EXIT_HIDDEN)
        wall_mask = self._wall_mask(image, hsv, exit_mask, layout)
        maze = self._build_maze(self._read_walls(wall_mask, layout), exit_centre_mm)
        if maze is None or not maze.validate():
            return self._fail(REASON_SCAN_INVALID)
        return maze

    def match(self, scan: MazeGrid, files: list[MazeGrid]) -> MazeGrid | None:
        """The maze file with the same grid, walls and exit cell as the scan, or None.

        The file is returned with the scan's ball_diameter_mm, which comes from the control variable (C.7)."""
        for maze_file in files:
            if is_same_layout(scan, maze_file):
                return dataclasses.replace(maze_file, ball_diameter_mm=scan.ball_diameter_mm)
        return None

    def _fail(self, reason: str) -> None:
        self._last_failure_reason = reason
        return None

    def _layout(self) -> _RectifiedLayout:
        width_mm, height_mm = self._calibrator.plate_size_mm
        size_px = (round(width_mm * SCAN_PX_PER_MM), round(height_mm * SCAN_PX_PER_MM))
        px_per_mm_x, px_per_mm_y = self._calibrator.rectified_px_per_mm(size_px)
        return _RectifiedLayout(width_mm, height_mm, px_per_mm_x, px_per_mm_y, size_px)

    # ------------------------------------------------------------ exit
    def _find_exit_mm(self, exit_mask: np.ndarray, layout: _RectifiedLayout) -> tuple[float, float] | None:
        """Centre of the exit marker, or None when it is not (fully enough) visible."""
        contours, _ = cv2.findContours(exit_mask, cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_SIMPLE)
        if not contours:
            return None
        largest = max(contours, key=cv2.contourArea)
        moments = cv2.moments(largest)
        area_mm2 = moments["m00"] * layout.mm2_per_px
        expected_area_mm2 = self._grid.exit_marker_side_mm ** 2
        if area_mm2 < EXIT_VISIBLE_AREA_FRACTION * expected_area_mm2:
            return None
        return layout.to_mm(moments["m10"] / moments["m00"], moments["m01"] / moments["m00"])

    # ------------------------------------------------------------ walls
    def _wall_mask(self, image: np.ndarray, hsv: np.ndarray, exit_mask: np.ndarray,
                   layout: _RectifiedLayout) -> np.ndarray:
        """White pixels of the walls: bright, and not of the ball or the exit colour."""
        grey = cv2.cvtColor(image, cv2.COLOR_BGR2GRAY)
        ball_mask = _colour_mask(hsv, self._variables, BALL_COLOUR_VARIABLES)
        is_floor_or_wall = (ball_mask == 0) & (exit_mask == 0)
        return (grey > self._wall_grey_level(grey, is_floor_or_wall, layout)) & is_floor_or_wall

    def _wall_grey_level(self, grey: np.ndarray, is_floor_or_wall: np.ndarray, layout: _RectifiedLayout) -> float:
        """Grey level between the black floor and the white walls (Otsu), from the floor and wall pixels of the
        playing area only: the ball and the exit marker must not move it."""
        (left, top), (right, bottom) = self._playing_area_px(layout)
        area = (slice(top, bottom), slice(left, right))
        floor_and_walls = grey[area][is_floor_or_wall[area]].reshape(-1, 1)
        if floor_and_walls.size == 0:
            return MAX_GREY_LEVEL
        otsu_level, _ = cv2.threshold(floor_and_walls, 0, MAX_GREY_LEVEL, cv2.THRESH_BINARY + cv2.THRESH_OTSU)
        return max(otsu_level, MIN_WALL_GREY_LEVEL)

    def _playing_area_px(self, layout: _RectifiedLayout) -> tuple[tuple[int, int], tuple[int, int]]:
        grid = self._grid
        far_left = layout.to_px(grid.origin_x_mm, grid.origin_y_mm + grid.rows * grid.cell_size_mm)
        near_right = layout.to_px(grid.origin_x_mm + grid.cols * grid.cell_size_mm, grid.origin_y_mm)
        return _clipped(far_left, layout), _clipped(near_right, layout)

    def _read_walls(self, wall_mask: np.ndarray, layout: _RectifiedLayout) -> list[list[int]]:
        """Wall flags of every cell. Only the inner edges are read; the perimeter is always closed.

        ASSUMPTION (#48): the perimeter wall is black and part of the plate, so the camera cannot see it."""
        grid = self._grid
        walls = [[_border_flags(row, col, grid) for col in range(grid.cols)] for row in range(grid.rows)]
        for row in range(grid.rows):
            for col in range(grid.cols - 1):
                if self._has_wall(wall_mask, layout, self._vertical_edge(row, col + 1)):
                    walls[row][col] |= WALL_E
                    walls[row][col + 1] |= WALL_W
        for row in range(grid.rows - 1):
            for col in range(grid.cols):
                if self._has_wall(wall_mask, layout, self._horizontal_edge(row + 1, col)):
                    walls[row][col] |= WALL_N
                    walls[row + 1][col] |= WALL_S
        return walls

    def _vertical_edge(self, row: int, line: int) -> _Edge:
        """The edge on the vertical grid line `line` (x), between rows `row` and `row + 1` (y)."""
        grid = self._grid
        x_mm = grid.origin_x_mm + line * grid.cell_size_mm
        y_start_mm = grid.origin_y_mm + row * grid.cell_size_mm
        return _Edge(is_vertical=True, across_mm=x_mm, along_start_mm=y_start_mm,
                     along_end_mm=y_start_mm + grid.cell_size_mm)

    def _horizontal_edge(self, line: int, col: int) -> _Edge:
        """The edge on the horizontal grid line `line` (y), between columns `col` and `col + 1` (x)."""
        grid = self._grid
        y_mm = grid.origin_y_mm + line * grid.cell_size_mm
        x_start_mm = grid.origin_x_mm + col * grid.cell_size_mm
        return _Edge(is_vertical=False, across_mm=y_mm, along_start_mm=x_start_mm,
                     along_end_mm=x_start_mm + grid.cell_size_mm)

    def _has_wall(self, wall_mask: np.ndarray, layout: _RectifiedLayout, edge: _Edge) -> bool:
        """True when the white part along the middle of the edge's band reaches WALL_FILL_FRACTION."""
        band = wall_mask[self._band_slices(layout, edge)]
        if band.size == 0:
            return False
        white_across = band.any(axis=1) if edge.is_vertical else band.any(axis=0)
        return float(np.mean(white_across)) >= WALL_FILL_FRACTION

    def _band_slices(self, layout: _RectifiedLayout, edge: _Edge) -> tuple[slice, slice]:
        """Rows and columns of the band read for an edge: the wall seen from above, base to top, plus a margin.

        The wall top is seen further from the board centre than its base (the camera is above the centre):
        by wall_height * distance / camera_height."""
        camera_height_mm = self._calibrator.camera_height_mm or FALLBACK_CAMERA_HEIGHT_MM
        top_shift_mm = self._grid.wall_height_mm * edge.across_mm / camera_height_mm
        half_wall_mm = self._grid.wall_thickness_mm * HALF + EDGE_MARGIN_MM
        across_low_mm = min(edge.across_mm, edge.across_mm + top_shift_mm) - half_wall_mm
        across_high_mm = max(edge.across_mm, edge.across_mm + top_shift_mm) + half_wall_mm
        skipped_mm = (edge.along_end_mm - edge.along_start_mm) * (1.0 - EDGE_SAMPLE_FRACTION) * HALF
        along_low_mm, along_high_mm = edge.along_start_mm + skipped_mm, edge.along_end_mm - skipped_mm
        if edge.is_vertical:
            return layout.row_slice(along_low_mm, along_high_mm), layout.column_slice(across_low_mm, across_high_mm)
        return layout.row_slice(across_low_mm, across_high_mm), layout.column_slice(along_low_mm, along_high_mm)

    # ------------------------------------------------------------ maze
    def _build_maze(self, walls: list[list[int]], exit_centre_mm: tuple[float, float]) -> MazeGrid | None:
        """The scanned maze; None when the exit marker is outside the grid."""
        grid = self._grid
        maze = MazeGrid(
            maze_id=SCANNED_MAZE_ID,
            cell_size_mm=grid.cell_size_mm,
            rows=grid.rows,
            cols=grid.cols,
            origin_x_mm=grid.origin_x_mm,
            origin_y_mm=grid.origin_y_mm,
            walls=tuple(tuple(row_flags) for row_flags in walls),
            wall_thickness_mm=grid.wall_thickness_mm,
            wall_height_mm=grid.wall_height_mm,
            start_cell=None,
            exit_cell=(0, 0),  # set below from the exit centre, with the cell lookup of the shared helper
            exit_x_mm=exit_centre_mm[0],
            exit_y_mm=exit_centre_mm[1],
            # ASSUMPTION (#48): the exit marker is a square; its inscribed circle is the exit_radius_mm of IF-04.
            exit_radius_mm=grid.exit_marker_side_mm * HALF,
            # C.7: ball_diameter_mm is used from the next read_maze, so it is read at every scan.
            ball_diameter_mm=float(self._variables.get("ball_diameter_mm")),
        )
        exit_cell = maze.cell_of(*exit_centre_mm)
        if exit_cell is None:
            return None
        return dataclasses.replace(maze, exit_cell=exit_cell)


def is_same_layout(first: MazeGrid, second: MazeGrid) -> bool:
    """Same grid, walls and exit cell: the maze_id stays (IF-04 "unchanged walls keep the maze_id")."""
    return (first.rows, first.cols, first.cell_size_mm, first.origin_x_mm, first.origin_y_mm, first.walls,
            first.exit_cell) == (second.rows, second.cols, second.cell_size_mm, second.origin_x_mm,
                                 second.origin_y_mm, second.walls, second.exit_cell)


def _border_flags(row: int, col: int, grid: MazeGridConfig) -> int:
    flags = 0
    if row == 0:
        flags |= WALL_S
    if row == grid.rows - 1:
        flags |= WALL_N
    if col == 0:
        flags |= WALL_W
    if col == grid.cols - 1:
        flags |= WALL_E
    return flags


def _colour_mask(hsv: np.ndarray, variables: VisionVariables,
                 names: tuple[tuple[str, ...], tuple[str, ...]]) -> np.ndarray:
    """Pixels inside the HSV range of the control variables `names` (lowest names, highest names), C.7.

    ASSUMPTION (#48): a lowest hue above the highest hue is a range that wraps through 179 to 0, as red does."""
    lowest_names, highest_names = names
    lowest = np.array([variables.get(name) for name in lowest_names], dtype=np.uint8)
    highest = np.array([variables.get(name) for name in highest_names], dtype=np.uint8)
    if lowest[0] <= highest[0]:
        return cv2.inRange(hsv, lowest, highest)
    up_to_top_hue = highest.copy()
    up_to_top_hue[0] = MAX_HUE
    from_zero_hue = lowest.copy()
    from_zero_hue[0] = 0
    return cv2.inRange(hsv, lowest, up_to_top_hue) | cv2.inRange(hsv, from_zero_hue, highest)


def _clipped(point_px: tuple[float, float], layout: _RectifiedLayout) -> tuple[int, int]:
    width_px, height_px = layout.size_px
    return min(max(round(point_px[0]), 0), width_px), min(max(round(point_px[1]), 0), height_px)


@dataclass(frozen=True)
class _Edge:
    """One cell edge: the grid line it lies on (across) and where it starts and ends along that line, in mm."""

    is_vertical: bool
    across_mm: float
    along_start_mm: float
    along_end_mm: float


@dataclass(frozen=True)
class _RectifiedLayout:
    """Pixel <-> board frame of BoardCalibrator.rectify(): column 0 = -x edge, row 0 = +y edge, constant px per mm."""

    width_mm: float
    height_mm: float
    px_per_mm_x: float
    px_per_mm_y: float
    size_px: tuple[int, int]

    @property
    def mm2_per_px(self) -> float:
        return 1.0 / (self.px_per_mm_x * self.px_per_mm_y)

    def to_px(self, x_mm: float, y_mm: float) -> tuple[float, float]:
        """(column, row) of a board point, as OpenCV pixel coordinates."""
        column = (x_mm + self.width_mm * HALF) * self.px_per_mm_x - PIXEL_CENTRE_OFFSET
        row = (self.height_mm * HALF - y_mm) * self.px_per_mm_y - PIXEL_CENTRE_OFFSET
        return column, row

    def to_mm(self, column: float, row: float) -> tuple[float, float]:
        """Board point of an OpenCV pixel coordinate (column, row)."""
        x_mm = -self.width_mm * HALF + (column + PIXEL_CENTRE_OFFSET) / self.px_per_mm_x
        y_mm = self.height_mm * HALF - (row + PIXEL_CENTRE_OFFSET) / self.px_per_mm_y
        return x_mm, y_mm

    def column_slice(self, low_x_mm: float, high_x_mm: float) -> slice:
        """Columns whose centres lie between two x values."""
        first, last = self.to_px(low_x_mm, 0.0)[0], self.to_px(high_x_mm, 0.0)[0]
        return slice(max(math.ceil(first), 0), max(math.floor(last) + 1, 0))

    def row_slice(self, low_y_mm: float, high_y_mm: float) -> slice:
        """Rows whose centres lie between two y values (row numbers grow towards -y)."""
        first, last = self.to_px(0.0, high_y_mm)[1], self.to_px(0.0, low_y_mm)[1]
        return slice(max(math.ceil(first), 0), max(math.floor(last) + 1, 0))
