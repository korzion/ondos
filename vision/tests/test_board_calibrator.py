"""Unit tests for BoardCalibrator, on synthetic frames: the 4 markers drawn through a known plate -> image mapping."""
from __future__ import annotations

import json
import math
from dataclasses import replace

import cv2
import numpy as np
import pytest

import vision.__main__ as vision_main

from vision.board_calibrator import (
    LAST_HOMOGRAPHY_HOLD_FRAMES,
    NOMINAL_HORIZONTAL_FOV_DEG,
    BoardCalibrator,
    NotCalibratedError,
)
from vision.vision_config import DEFAULT_CONFIG_PATH, VisionConfig, load_vision_config

FRAME_WIDTH_PX = 640
FRAME_HEIGHT_PX = 480
PIXELS_PER_MM = 1.4
MARKER_PIXEL_SIZE = 100
WHITE = 255
POINT_TOLERANCE_MM = 0.2  # to_board_mm on a synthetic frame (the drawing itself is exact to about 0.03 mm)
REPROJECTION_TOLERANCE_MM = 0.5  # corner detection on the small synthetic markers is good to about 0.3 px
PIXEL_CENTRE_OFFSET = 0.5
HEIGHT_TOLERANCE_MM = 15.0


@pytest.fixture(scope="module")
def config() -> VisionConfig:
    return load_vision_config()


def board_to_pixel_matrix(offset_px: tuple[float, float] = (0.0, 0.0)) -> np.ndarray:
    """Top-down view: board +x is image right, board +y is image up, the board centre is the image centre."""
    return np.array([
        [PIXELS_PER_MM, 0.0, FRAME_WIDTH_PX / 2 + offset_px[0]],
        [0.0, -PIXELS_PER_MM, FRAME_HEIGHT_PX / 2 + offset_px[1]],
        [0.0, 0.0, 1.0],
    ])


def draw_frame(config: VisionConfig, board_to_pixel: np.ndarray, hidden_ids: tuple[int, ...] = ()) -> np.ndarray:
    """A grey frame with the configured markers drawn where board_to_pixel puts them."""
    dictionary = cv2.aruco.getPredefinedDictionary(getattr(cv2.aruco, config.marker_dictionary))
    frame = np.full((FRAME_HEIGHT_PX, FRAME_WIDTH_PX), 128, dtype=np.uint8)
    half_mm = config.marker_size_mm / 2
    for marker in config.markers:
        if marker.marker_id in hidden_ids:
            continue
        image = cv2.aruco.generateImageMarker(dictionary, marker.marker_id, MARKER_PIXEL_SIZE)
        # warpPerspective counts pixel centres: the marker image spans -0.5 .. MARKER_PIXEL_SIZE - 0.5
        source = np.array([[0, 0], [MARKER_PIXEL_SIZE, 0], [MARKER_PIXEL_SIZE, MARKER_PIXEL_SIZE],
                           [0, MARKER_PIXEL_SIZE]], dtype=np.float32) - PIXEL_CENTRE_OFFSET
        board = np.array([[marker.centre_x_mm - half_mm, marker.centre_y_mm + half_mm],
                          [marker.centre_x_mm + half_mm, marker.centre_y_mm + half_mm],
                          [marker.centre_x_mm + half_mm, marker.centre_y_mm - half_mm],
                          [marker.centre_x_mm - half_mm, marker.centre_y_mm - half_mm]], dtype=np.float32)
        target = cv2.perspectiveTransform(board.reshape(-1, 1, 2), board_to_pixel).reshape(-1, 2)
        warp = cv2.getPerspectiveTransform(source, target.astype(np.float32))
        warped = cv2.warpPerspective(image, warp, (FRAME_WIDTH_PX, FRAME_HEIGHT_PX))
        mask = cv2.warpPerspective(np.full_like(image, WHITE), warp, (FRAME_WIDTH_PX, FRAME_HEIGHT_PX))
        frame[mask > 0] = warped[mask > 0]
    return frame


def pixel_of(board_to_pixel: np.ndarray, x_mm: float, y_mm: float) -> tuple[float, float]:
    u_px, v_px = cv2.perspectiveTransform(np.array([[[x_mm, y_mm]]], dtype=np.float64), board_to_pixel)[0, 0]
    return float(u_px), float(v_px)


