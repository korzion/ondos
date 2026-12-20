"""EditDetector (C.5): decides whether a hand is in the playfield and when the maze is still again.

It works on the small rectified copy of the frame (160 x 120, board plane) and does not scan the maze:
it only says "hand", "markers hidden" or "still long enough, a rescan is due". VisionNode starts the rescan
(MazeReader, the same scan path as read_maze), checks the plate level and exit_hidden before it, and publishes
vision/edit_state with the states 'rescanning' and 'clear' (section 5.5).

ASSUMPTIONS (the design document is frozen; see #50):
- update(frame, markers_found) keeps the C.5 signature, but returns an EditObservation (state, reason,
  is_rescan_due) instead of a bare state. The detector's own flags are never published.
- mark_scanned() and the `observation` property are additions to the C.5 table.
- An occlusion also counts as an edit: a rescan is due after it, because walls could have changed unseen.
- Start-up counts as the end of an edit: the detector starts as occluded / markers_hidden and a rescan is due
  once the markers are seen and the playfield has been still for edit_clear_time_s. 'clear' is published only
  after that rescan is valid (IF-04), so a maze changed while Vision was off is never resumed unscanned.
- A hand is a large bright blob; the black floor and thin white walls are not. A black glove is not seen.
- set_maze(maze) builds a static mask (exit marker and walls) from a MazeGrid; the ball comes to update() as
  ball_xy_mm (optional, an addition to the C.5 signature). The masked areas are ignored.
- The ArUco marker squares (marker_corners_mm, an addition to the C.5 constructor) are always ignored, with and
  without a maze: on the printed plate they sit in the corner cells, and their white border shines like a hand
  under side light. A hand over a marker still gives 'occluded' through the marker count.
- set_maze() (after a valid scan) drops the hand and the pending edit seen before it: before the first maze the
  walls are not masked and look like a hand, so that stale hand would follow read_maze with hand_present.
- The ball size comes from the maze after set_maze() and from the ball_diameter_mm variable before it.
- MAX_TILT_DEG is a named starting value in this file (Vision does not subscribe to platform/variables_spec);
  it widens the wall mask by the shift of a wall top when the plate is tilted. Moving it to the Vision
  configuration is open (#50).
"""
from __future__ import annotations

import math
from collections.abc import Callable, Sequence
from dataclasses import dataclass

import cv2
import numpy as np

from shared.bus import now_s
from shared.mazes import MazeGrid
from shared.mazes.maze_grid import WALL_E, WALL_N, WALL_S, WALL_W
from vision.vision_config import MARKER_COUNT
from vision.vision_variables import VisionVariables

STATE_CLEAR = "clear"
STATE_HAND_PRESENT = "hand_present"
STATE_OCCLUDED = "occluded"
REASON_HAND = "hand"
REASON_MARKERS_HIDDEN = "markers_hidden"

BLUR_KERNEL_PX = 3
MOTION_OPEN_KERNEL_PX = 3  # removes single noisy pixels
# A 2 mm wall is only about 1.6 px wide in the 160 x 120 copy, so walls (also moved ones) vanish when the bright
# areas are opened with this larger kernel; a hand stays. The ball (about 14 mm) stays below edit_min_area_mm2.
BLOB_OPEN_KERNEL_PX = 7
PIXEL_CENTRE_OFFSET = 0.5  # the layout of BoardCalibrator.rectify counts pixel areas, OpenCV pixel centres
HALF = 0.5

