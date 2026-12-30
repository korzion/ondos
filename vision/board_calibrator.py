"""BoardCalibrator (C.5): finds the 4 ArUco markers and keeps the pixel -> board mapping.

The four markers sit on the corners of the maze plate, so they move with the plate: a point
mapped through the homography is a position in the board frame (D4) even when the plate is tilted.
"""
from __future__ import annotations

import math

import cv2
import numpy as np

from vision.config_file import ConfigError
from vision.vision_config import MARKER_COUNT, MarkerConfig, VisionConfig

HALF = 0.5
POINTS_PER_MARKER = 4
PIXEL_CENTRE_OFFSET = 0.5  # OpenCV pixel coordinates refer to pixel centres; the layout counts pixel areas

# OpenCV returns the corners of a marker as top-left, top-right, bottom-right, bottom-left of the
# printed marker. The markers are printed upright, so "up" is board +y and "right" is board +x.
# Each pair is the (x, y) direction of that corner from the marker centre.
MARKER_CORNER_DIRECTIONS = ((-1, 1), (1, 1), (1, -1), (-1, -1))

# C.8: when fewer than 4 markers are seen, the last homography is kept for a short time.
# STARTING VALUE (about 1 s at 30 fps), to be tuned in tests.
LAST_HOMOGRAPHY_HOLD_FRAMES = 30

# The camera height needs the focal length, which depends on the camera (D8 is open).
# STARTING VALUE until the camera is chosen; replace it with the measured field of view.
NOMINAL_HORIZONTAL_FOV_DEG = 60.0

# Maze scan (5.5): the plate counts as level below this tilt from the markers. The plate hangs on
# fishing lines, which stretch: with level servos it rests up to about 2 deg off.
PLATE_LEVEL_LIMIT_DEG = 2.5

CORNER_REFINEMENT = cv2.aruco.CORNER_REFINE_SUBPIX  # corner accuracy matters for the 3 mm target (C-R1)


class NotCalibratedError(RuntimeError):
    """There is no valid pixel -> board mapping: the markers are not (or no longer) seen."""


