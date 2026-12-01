"""Synthetic camera frames of a maze plate: the plate of maze_layouts.scene() and the 4 ArUco markers, as a camera
above the plate sees them, under a given light.

maze_layouts.scene() gives the rectified top-down image that MazeReader reads; this file puts it into a whole camera
frame, so BoardCalibrator, MazeReader and VisionNode run on it as on a real frame (C-T3 in run_test.py). A hand can be
drawn over the plate (C-T5, C-T8).
"""
from __future__ import annotations

import math
from dataclasses import dataclass

import cv2
import numpy as np

from shared.mazes import MazeGrid
from vision.tests import maze_layouts
from vision.vision_config import MarkerConfig, VisionConfig

TABLE_GREY = 90  # the table around the plate
MARKER_IMAGE_PX = 120
QUIET_ZONE_FRACTION = 0.3  # the white paper around a printed marker, as a share of half its side
PIXEL_CENTRE_OFFSET = 0.5  # warpPerspective counts pixel centres
MAX_LEVEL = 255
DEFAULT_PX_PER_MM = 1.4  # the plate with its markers fills most of a 640 x 480 frame
HALF = 0.5


@dataclass(frozen=True)
class CameraPose:
    """Where the plate is in the frame: the shift of its centre from the frame centre, its turn around the camera
    axis, and a small perspective as from a camera that is not exactly above the plate centre (w = 1 + p * y_mm)."""

    shift_x_px: float = 0.0
    shift_y_px: float = 0.0
    rotation_deg: float = 0.0
    perspective_per_mm: float = 0.0
    px_per_mm: float = DEFAULT_PX_PER_MM


@dataclass(frozen=True)
class Lighting:
    """Brightness (gain, offset), camera noise and focus blur of a frame; the noise follows the seed."""

    gain: float = 1.0
    offset: float = 0.0
    noise_sigma: float = 0.0
    blur_sigma_px: float = 0.0
    seed: int = 0


def camera_frame(maze: MazeGrid, config: VisionConfig, pose: CameraPose = CameraPose(),
                 lighting: Lighting = Lighting(), ball_mm: tuple[float, float] | None = None) -> np.ndarray:
    """A BGR camera frame of the plate with this maze (and the ball, when ball_mm is given)."""
    board_to_pixel = board_to_pixel_matrix(config, pose)
    size_px = (config.frame_width_px, config.frame_height_px)
    frame = np.full((size_px[1], size_px[0], 3), TABLE_GREY, dtype=np.uint8)
    plate = maze_layouts.scene(maze, ball_mm=ball_mm)
    _paste(frame, plate, board_to_pixel @ _rectified_to_board())
    for marker in config.markers:
        _draw_marker(frame, config, marker, board_to_pixel)
    return apply_lighting(frame, lighting)


def board_to_pixel_matrix(config: VisionConfig, pose: CameraPose) -> np.ndarray:
    """Board mm -> frame pixels: board +x to the right and +y up in the frame, the plate centre at the frame centre
    plus the shift, turned by rotation_deg, with the perspective of the pose."""
    turn = math.radians(pose.rotation_deg)
    scale = pose.px_per_mm
    centre_x_px = config.frame_width_px * HALF + pose.shift_x_px
    centre_y_px = config.frame_height_px * HALF + pose.shift_y_px
    similarity = np.array([[scale * math.cos(turn), scale * math.sin(turn), centre_x_px],
                           [scale * math.sin(turn), -scale * math.cos(turn), centre_y_px],
                           [0.0, 0.0, 1.0]])
    perspective = np.array([[1.0, 0.0, 0.0], [0.0, 1.0, 0.0], [0.0, pose.perspective_per_mm, 1.0]])
    return similarity @ perspective


def _rectified_to_board() -> np.ndarray:
    """Pixels of maze_layouts.scene() -> board mm (the inverse of maze_layouts.to_px)."""
    mm_per_px = 1.0 / maze_layouts.PX_PER_MM
    width_mm, height_mm = maze_layouts.PLATE_SIZE_MM
    return np.array([[mm_per_px, 0.0, (PIXEL_CENTRE_OFFSET * mm_per_px) - width_mm * HALF],
                     [0.0, -mm_per_px, height_mm * HALF - PIXEL_CENTRE_OFFSET * mm_per_px],
                     [0.0, 0.0, 1.0]])


def _paste(frame: np.ndarray, image: np.ndarray, image_to_frame: np.ndarray) -> None:
    """Draw the image into the frame where the matrix puts it."""
    size_px = (frame.shape[1], frame.shape[0])
    warped = cv2.warpPerspective(image, image_to_frame, size_px, flags=cv2.INTER_LINEAR)
    covered = cv2.warpPerspective(np.full(image.shape[:2], MAX_LEVEL, dtype=np.uint8), image_to_frame, size_px)
    frame[covered > 0] = warped[covered > 0]


def _draw_marker(frame: np.ndarray, config: VisionConfig, marker: MarkerConfig, board_to_pixel: np.ndarray) -> None:
    """A printed marker: its white paper margin, then the marker on it."""
    dictionary = cv2.aruco.getPredefinedDictionary(getattr(cv2.aruco, config.marker_dictionary))
    marker_image = cv2.cvtColor(cv2.aruco.generateImageMarker(dictionary, marker.marker_id, MARKER_IMAGE_PX),
                                cv2.COLOR_GRAY2BGR)
    paper = np.full_like(marker_image, MAX_LEVEL)
    half_mm = config.marker_size_mm * HALF
    for image, half_side_mm in ((paper, half_mm * (1.0 + QUIET_ZONE_FRACTION)), (marker_image, half_mm)):
        _paste(frame, image, board_to_pixel @ _square_to_board(marker, half_side_mm))