# STARTING VALUES, to be tuned on recorded play (C-T9) with the real camera and the black plate.
MOTION_LEVEL = 25  # grey-level change between two checks that counts as movement
# Brighter than the floor: skin, a white sleeve, paper (a black glove is not seen). The printed plate's floor is dark
# grey, up to about 90 under side light (demo video, 2026-12-04), and a hand is about 150-200.
FLOOR_MAX_LEVEL = 130
# The white border around the printed 18 mm marker (2.5 mm, 23 mm in all) and a little blur.
MARKER_MASK_MARGIN_MM = 3.0
STILL_MAX_AREA_MM2 = 20.0  # less moving area than this counts as still
HAND_EXIT_CHECKS = 2  # checks in a row without a hand before hand_present ends
MAX_TILT_DEG = 10.0  # plate tilt limit (platform max_tilt_deg; A.7 example and the 10 deg wedge of C-T1), only widens the wall mask
BALL_MASK_FACTOR = 1.0  # the ignored circle around the ball has this many ball diameters as radius (shadow, blur)
WALL_SIDES = ((WALL_N, (0, 1, 1, 1)), (WALL_E, (1, 0, 1, 1)), (WALL_S, (0, 0, 1, 0)), (WALL_W, (0, 0, 0, 1)))
# each side as (x0, y0, x1, y1) in cell units from the cell's origin corner: N is the top edge, E the right edge, ...


@dataclass(frozen=True)
class EditObservation:
    """What the detector sees now. is_rescan_due: a hand was there and the playfield is still again."""

    state: str
    reason: str | None
    is_rescan_due: bool