class BoardCalibrator:
    """Finds the ArUco markers in each frame and converts pixel positions to board positions in mm."""

    def __init__(self, config: VisionConfig) -> None:
        self._detector = _make_detector(config.marker_dictionary)
        self._board_corners_mm = {
            marker.marker_id: _board_corners_mm(marker, config.marker_size_mm) for marker in config.markers
        }
        self._plate_size_mm = (config.plate_width_mm, config.plate_height_mm)
        self._homography: np.ndarray | None = None
        self._frames_without_all_markers = 0
        self._markers_found = 0
        self._reprojection_error_mm = 0.0
        self._camera_height_mm: float | None = None
        # The last frame with all markers: its marker corners, for plate_tilt_deg.
        self._last_image_points: np.ndarray | None = None
        self._last_board_points: np.ndarray | None = None
        self._last_frame_shape: tuple | None = None
        self._flat_plate_normal: np.ndarray | None = None  # plate normal (camera frame) at calibrate(): plate flat

    @property
    def is_calibrated(self) -> bool:
        """True while the homography is valid: all markers seen now, or lost only for a short time."""
        return self._homography is not None and self._frames_without_all_markers <= LAST_HOMOGRAPHY_HOLD_FRAMES

    @property
    def markers_found(self) -> int:
        """Configured markers seen in the last frame (0-4)."""
        return self._markers_found

    @property
    def reprojection_error_mm(self) -> float:
        """Quality of the last calibrate() run; 0.0 before the first run."""
        return self._reprojection_error_mm

    @property
    def camera_height_mm(self) -> float | None:
        """Camera height from the last successful calibrate() (for the parallax correction); None before that."""
        return self._camera_height_mm

    @property
    def plate_tilt_deg(self) -> float | None:
        """Angle between the plate now and the plate at the last calibrate() (which needs the plate flat), in degrees.

        The level check of the maze scan uses it (5.5: "the plate is level, below 2.5 degrees from the markers").
        None before calibrate(). With markers lost, the value of the last frame with all of them is kept for the frames
        that is_calibrated allows, then None.

        ASSUMPTION (#117): not in the C.5 table. The plate normal comes from the homography through the 4 marker
        centres and the nominal field of view (like camera_height_mm). solvePnP on the 16 corners was not used: a
        flat target has two possible poses and the choice flips for a symmetric view. Only the change of the plate
        normal is used, so the camera mounting does not matter, and a rotation of the plate around the vertical axis
        is not a tilt.

        LIMIT: a wrong field of view scales the angle, measured = true * tan(FOV_true / 2) / tan(30 degrees). A lens
        wider than 60 degrees reads too high (safe side: a level plate may be refused), a narrower one reads too low
        (unsafe: 50 degrees reads 0.81 times). The real field of view must be put into the configuration (#117)."""
        if not self.is_calibrated or self._flat_plate_normal is None or self._last_image_points is None:
            return None
        normal = _plate_normal(self._last_frame_shape, self._last_image_points, self._last_board_points)
        if normal is None:
            return None
        cosine = float(np.dot(normal, self._flat_plate_normal))
        return math.degrees(math.acos(min(1.0, max(-1.0, cosine))))

    @property
    def is_plate_level(self) -> bool:
        """True when plate_tilt_deg is below PLATE_LEVEL_LIMIT_DEG; an unknown tilt (None) is not level.

        Since #176 MazeScanPath takes it as a callable, built in vision/__main__.py (#50 wiring):
        MazeScanPath(MazeReader(...), is_plate_level=lambda: calibrator.is_plate_level)."""
        tilt_deg = self.plate_tilt_deg
        return tilt_deg is not None and tilt_deg < PLATE_LEVEL_LIMIT_DEG

    @property
    def plate_size_mm(self) -> tuple[float, float]:
        """(width, height) of the whole plate; rectify() returns exactly this area (board frame, centre at the origin)."""
        return self._plate_size_mm

    @property
    def marker_corners_mm(self) -> tuple[np.ndarray, ...]:
        """The 4 corners of each configured marker in the board frame (mm), one (4, 2) array per marker.

        ASSUMPTION (#50): not in the C.5 table; EditDetector ignores these squares (a printed marker is no hand)."""
        return tuple(corners.copy() for corners in self._board_corners_mm.values())

    def rectified_px_per_mm(self, size_px: tuple[int, int]) -> tuple[float, float]:
        """Scale of rectify(frame, size_px): (pixels per mm along x, pixels per mm along y). Constant over the image."""
        width_mm, height_mm = self._plate_size_mm
        return size_px[0] / width_mm, size_px[1] / height_mm

    def update(self, frame: np.ndarray) -> bool:
        """Look for the markers in this frame and refresh the homography; True if it is valid."""
        self._register_markers(self._detect_markers(frame), frame.shape)
        return self.is_calibrated

    def to_board_mm(self, u_px: float, v_px: float) -> tuple[float, float]:
        """Board position (x_mm, y_mm) of an image pixel; raises NotCalibratedError without a valid homography."""
        if not self.is_calibrated:
            raise NotCalibratedError("the markers are not seen, so there is no pixel -> board mapping")
        pixel = np.array([[[u_px, v_px]]], dtype=np.float64)
        x_mm, y_mm = cv2.perspectiveTransform(pixel, self._homography)[0, 0]
        return float(x_mm), float(y_mm)

    def to_image_px(self, x_mm: float, y_mm: float) -> tuple[float, float]:
        """Image pixel (u_px, v_px) of a board position on the plate plane: the inverse of to_board_mm.

        ASSUMPTION (#52): an addition to C.5, so that OverlayRenderer can draw board positions on the camera image.
        Raises NotCalibratedError without a valid homography."""
        if not self.is_calibrated:
            raise NotCalibratedError("the markers are not seen, so there is no board -> pixel mapping")
        point = np.array([[[x_mm, y_mm]]], dtype=np.float64)
        u_px, v_px = cv2.perspectiveTransform(point, np.linalg.inv(self._homography))[0, 0]
        return float(u_px), float(v_px)

    def rectify(self, frame: np.ndarray, size_px: tuple[int, int]) -> np.ndarray:
        """The whole plate as a top-down image of size_px = (width, height), the one image EditDetector and MazeReader use.

        Layout (fixed): the image covers the plate, x_mm in [-W/2, W/2] and y_mm in [-H/2, H/2] (board frame, D4).
        The scale is constant, (sx, sy) = rectified_px_per_mm(size_px) pixels per mm. Pixel (column c, row r) covers
        x_mm from -W/2 + c / sx and y_mm down from +H/2 - r / sy, one pixel wide. Column 0 is the left edge (-x),
        row 0 is the far edge (+y). Inverse: x_mm = -W/2 + (c + 0.5) / sx, y_mm = H/2 - (r + 0.5) / sy for a pixel centre.

        ASSUMPTION (#50): not in the C.5 table; added so that EditDetector and MazeReader share one image.
        Raises NotCalibratedError without a valid homography."""
        if not self.is_calibrated:
            raise NotCalibratedError("the markers are not seen, so there is no pixel -> board mapping")
        width_mm, height_mm = self._plate_size_mm
        scale_x, scale_y = self.rectified_px_per_mm(size_px)
        board_to_image = np.array([
            [scale_x, 0.0, width_mm * HALF * scale_x - PIXEL_CENTRE_OFFSET],
            [0.0, -scale_y, height_mm * HALF * scale_y - PIXEL_CENTRE_OFFSET],
            [0.0, 0.0, 1.0],
        ])
        return cv2.warpPerspective(frame, board_to_image @ self._homography, size_px)

    def calibrate(self, frame: np.ndarray) -> tuple[float, float]:
        """calibrate_camera (plate flat): returns (reprojection_error_mm, camera_height_mm).

        Raises NotCalibratedError when not all markers are seen."""
        detected = self._detect_markers(frame)
        if len(detected) != MARKER_COUNT:
            raise NotCalibratedError(f"calibrate_camera needs {MARKER_COUNT} markers, {len(detected)} seen")
        self._register_markers(detected, frame.shape)
        image_points, board_points = self._matching_points(detected)
        self._reprojection_error_mm = _reprojection_error_mm(self._homography, image_points, board_points)
        self._camera_height_mm = _camera_height_mm(frame.shape, image_points, board_points)
        self._flat_plate_normal = _plate_normal(frame.shape, image_points, board_points)
        return self._reprojection_error_mm, self._camera_height_mm

    def _register_markers(self, detected: dict[int, np.ndarray], frame_shape: tuple) -> None:
        self._markers_found = len(detected)
        if len(detected) == MARKER_COUNT:
            image_points, board_points = self._matching_points(detected)
            self._homography, _ = cv2.findHomography(image_points, board_points)
            self._frames_without_all_markers = 0
            self._last_image_points, self._last_board_points, self._last_frame_shape = (
                image_points, board_points, frame_shape)
        else:
            self._frames_without_all_markers += 1

    def _detect_markers(self, frame: np.ndarray) -> dict[int, np.ndarray]:
        """Image corners (4 x 2) of every configured marker seen in the frame, by marker ID."""
        gray = frame if frame.ndim == 2 else cv2.cvtColor(frame, cv2.COLOR_BGR2GRAY)
        corners, ids, _ = self._detector.detectMarkers(gray)
        if ids is None:
            return {}
        seen = {int(marker_id): marker.reshape(POINTS_PER_MARKER, 2) for marker, marker_id in zip(corners, ids.flatten())}
        return {marker_id: seen[marker_id] for marker_id in self._board_corners_mm if marker_id in seen}

    def _matching_points(self, detected: dict[int, np.ndarray]) -> tuple[np.ndarray, np.ndarray]:
        """Image corners and their known board positions, in the same order (4 per marker)."""
        marker_ids = sorted(detected)
        image_points = np.vstack([detected[marker_id] for marker_id in marker_ids])
        board_points = np.vstack([self._board_corners_mm[marker_id] for marker_id in marker_ids])
        return image_points, board_points