def test_not_calibrated_before_any_frame(config):
    calibrator = BoardCalibrator(config)
    assert calibrator.is_calibrated is False and calibrator.markers_found == 0
    with pytest.raises(NotCalibratedError):
        calibrator.to_board_mm(10.0, 10.0)


def test_update_finds_all_markers(config):
    calibrator = BoardCalibrator(config)
    assert calibrator.update(draw_frame(config, board_to_pixel_matrix())) is True
    assert calibrator.markers_found == 4


def test_to_board_mm_inverts_the_known_mapping(config):
    matrix = board_to_pixel_matrix()
    calibrator = BoardCalibrator(config)
    calibrator.update(draw_frame(config, matrix))
    for x_mm, y_mm in [(0.0, 0.0), (50.0, -30.0), (-100.0, 80.0)]:
        got_x_mm, got_y_mm = calibrator.to_board_mm(*pixel_of(matrix, x_mm, y_mm))
        assert got_x_mm == pytest.approx(x_mm, abs=POINT_TOLERANCE_MM)
        assert got_y_mm == pytest.approx(y_mm, abs=POINT_TOLERANCE_MM)


def test_homography_follows_a_moved_plate(config):
    matrix = board_to_pixel_matrix(offset_px=(25.0, -15.0))
    calibrator = BoardCalibrator(config)
    calibrator.update(draw_frame(config, matrix))
    got_x_mm, got_y_mm = calibrator.to_board_mm(*pixel_of(matrix, 40.0, 20.0))
    assert (got_x_mm, got_y_mm) == pytest.approx((40.0, 20.0), abs=POINT_TOLERANCE_MM)


def test_last_homography_is_kept_briefly_then_dropped(config):
    matrix = board_to_pixel_matrix()
    calibrator = BoardCalibrator(config)
    calibrator.update(draw_frame(config, matrix))
    hidden = draw_frame(config, matrix, hidden_ids=(config.markers[0].marker_id,))
    for _ in range(LAST_HOMOGRAPHY_HOLD_FRAMES):
        assert calibrator.update(hidden) is True
    assert calibrator.markers_found == 3
    assert calibrator.update(hidden) is False
    with pytest.raises(NotCalibratedError):
        calibrator.to_board_mm(0.0, 0.0)


def test_markers_coming_back_restores_calibration(config):
    matrix = board_to_pixel_matrix()
    calibrator = BoardCalibrator(config)
    empty = np.full((FRAME_HEIGHT_PX, FRAME_WIDTH_PX), 128, dtype=np.uint8)
    for _ in range(LAST_HOMOGRAPHY_HOLD_FRAMES + 2):
        calibrator.update(empty)
    assert calibrator.is_calibrated is False
    assert calibrator.update(draw_frame(config, matrix)) is True


def test_calibrate_reports_a_small_error(config):
    calibrator = BoardCalibrator(config)
    error_mm, _ = calibrator.calibrate(draw_frame(config, board_to_pixel_matrix()))
    assert error_mm < REPROJECTION_TOLERANCE_MM
    assert calibrator.reprojection_error_mm == error_mm


def test_calibrate_needs_all_markers(config):
    frame = draw_frame(config, board_to_pixel_matrix(), hidden_ids=(config.markers[0].marker_id,))
    with pytest.raises(NotCalibratedError):
        BoardCalibrator(config).calibrate(frame)


def test_calibrate_measures_the_camera_height(config):
    """Pinhole camera: scale = focal / height, so the height is what produces PIXELS_PER_MM."""
    focal_px = (FRAME_WIDTH_PX / 2) / np.tan(np.radians(NOMINAL_HORIZONTAL_FOV_DEG) / 2)
    expected_height_mm = focal_px / PIXELS_PER_MM
    _, height_mm = BoardCalibrator(config).calibrate(draw_frame(config, board_to_pixel_matrix()))
    assert height_mm == pytest.approx(expected_height_mm, abs=HEIGHT_TOLERANCE_MM)