class EditDetector:
    """Detects a large bright object (a hand) in the playfield and decides when it is still again."""

    def __init__(self, variables: VisionVariables, plate_size_mm: tuple[float, float],
                 clock: Callable[[], float] = now_s, marker_corners_mm: Sequence[np.ndarray] = ()) -> None:
        """plate_size_mm: the plate that BoardCalibrator.rectify() returns (BoardCalibrator.plate_size_mm).

        marker_corners_mm: the marker squares to ignore (BoardCalibrator.marker_corners_mm)."""
        self._variables = variables
        self._plate_size_mm = plate_size_mm
        self._marker_corners_mm = tuple(marker_corners_mm)
        self._maze: MazeGrid | None = None
        self._static_masks: dict[tuple[int, int], np.ndarray] = {}
        self._clock = clock
        self._previous: np.ndarray | None = None
        self._hand_checks = 0
        self._clear_checks = 0
        self._markers_missing_frames = 0
        self._is_hand = False
        self._is_occluded = True  # until the markers are seen
        self._still_since_s: float | None = None
        self._is_edit_pending = True  # an edit has not been scanned yet (start-up counts as one)

    @property
    def observation(self) -> EditObservation:
        """The current result, also before the first frame (VisionNode publishes it at start-up)."""
        return self._observation()

    def set_maze(self, maze: MazeGrid | None) -> None:
        """The maze of the last valid scan: its exit marker and walls are ignored from now on.

        On the first maze, a 'hand' and an edit seen before it are dropped: without the wall mask the walls of the
        printed plate look like a hand, and the valid scan has just read the playfield. A real hand is seen again
        after edit_enter_frames checks. Later mazes keep them: a hand during a read_maze scan is ignored by the
        flow, so the pending edit is what asks for the rescan once the hand has gone."""
        is_first_maze = self._maze is None
        self._maze = maze
        self._static_masks = {}
        if is_first_maze:
            self._hand_checks = 0
            self._is_hand = False
            self._is_edit_pending = False

    def update(self, frame: np.ndarray, markers_found: int,
               ball_xy_mm: tuple[float, float] | None = None) -> EditObservation:
        """Check one rectified frame; markers_found is the count of BoardCalibrator for the same frame.

        ball_xy_mm: the ball position in the board frame (None: unknown); the area around it is ignored."""
        if not self._variables.get("edit_detection_enabled"):
            self._reset()
            return self._observation()
        if markers_found < MARKER_COUNT:
            self._note_missing_markers()
            return self._observation()
        self._markers_missing_frames = 0
        self._is_occluded = False
        current = _prepare(frame)
        if self._previous is not None:
            self._check_playfield(self._previous, current, self._ignored_mask(current.shape, ball_xy_mm))
        self._previous = current
        return self._observation()

    def mark_scanned(self) -> None:
        """VisionNode calls this when a rescan starts (EditStateStep.start_scan), not when it ends.

        At the start, a hand that comes back during the scan opens a new edit that the late end of the cancelled
        scan cannot clear; after a failed scan there is no rescan until the next edit (IF-04 flow, #50)."""
        self._is_edit_pending = False

    def _note_missing_markers(self) -> None:
        self._markers_missing_frames += 1
        self._previous = None  # a frame without a valid board mapping cannot be compared
        self._still_since_s = None
        if self._markers_missing_frames >= self._variables.get("occluded_frames"):
            self._is_occluded = True
            self._is_edit_pending = True  # a wall could have been changed behind the occlusion

    def _check_playfield(self, previous: np.ndarray, current: np.ndarray, ignored: np.ndarray) -> None:
        mm2_per_px = self._mm2_per_px(current)
        motion_mm2 = _area_px(_motion_mask(previous, current, ignored)) * mm2_per_px
        bright_blob_mm2 = _area_px(_bright_blob_mask(current, ignored)) * mm2_per_px
        self._update_hand(bright_blob_mm2 > self._variables.get("edit_min_area_mm2"))
        self._update_stillness(motion_mm2 < STILL_MAX_AREA_MM2 and not self._is_hand)

    def _update_hand(self, is_candidate: bool) -> None:
        if is_candidate:
            self._hand_checks += 1
            self._clear_checks = 0
            if self._hand_checks >= self._variables.get("edit_enter_frames"):
                self._is_hand = True
                self._is_edit_pending = True
        else:
            self._hand_checks = 0
            self._clear_checks += 1
            if self._clear_checks >= HAND_EXIT_CHECKS:
                self._is_hand = False

    def _update_stillness(self, is_still: bool) -> None:
        if not is_still:
            self._still_since_s = None
        elif self._still_since_s is None:
            self._still_since_s = self._clock()

    def _observation(self) -> EditObservation:
        if self._is_occluded:
            return EditObservation(STATE_OCCLUDED, REASON_MARKERS_HIDDEN, False)
        if self._is_hand:
            return EditObservation(STATE_HAND_PRESENT, REASON_HAND, False)
        return EditObservation(STATE_CLEAR, None, self._is_rescan_due())

    def _is_rescan_due(self) -> bool:
        if not self._is_edit_pending or self._still_since_s is None:
            return False
        return self._clock() - self._still_since_s >= self._variables.get("edit_clear_time_s")

    def _mm2_per_px(self, image: np.ndarray) -> float:
        height_px, width_px = image.shape
        return (self._plate_size_mm[0] / width_px) * (self._plate_size_mm[1] / height_px)

    def _ignored_mask(self, shape: tuple[int, int], ball_xy_mm: tuple[float, float] | None) -> np.ndarray:
        """Pixels to ignore: the static mask (markers, exit, walls) and a circle around the ball."""
        mask = self._static_mask(shape).copy()
        if ball_xy_mm is not None:
            diameter_mm = self._maze.ball_diameter_mm if self._maze else self._variables.get("ball_diameter_mm")
            self._fill_circle(mask, ball_xy_mm, diameter_mm * BALL_MASK_FACTOR)
        return mask

    def _static_mask(self, shape: tuple[int, int]) -> np.ndarray:
        if shape not in self._static_masks:
            mask = np.zeros(shape, np.uint8)
            for corners_mm in self._marker_corners_mm:
                self._fill_marker(mask, corners_mm)
            if self._maze is not None:
                self._draw_walls(mask, self._maze)
                self._fill_circle(mask, (self._maze.exit_x_mm, self._maze.exit_y_mm), self._maze.exit_radius_mm)
            self._static_masks[shape] = mask
        return self._static_masks[shape]

    def _draw_walls(self, mask: np.ndarray, maze: MazeGrid) -> None:
        tilt_shift_mm = 2 * maze.wall_height_mm * math.tan(math.radians(MAX_TILT_DEG))
        scale_x, scale_y = mask.shape[1] / self._plate_size_mm[0], mask.shape[0] / self._plate_size_mm[1]
        thickness_px = max(1, round((maze.wall_thickness_mm + tilt_shift_mm) * (scale_x + scale_y) * HALF))
        for row, cells in enumerate(maze.walls):
            for col, flags in enumerate(cells):
                for flag, (x0, y0, x1, y1) in WALL_SIDES:
                    if flags & flag:
                        start = self._to_pixel(mask.shape, (maze.origin_x_mm + (col + x0) * maze.cell_size_mm,
                                                            maze.origin_y_mm + (row + y0) * maze.cell_size_mm))
                        end = self._to_pixel(mask.shape, (maze.origin_x_mm + (col + x1) * maze.cell_size_mm,
                                                          maze.origin_y_mm + (row + y1) * maze.cell_size_mm))
                        cv2.line(mask, start, end, 1, thickness_px)

    def _fill_marker(self, mask: np.ndarray, corners_mm: np.ndarray) -> None:
        """The marker square with its white border; the markers are printed upright, so the square is axis-aligned."""
        low_x_mm, low_y_mm = corners_mm.min(axis=0) - MARKER_MASK_MARGIN_MM
        high_x_mm, high_y_mm = corners_mm.max(axis=0) + MARKER_MASK_MARGIN_MM
        top_left = self._to_pixel(mask.shape, (low_x_mm, high_y_mm))
        bottom_right = self._to_pixel(mask.shape, (high_x_mm, low_y_mm))
        cv2.rectangle(mask, top_left, bottom_right, 1, -1)

    def _fill_circle(self, mask: np.ndarray, centre_mm: tuple[float, float], radius_mm: float) -> None:
        scale_x, scale_y = mask.shape[1] / self._plate_size_mm[0], mask.shape[0] / self._plate_size_mm[1]
        axes = (max(1, round(radius_mm * scale_x)), max(1, round(radius_mm * scale_y)))
        cv2.ellipse(mask, self._to_pixel(mask.shape, centre_mm), axes, 0, 0, 360, 1, -1)

    def _to_pixel(self, shape: tuple[int, int], point_mm: tuple[float, float]) -> tuple[int, int]:
        """Board frame (mm) -> pixel of the rectified image (layout of BoardCalibrator.rectify)."""
        width_mm, height_mm = self._plate_size_mm
        column = (point_mm[0] + width_mm * HALF) * shape[1] / width_mm - PIXEL_CENTRE_OFFSET
        row = (height_mm * HALF - point_mm[1]) * shape[0] / height_mm - PIXEL_CENTRE_OFFSET
        return round(column), round(row)

    def _reset(self) -> None:
        self._previous = None
        self._hand_checks = self._clear_checks = self._markers_missing_frames = 0
        self._is_hand = self._is_occluded = False
        self._is_edit_pending = True  # switching detection on again counts as an unscanned edit
        self._still_since_s = None


def _prepare(frame: np.ndarray) -> np.ndarray:
    gray = frame if frame.ndim == 2 else cv2.cvtColor(frame, cv2.COLOR_BGR2GRAY)
    return cv2.GaussianBlur(gray, (BLUR_KERNEL_PX, BLUR_KERNEL_PX), 0)


def _motion_mask(previous: np.ndarray, current: np.ndarray, ignored: np.ndarray) -> np.ndarray:
    return _open((cv2.absdiff(previous, current) > MOTION_LEVEL) & (ignored == 0), MOTION_OPEN_KERNEL_PX)


def _bright_blob_mask(current: np.ndarray, ignored: np.ndarray) -> np.ndarray:
    return _open((current > FLOOR_MAX_LEVEL) & (ignored == 0), BLOB_OPEN_KERNEL_PX)


def _open(mask: np.ndarray, kernel_px: int) -> np.ndarray:
    kernel = np.ones((kernel_px, kernel_px), np.uint8)
    return cv2.morphologyEx(mask.astype(np.uint8), cv2.MORPH_OPEN, kernel)


def _area_px(mask: np.ndarray) -> int:
    return int(np.count_nonzero(mask))