def _make_detector(dictionary_name: str) -> cv2.aruco.ArucoDetector:
    dictionary_id = getattr(cv2.aruco, dictionary_name, None)
    if not isinstance(dictionary_id, int):
        raise ConfigError(f"marker_dictionary {dictionary_name!r} is not an OpenCV ArUco dictionary")
    parameters = cv2.aruco.DetectorParameters()
    parameters.cornerRefinementMethod = CORNER_REFINEMENT
    return cv2.aruco.ArucoDetector(cv2.aruco.getPredefinedDictionary(dictionary_id), parameters)


def _board_corners_mm(marker: MarkerConfig, marker_size_mm: float) -> np.ndarray:
    """The 4 corners of a marker in the board frame, in OpenCV's corner order."""
    half_size_mm = marker_size_mm * HALF
    return np.array(
        [[marker.centre_x_mm + x_direction * half_size_mm, marker.centre_y_mm + y_direction * half_size_mm]
         for x_direction, y_direction in MARKER_CORNER_DIRECTIONS],
        dtype=np.float64,
    )


def _reprojection_error_mm(homography: np.ndarray, image_points: np.ndarray, board_points: np.ndarray) -> float:
    """Root mean square distance between the mapped marker corners and their known board positions."""
    mapped_points = cv2.perspectiveTransform(image_points.reshape(-1, 1, 2), homography).reshape(-1, 2)
    distances_mm = np.linalg.norm(mapped_points - board_points, axis=1)
    return float(math.sqrt(np.mean(distances_mm ** 2)))