def test_colour_frames_are_accepted(config):
    gray = draw_frame(config, board_to_pixel_matrix())
    assert BoardCalibrator(config).update(cv2.cvtColor(gray, cv2.COLOR_GRAY2BGR)) is True


def test_camera_height_is_kept_by_the_calibrator(config):
    calibrator = BoardCalibrator(config)
    assert calibrator.camera_height_mm is None
    _, height_mm = calibrator.calibrate(draw_frame(config, board_to_pixel_matrix()))
    assert calibrator.camera_height_mm == height_mm


def test_failed_calibrate_keeps_no_camera_height(config):
    calibrator = BoardCalibrator(config)
    frame = draw_frame(config, board_to_pixel_matrix(), hidden_ids=(config.markers[0].marker_id,))
    with pytest.raises(NotCalibratedError):
        calibrator.calibrate(frame)
    assert calibrator.camera_height_mm is None


def test_marker_size_from_the_config_reaches_the_calibrator(config):
    """The calibrator takes marker_size_mm from its config: a frame drawn with other markers needs that config."""
    big_config = replace(config, marker_size_mm=config.marker_size_mm * 1.5)
    frame = draw_frame(big_config, board_to_pixel_matrix())
    error_mm, _ = BoardCalibrator(big_config).calibrate(frame)
    wrong_error_mm, _ = BoardCalibrator(config).calibrate(frame)
    assert error_mm < REPROJECTION_TOLERANCE_MM < wrong_error_mm


def test_main_gives_the_maze_scan_the_level_check_of_the_calibrator(monkeypatch):
    """The scan path asks calibrator.is_plate_level (5.5: the plate is level, below 2.5 degrees)."""
    created = []

    class FakeNode:
        def __init__(self, variables, grabber, bus, calibrator, maze_scan_path=None, **parts):  # clip_dir, overlay, …
            created.append((calibrator, maze_scan_path))

        def run(self):
            pass

    monkeypatch.setattr(vision_main, "VisionNode", FakeNode)
    monkeypatch.setattr(vision_main, "Bus", lambda *args: None)
    assert vision_main.main([]) == 0
    calibrator, maze_scan_path = created[0]
    assert maze_scan_path._plate_is_level() is False  # not calibrated: the tilt is unknown, so it is not level
    calibrator.calibrate(draw_frame(load_vision_config(), board_to_pixel_matrix()))
    assert maze_scan_path._plate_is_level() is True


def test_main_builds_the_calibrator_from_the_config_argument(tmp_path, monkeypatch, config):
    """python -m vision --config FILE must use FILE for the calibrator, not the default file."""
    other = json.loads(DEFAULT_CONFIG_PATH.read_text(encoding="utf-8"))
    other["marker_size_mm"] = config.marker_size_mm * 1.5
    config_file = tmp_path / "other_config.json"
    config_file.write_text(json.dumps(other), encoding="utf-8")
    created = []

    class FakeNode:
        def __init__(self, variables, grabber, bus, calibrator, **parts):  # clip_dir, scan path, overlay, …
            created.append(calibrator)

        def run(self):
            pass

    monkeypatch.setattr(vision_main, "VisionNode", FakeNode)
    monkeypatch.setattr(vision_main, "Bus", lambda *args: None)
    assert vision_main.main(["--config", str(config_file)]) == 0
    other_config = load_vision_config(config_file)
    frame = draw_frame(other_config, board_to_pixel_matrix())
    error_mm, _ = created[0].calibrate(frame)
    assert error_mm < REPROJECTION_TOLERANCE_MM


def test_rectify_scale_is_constant_and_covers_the_whole_plate(config):
    calibrator = BoardCalibrator(config)
    assert calibrator.plate_size_mm == (config.plate_width_mm, config.plate_height_mm)
    scale_x, scale_y = calibrator.rectified_px_per_mm((160, 120))
    assert scale_x * config.plate_width_mm == pytest.approx(160)
    assert scale_y * config.plate_height_mm == pytest.approx(120)