def _square_to_board(marker: MarkerConfig, half_side_mm: float) -> np.ndarray:
    """Pixels of a MARKER_IMAGE_PX square image -> board mm of a square of this half side at the marker centre;
    the top of the image faces +y."""
    source = np.array([[0, 0], [MARKER_IMAGE_PX, 0], [MARKER_IMAGE_PX, MARKER_IMAGE_PX], [0, MARKER_IMAGE_PX]],
                      dtype=np.float32) - PIXEL_CENTRE_OFFSET
    x_mm, y_mm = marker.centre_x_mm, marker.centre_y_mm
    board = np.array([[x_mm - half_side_mm, y_mm + half_side_mm], [x_mm + half_side_mm, y_mm + half_side_mm],
                      [x_mm + half_side_mm, y_mm - half_side_mm], [x_mm - half_side_mm, y_mm - half_side_mm]],
                     dtype=np.float32)
    return cv2.getPerspectiveTransform(source, board)


def apply_lighting(frame: np.ndarray, lighting: Lighting) -> np.ndarray:
    """The frame under this light: gain and offset, camera noise, then focus blur. camera_frame() applies it; a test
    that draws more on a frame (a hand) makes the frame with Lighting() and applies its light afterwards."""
    levels = frame.astype(np.float64) * lighting.gain + lighting.offset
    if lighting.noise_sigma > 0:
        levels += np.random.default_rng(lighting.seed).normal(0.0, lighting.noise_sigma, levels.shape)
    lit = np.clip(levels, 0, MAX_LEVEL).astype(np.uint8)
    if lighting.blur_sigma_px > 0:
        lit = cv2.GaussianBlur(lit, (0, 0), lighting.blur_sigma_px)
    return lit


# ------------------------------------------------------------ a hand over the plate (C-T5, C-T8)
# The hand seen from above, in board mm around the palm centre: the palm, four fingers towards -x and the arm towards
# +x (it comes in from the right edge of the plate).
HAND_PALM_HALF_LENGTH_MM = 45.0
HAND_PALM_HALF_WIDTH_MM = 50.0
HAND_FINGER_COUNT = 4
HAND_FINGER_WIDTH_MM = 16.0
HAND_FINGER_LENGTH_MM = 65.0
HAND_FINGER_ROOT_FRACTION = 0.6  # the fingers start this part of the palm half length away from the palm centre
HAND_ARM_HALF_WIDTH_MM = 30.0
HAND_ARM_LENGTH_MM = 250.0  # past the plate edge
# how far the fingertips reach towards -x from the palm centre
HAND_REACH_MM = HAND_FINGER_ROOT_FRACTION * HAND_PALM_HALF_LENGTH_MM + HAND_FINGER_LENGTH_MM
OUTLINE_POINTS = 32  # a round outline (palm, ball) is drawn as a polygon, so it is projected like the plate
FULL_TURN_RAD = 2 * math.pi


def outline_mm(centre_mm: tuple[float, float], half_x_mm: float, half_y_mm: float) -> np.ndarray:
    """An ellipse around centre_mm as a polygon of board points."""
    angles = np.linspace(0.0, FULL_TURN_RAD, OUTLINE_POINTS, endpoint=False)
    return np.stack([centre_mm[0] + half_x_mm * np.cos(angles), centre_mm[1] + half_y_mm * np.sin(angles)], axis=1)


def hand_polygons_mm(centre_mm: tuple[float, float]) -> list[np.ndarray]:
    """The polygons of the hand (palm, fingers, arm) with the palm centre at centre_mm."""
    x_mm, y_mm = centre_mm
    finger_right_mm = x_mm - HAND_FINGER_ROOT_FRACTION * HAND_PALM_HALF_LENGTH_MM
    finger_step_mm = 2 * HAND_PALM_HALF_WIDTH_MM / HAND_FINGER_COUNT
    fingers = []
    for finger in range(HAND_FINGER_COUNT):
        finger_centre_y_mm = y_mm - HAND_PALM_HALF_WIDTH_MM + (finger + HALF) * finger_step_mm
        fingers.append(_box_mm(finger_right_mm - HAND_FINGER_LENGTH_MM, finger_right_mm,
                               finger_centre_y_mm - HAND_FINGER_WIDTH_MM * HALF,
                               finger_centre_y_mm + HAND_FINGER_WIDTH_MM * HALF))
    arm = _box_mm(x_mm, x_mm + HAND_ARM_LENGTH_MM, y_mm - HAND_ARM_HALF_WIDTH_MM, y_mm + HAND_ARM_HALF_WIDTH_MM)
    return [outline_mm(centre_mm, HAND_PALM_HALF_LENGTH_MM, HAND_PALM_HALF_WIDTH_MM), *fingers, arm]


def polygon_mask(polygons_mm: list[np.ndarray], config: VisionConfig, frame_shape: tuple[int, ...],
                 pose: CameraPose = CameraPose()) -> np.ndarray:
    """The frame pixels (1) that the board polygons cover."""
    board_to_pixel = board_to_pixel_matrix(config, pose)
    mask = np.zeros(frame_shape[:2], dtype=np.uint8)
    for polygon_mm in polygons_mm:
        polygon_px = cv2.perspectiveTransform(polygon_mm.reshape(1, -1, 2).astype(np.float64), board_to_pixel)
        cv2.fillPoly(mask, [np.round(polygon_px[0]).astype(np.int32)], 1)
    return mask


def _box_mm(left_mm: float, right_mm: float, bottom_mm: float, top_mm: float) -> np.ndarray:
    return np.array([[left_mm, bottom_mm], [right_mm, bottom_mm], [right_mm, top_mm], [left_mm, top_mm]])