def _camera_matrix(frame_shape: tuple) -> np.ndarray:
    """Pinhole camera matrix from the nominal field of view (NOMINAL_HORIZONTAL_FOV_DEG), principal point in the centre."""
    height_px, width_px = frame_shape[:2]
    focal_px = (width_px * HALF) / math.tan(math.radians(NOMINAL_HORIZONTAL_FOV_DEG) * HALF)
    return np.array([[focal_px, 0.0, width_px * HALF], [0.0, focal_px, height_px * HALF], [0.0, 0.0, 1.0]])


def _camera_height_mm(frame_shape: tuple, image_points: np.ndarray, board_points: np.ndarray) -> float:
    """Distance of the camera from the plate, for the parallax correction (needs NOMINAL_HORIZONTAL_FOV_DEG)."""
    plate_points = np.hstack([board_points, np.zeros((len(board_points), 1))])
    is_solved, rotation_vector, translation_vector = cv2.solvePnP(
        plate_points, image_points, _camera_matrix(frame_shape), None, flags=cv2.SOLVEPNP_IPPE)
    if not is_solved:
        raise NotCalibratedError("the camera height could not be estimated from the markers")
    rotation_matrix, _ = cv2.Rodrigues(rotation_vector)
    camera_position_mm = -rotation_matrix.T @ translation_vector
    return abs(float(camera_position_mm[2, 0]))


def _plate_normal(frame_shape: tuple, image_points: np.ndarray, board_points: np.ndarray) -> np.ndarray | None:
    """The normal of the plate (board +z) in the camera frame, from the homography of the marker centres.

    Each marker has 4 corners in a row of the points; the centre of the corners is used, which averages out the
    corner noise. Returns None when the homography cannot be estimated."""
    image_centres = image_points.reshape(-1, POINTS_PER_MARKER, 2).mean(axis=1)
    board_centres = board_points.reshape(-1, POINTS_PER_MARKER, 2).mean(axis=1)
    homography, _ = cv2.findHomography(board_centres, image_centres)
    if homography is None:
        return None
    columns = np.linalg.inv(_camera_matrix(frame_shape)) @ homography
    scale = 2.0 / (np.linalg.norm(columns[:, 0]) + np.linalg.norm(columns[:, 1]))
    x_axis, y_axis = scale * columns[:, 0], scale * columns[:, 1]
    u, _, vt = np.linalg.svd(np.column_stack([x_axis, y_axis, np.cross(x_axis, y_axis)]))
    return (u @ vt)[:, 2]