def test_marker_corners_are_the_configured_squares(config):
    calibrator = BoardCalibrator(config)
    half_mm = config.marker_size_mm / 2
    for marker, corners_mm in zip(config.markers, calibrator.marker_corners_mm):
        assert corners_mm.shape == (4, 2)
        assert corners_mm[:, 0].min() == pytest.approx(marker.centre_x_mm - half_mm)
        assert corners_mm[:, 0].max() == pytest.approx(marker.centre_x_mm + half_mm)
        assert corners_mm[:, 1].min() == pytest.approx(marker.centre_y_mm - half_mm)
        assert corners_mm[:, 1].max() == pytest.approx(marker.centre_y_mm + half_mm)


def test_rectify_puts_board_points_where_the_layout_says(config):
    """Column 0 = left edge (-x), row 0 = far edge (+y), constant px per mm over the whole plate."""
    matrix = board_to_pixel_matrix()
    frame = draw_frame(config, matrix)
    calibrator = BoardCalibrator(config)
    calibrator.update(frame)
    width_mm, height_mm = calibrator.plate_size_mm
    size_px = (400, 300)
    scale_x, scale_y = calibrator.rectified_px_per_mm(size_px)
    baseline = calibrator.rectify(frame, size_px)
    assert baseline.shape == (size_px[1], size_px[0])
    for x_mm, y_mm in [(0.0, 0.0), (40.0, 30.0), (-60.0, -20.0), (-90.0, 90.0)]:
        u_px, v_px = pixel_of(matrix, x_mm, y_mm)
        painted = frame.copy()
        cv2.circle(painted, (round(u_px), round(v_px)), 3, WHITE, -1)
        dot = cv2.absdiff(calibrator.rectify(painted, size_px), baseline)  # the markers are white in places too
        row_px, column_px = np.unravel_index(np.argmax(cv2.GaussianBlur(dot, (5, 5), 0)), dot.shape)
        assert (column_px + 0.5) / scale_x - width_mm / 2 == pytest.approx(x_mm, abs=3.0)
        assert height_mm / 2 - (row_px + 0.5) / scale_y == pytest.approx(y_mm, abs=3.0)


def test_rectify_needs_a_valid_homography(config):
    with pytest.raises(NotCalibratedError):
        BoardCalibrator(config).rectify(np.zeros((FRAME_HEIGHT_PX, FRAME_WIDTH_PX), np.uint8), (160, 120))


# ------------------------------------------------------------------ plate_tilt_deg
CAMERA_HEIGHT_MM = 400.0
FOCAL_PX = PIXELS_PER_MM * CAMERA_HEIGHT_MM  # 560 px: about the nominal field of view of 60 degrees
TILT_TOLERANCE_DEG = 0.5  # exact synthetic frames; the level limit of the maze scan is 2.5 degrees (5.5)


def rotation_matrix(tilt_x_deg: float, tilt_y_deg: float, yaw_deg: float = 0.0) -> np.ndarray:
    """Plate rotation: tilt around the board x axis, then around the y axis, then around the vertical axis."""
    ax, ay, az = (math.radians(angle) for angle in (tilt_x_deg, tilt_y_deg, yaw_deg))
    rot_x = np.array([[1, 0, 0], [0, math.cos(ax), -math.sin(ax)], [0, math.sin(ax), math.cos(ax)]])
    rot_y = np.array([[math.cos(ay), 0, math.sin(ay)], [0, 1, 0], [-math.sin(ay), 0, math.cos(ay)]])
    rot_z = np.array([[math.cos(az), -math.sin(az), 0], [math.sin(az), math.cos(az), 0], [0, 0, 1]])
    return rot_z @ rot_y @ rot_x


def tilted_board_to_pixel(tilt_x_deg: float = 0.0, tilt_y_deg: float = 0.0, yaw_deg: float = 0.0,
                          shift_mm: tuple[float, float] = (0.0, 0.0), focal_px: float = FOCAL_PX) -> np.ndarray:
    """Pinhole camera CAMERA_HEIGHT_MM above the plate centre, looking straight down; the plate is rotated about its
    centre. Board +y is image up (as in board_to_pixel_matrix)."""
    plate = rotation_matrix(tilt_x_deg, tilt_y_deg, yaw_deg)
    to_camera = np.diag([1.0, -1.0, -1.0]) @ plate  # camera x right, y down, z forward (down onto the plate)
    translation = np.array([shift_mm[0], -shift_mm[1], CAMERA_HEIGHT_MM])
    camera_matrix = np.array([[focal_px, 0.0, FRAME_WIDTH_PX / 2], [0.0, focal_px, FRAME_HEIGHT_PX / 2], [0.0, 0.0, 1.0]])
    matrix = camera_matrix @ np.column_stack([to_camera[:, 0], to_camera[:, 1], translation])
    return matrix / matrix[2, 2]


def true_tilt_deg(tilt_x_deg: float, tilt_y_deg: float) -> float:
    """The angle between the plate normal and the vertical."""
    return math.degrees(math.acos(rotation_matrix(tilt_x_deg, tilt_y_deg)[2, 2]))


def calibrated_on_flat_plate(config: VisionConfig, **flat_view) -> BoardCalibrator:
    calibrator = BoardCalibrator(config)
    calibrator.calibrate(draw_frame(config, tilted_board_to_pixel(**flat_view)))
    return calibrator


def test_the_tilted_camera_model_matches_the_flat_top_down_view():
    assert tilted_board_to_pixel() == pytest.approx(board_to_pixel_matrix(), abs=1e-9)


def test_plate_tilt_is_none_before_calibrate(config):
    calibrator = BoardCalibrator(config)
    assert calibrator.plate_tilt_deg is None
    calibrator.update(draw_frame(config, tilted_board_to_pixel()))
    assert calibrator.plate_tilt_deg is None  # update() alone has no flat reference


def test_plate_tilt_is_zero_on_the_flat_plate(config):
    calibrator = calibrated_on_flat_plate(config)
    assert calibrator.plate_tilt_deg == pytest.approx(0.0, abs=0.1)
    calibrator.update(draw_frame(config, tilted_board_to_pixel()))
    assert calibrator.plate_tilt_deg == pytest.approx(0.0, abs=0.1)


@pytest.mark.parametrize("tilt_x_deg, tilt_y_deg", [
    (1.0, 0.0), (0.0, 1.0), (3.0, 0.0), (0.0, -3.0), (-5.0, 0.0), (0.0, 5.0), (10.0, 0.0), (0.0, -10.0),
    (4.0, 4.0), (-6.0, 6.0), (7.0, -2.0),
])
def test_plate_tilt_follows_the_real_tilt(config, tilt_x_deg, tilt_y_deg):
    calibrator = calibrated_on_flat_plate(config)
    calibrator.update(draw_frame(config, tilted_board_to_pixel(tilt_x_deg, tilt_y_deg)))
    assert calibrator.plate_tilt_deg == pytest.approx(true_tilt_deg(tilt_x_deg, tilt_y_deg), abs=TILT_TOLERANCE_DEG)


def test_a_turned_or_moved_flat_plate_is_not_tilted(config):
    calibrator = calibrated_on_flat_plate(config)
    calibrator.update(draw_frame(config, tilted_board_to_pixel(yaw_deg=30.0, shift_mm=(30.0, -20.0))))
    assert calibrator.plate_tilt_deg == pytest.approx(0.0, abs=TILT_TOLERANCE_DEG)


def test_plate_tilt_works_when_the_plate_is_off_the_camera_axis(config):
    calibrator = calibrated_on_flat_plate(config, shift_mm=(15.0, 10.0))
    calibrator.update(draw_frame(config, tilted_board_to_pixel(5.0, 0.0, shift_mm=(15.0, 10.0))))
    assert calibrator.plate_tilt_deg == pytest.approx(true_tilt_deg(5.0, 0.0), abs=TILT_TOLERANCE_DEG)


@pytest.mark.parametrize("focal_factor", [1.12, 0.9])
def test_a_wrong_field_of_view_scales_the_tilt_by_the_known_ratio(config, focal_factor):
    """Measured = true * tan(FOV_true / 2) / tan(30 degrees): a narrower lens reads too low (the unsafe side)."""
    other_focal_px = FOCAL_PX * focal_factor
    true_half_fov_rad = math.atan(FRAME_WIDTH_PX / 2 / other_focal_px)
    ratio = math.tan(true_half_fov_rad) / math.tan(math.radians(30.0))
    calibrator = calibrated_on_flat_plate(config, focal_px=other_focal_px)
    calibrator.update(draw_frame(config, tilted_board_to_pixel(3.0, 0.0, focal_px=other_focal_px)))
    assert calibrator.plate_tilt_deg == pytest.approx(true_tilt_deg(3.0, 0.0) * ratio, abs=0.3)


def test_is_plate_level_follows_the_limit_and_an_unknown_tilt_is_not_level(config):
    calibrator = BoardCalibrator(config)
    assert calibrator.is_plate_level is False  # before calibrate(): tilt unknown
    calibrator = calibrated_on_flat_plate(config)
    assert calibrator.is_plate_level is True
    calibrator.update(draw_frame(config, tilted_board_to_pixel(3.5, 0.0)))
    assert calibrator.is_plate_level is False


def test_the_level_limit_separates_a_resting_plate_from_a_tilted_one(config):
    calibrator = calibrated_on_flat_plate(config)
    calibrator.update(draw_frame(config, tilted_board_to_pixel(1.8, 0.0)))
    assert calibrator.plate_tilt_deg < 2.5
    calibrator.update(draw_frame(config, tilted_board_to_pixel(3.5, 0.0)))
    assert calibrator.plate_tilt_deg > 2.5


def test_plate_tilt_is_kept_briefly_when_markers_are_lost_then_none(config):
    matrix = tilted_board_to_pixel(4.0, 0.0)
    calibrator = calibrated_on_flat_plate(config)
    calibrator.update(draw_frame(config, matrix))
    hidden = draw_frame(config, matrix, hidden_ids=(config.markers[0].marker_id,))
    for _ in range(LAST_HOMOGRAPHY_HOLD_FRAMES):
        calibrator.update(hidden)
    assert calibrator.plate_tilt_deg == pytest.approx(true_tilt_deg(4.0, 0.0), abs=TILT_TOLERANCE_DEG)
    calibrator.update(hidden)
    assert calibrator.plate_tilt_deg is None
    calibrator.update(draw_frame(config, tilted_board_to_pixel()))
    assert calibrator.plate_tilt_deg == pytest.approx(0.0, abs=0.1)


def test_calibrate_again_takes_the_plate_as_the_new_flat_reference(config):
    calibrator = calibrated_on_flat_plate(config)
    calibrator.calibrate(draw_frame(config, tilted_board_to_pixel(3.0, 0.0)))
    assert calibrator.plate_tilt_deg == pytest.approx(0.0, abs=0.1)


def test_a_failed_calibrate_keeps_the_old_flat_reference(config):
    calibrator = calibrated_on_flat_plate(config)
    hidden = draw_frame(config, tilted_board_to_pixel(3.0, 0.0), hidden_ids=(config.markers[0].marker_id,))
    with pytest.raises(NotCalibratedError):
        calibrator.calibrate(hidden)
    calibrator.update(draw_frame(config, tilted_board_to_pixel(3.0, 0.0)))
    assert calibrator.plate_tilt_deg == pytest.approx(3.0, abs=TILT_TOLERANCE_DEG)


@pytest.mark.parametrize("x_mm, y_mm", [(0.0, 0.0), (-90.0, 60.0), (120.0, -110.0)])
def test_to_image_px_is_the_inverse_of_to_board_mm(config, x_mm, y_mm):
    matrix = board_to_pixel_matrix(offset_px=(7.0, -5.0))
    calibrator = BoardCalibrator(config)
    calibrator.update(draw_frame(config, matrix))
    u_px, v_px = calibrator.to_image_px(x_mm, y_mm)
    assert (u_px, v_px) == pytest.approx(pixel_of(matrix, x_mm, y_mm), abs=POINT_TOLERANCE_MM * PIXELS_PER_MM)
    assert calibrator.to_board_mm(u_px, v_px) == pytest.approx((x_mm, y_mm), abs=1e-6)


def test_to_image_px_needs_a_valid_homography(config):
    with pytest.raises(NotCalibratedError):
        BoardCalibrator(config).to_image_px(0.0, 0.0)
