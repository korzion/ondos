"""Unit tests for BallTracker, on synthetic frames: the markers and a ball-coloured disc at a known board position."""
from __future__ import annotations

from dataclasses import replace

import cv2
import numpy as np
import pytest

from vision.ball_state import BallState
from vision.ball_tracker import BallTracker
from vision.board_calibrator import BoardCalibrator
from vision.tests.test_board_calibrator import PIXELS_PER_MM, board_to_pixel_matrix, draw_frame, pixel_of
from vision.vision_config import VisionConfig, load_vision_config
from vision.vision_variables import VisionVariables

BALL_HSV = (15, 200, 150)  # orange, in OpenCV units (H 0-179, S and V 0-255)
# The saturation and value ranges differ, so that the ball is not found when the two are mixed up.
BALL_THRESHOLDS = {"ball_h_min": 5, "ball_h_max": 25, "ball_s_min": 160, "ball_s_max": 240,
                   "ball_v_min": 110, "ball_v_max": 190}
GREEN_HUE_THRESHOLDS = {**BALL_THRESHOLDS, "ball_h_min": 40, "ball_h_max": 60}  # the orange ball is outside
# The red ball of config/variables.json, inside its default range, below 179 and past 0.
RED_BALL_HSV = {"hue below 179": (176, 200, 150), "hue past 0": (3, 200, 150)}
# Each colour is outside the thresholds in one channel only.
OTHER_COLOURS_HSV = {"hue below": (0, 200, 150), "hue above": (40, 200, 150),
                     "saturation below": (15, 120, 150), "saturation above": (15, 255, 150),
                     "value below": (15, 200, 70), "value above": (15, 200, 230)}
BALL_DIAMETER_MM = 12.7  # the default of ball_diameter_mm
OUTSIDE_THE_PLATE_MM = (190.0, 0.0)  # past the edge of the 208 mm plate (104 mm), still inside the camera frame
EDGE_GAP_MM = 1.0  # between the ball and the plate edge, for the ball that lies against the perimeter
SUBPIXEL_SHIFT = 4  # the disc is drawn with 1/16 pixel steps, so its centre is not rounded to a pixel
T_S = 10.0
FRAME_PERIOD_S = 1.0 / 30.0
ROLLING_SPEED_MM_S = 90.0  # 3 mm per frame
ROLLING_END_MM = (-24.0, 20.0)
JUMP_MM = 5.0
POSITION_TOLERANCE_MM = 0.5
SPEED_TOLERANCE_MM_S = 5.0
CLEAR_DIFFERENCE_MM = 0.2  # more than the tracker's own error on these frames


@pytest.fixture(scope="module")
def config() -> VisionConfig:
    return load_vision_config()


def ball_variables() -> VisionVariables:
    variables = VisionVariables.load()
    variables.apply(BALL_THRESHOLDS)
    return variables


def bgr_of(hsv: tuple[int, int, int]) -> tuple[int, ...]:
    pixel = np.array([[hsv]], dtype=np.uint8)
    return tuple(int(channel) for channel in cv2.cvtColor(pixel, cv2.COLOR_HSV2BGR)[0, 0])


def scene(config: VisionConfig, *discs: tuple[float, float, float], disc_hsv: tuple = BALL_HSV) -> np.ndarray:
    """A colour frame, seen from above, with the markers and a disc for each (x_mm, y_mm, diameter_mm)."""
    matrix = board_to_pixel_matrix()
    frame = cv2.cvtColor(draw_frame(config, matrix), cv2.COLOR_GRAY2BGR)
    disc_bgr = bgr_of(disc_hsv)
    steps = 2 ** SUBPIXEL_SHIFT
    for x_mm, y_mm, diameter_mm in discs:
        u_px, v_px = pixel_of(matrix, x_mm, y_mm)
        cv2.circle(frame, (round(u_px * steps), round(v_px * steps)), round(diameter_mm * PIXELS_PER_MM / 2 * steps),
                   disc_bgr, thickness=cv2.FILLED, shift=SUBPIXEL_SHIFT)
    return frame


def track(tracker: BallTracker, calibrator: BoardCalibrator, frame: np.ndarray, t_s: float = T_S) -> BallState:
    """One frame as VisionNode handles it: the calibration first, then the ball."""
    calibrator.update(frame)
    return tracker.update(frame, t_s)


def track_all(tracker: BallTracker, calibrator: BoardCalibrator, frames: list[np.ndarray]) -> list[BallState]:
    """The ball states of frames that follow each other at 30 frames per second."""
    return [track(tracker, calibrator, frame, T_S + index * FRAME_PERIOD_S) for index, frame in enumerate(frames)]


def rolling_ball(config: VisionConfig) -> list[np.ndarray]:
    """3 frames of a ball that rolls along +x at ROLLING_SPEED_MM_S and ends at ROLLING_END_MM."""
    end_x_mm, y_mm = ROLLING_END_MM
    step_mm = ROLLING_SPEED_MM_S * FRAME_PERIOD_S
    return [scene(config, (end_x_mm - frames_left * step_mm, y_mm, BALL_DIAMETER_MM)) for frames_left in (2, 1, 0)]


def measurement(config: VisionConfig, frame: np.ndarray) -> tuple[float | None, float | None]:
    """What a new tracker measures in one frame."""
    calibrator = BoardCalibrator(config)
    state = track(BallTracker(ball_variables(), calibrator), calibrator, frame)
    return state.meas_x_mm, state.meas_y_mm


@pytest.mark.parametrize("x_mm, y_mm", [(0.0, 0.0), (50.0, -30.0), (-83.0, 61.5)])
def test_ball_is_measured_at_its_board_position(config, x_mm, y_mm):
    frame = scene(config, (x_mm, y_mm, BALL_DIAMETER_MM))
    assert measurement(config, frame) == pytest.approx((x_mm, y_mm), abs=POSITION_TOLERANCE_MM)


def test_no_measurement_without_a_ball(config):
    assert measurement(config, scene(config)) == (None, None)


@pytest.mark.parametrize("disc_hsv", OTHER_COLOURS_HSV.values(), ids=OTHER_COLOURS_HSV.keys())
def test_a_disc_of_another_colour_is_not_the_ball(config, disc_hsv):
    frame = scene(config, (0.0, 0.0, BALL_DIAMETER_MM), disc_hsv=disc_hsv)
    assert measurement(config, frame) == (None, None)


@pytest.mark.parametrize("diameter_mm", [4.0, 20.0])
def test_a_blob_of_the_wrong_size_is_not_the_ball(config, diameter_mm):
    assert measurement(config, scene(config, (30.0, 30.0, diameter_mm))) == (None, None)


@pytest.mark.parametrize("diameter_mm", [8.0, 16.0])
def test_a_blob_near_the_ball_size_is_the_ball(config, diameter_mm):
    frame = scene(config, (30.0, 30.0, diameter_mm))
    assert measurement(config, frame) == pytest.approx((30.0, 30.0), abs=POSITION_TOLERANCE_MM)


@pytest.mark.parametrize("ball_y_mm, other_y_mm", [(-40.0, 40.0), (40.0, -40.0)])
def test_the_blob_nearest_to_the_ball_size_is_the_ball(config, ball_y_mm, other_y_mm):
    frame = scene(config, (20.0, ball_y_mm, BALL_DIAMETER_MM), (20.0, other_y_mm, 16.0))
    assert measurement(config, frame) == pytest.approx((20.0, ball_y_mm), abs=POSITION_TOLERANCE_MM)


@pytest.mark.parametrize("outside_mm", [OUTSIDE_THE_PLATE_MM, (-190.0, 0.0), (0.0, 160.0), (0.0, -160.0)])
def test_a_ball_coloured_blob_outside_the_plate_is_not_the_ball(config, outside_mm):
    """A red cable or button next to the plate, in the camera frame: the ball cannot be there."""
    frame = scene(config, (*outside_mm, BALL_DIAMETER_MM))
    assert measurement(config, frame) == (None, None)


def test_a_ball_at_the_edge_of_the_plate_is_found(config):
    edge_x_mm = config.plate_width_mm / 2 - BALL_DIAMETER_MM / 2 - EDGE_GAP_MM
    frame = scene(config, (edge_x_mm, 0.0, BALL_DIAMETER_MM))
    assert measurement(config, frame) == pytest.approx((edge_x_mm, 0.0), abs=POSITION_TOLERANCE_MM)


@pytest.mark.parametrize("plate_size_mm, ball_mm", [((400.0, 300.0), (190.0, 0.0)), ((300.0, 340.0), (0.0, 160.0))])
def test_the_plate_edge_follows_the_width_and_the_height_of_the_configuration(config, plate_size_mm, ball_mm):
    """The same positions are outside the plate of the configuration and on a plate that is wider or longer."""
    other_plate = replace(config, plate_width_mm=plate_size_mm[0], plate_height_mm=plate_size_mm[1])
    frame = scene(other_plate, (*ball_mm, BALL_DIAMETER_MM))
    assert measurement(other_plate, frame) == pytest.approx(ball_mm, abs=POSITION_TOLERANCE_MM)


def test_the_ball_on_the_plate_is_found_beside_a_better_fitting_blob_outside_the_plate(config):
    frame = scene(config, (20.0, 40.0, 16.0), (*OUTSIDE_THE_PLATE_MM, BALL_DIAMETER_MM))
    assert measurement(config, frame) == pytest.approx((20.0, 40.0), abs=POSITION_TOLERANCE_MM)


def test_a_single_pixel_of_the_ball_colour_is_ignored(config):
    frame = scene(config, (0.0, 0.0, BALL_DIAMETER_MM))
    frame[100, 320] = bgr_of(BALL_HSV)
    assert measurement(config, frame) == pytest.approx((0.0, 0.0), abs=POSITION_TOLERANCE_MM)


def test_colour_thresholds_are_live(config):
    """The orange ball is not found with a green hue range, and is found once the thresholds are changed."""
    variables, calibrator = VisionVariables.load(), BoardCalibrator(config)
    variables.apply(GREEN_HUE_THRESHOLDS)
    tracker = BallTracker(variables, calibrator)
    frame = scene(config, (0.0, 0.0, BALL_DIAMETER_MM))
    assert track(tracker, calibrator, frame).meas_x_mm is None
    variables.apply(BALL_THRESHOLDS)
    assert track(tracker, calibrator, frame).meas_x_mm == pytest.approx(0.0, abs=POSITION_TOLERANCE_MM)


@pytest.mark.parametrize("disc_hsv", RED_BALL_HSV.values(), ids=RED_BALL_HSV.keys())
def test_default_thresholds_find_a_red_ball_on_both_ends_of_the_hue_range(config, disc_hsv):
    """The default ball range is red and wraps through 179 to 0 (ball_h_min 165 above ball_h_max 10)."""
    calibrator = BoardCalibrator(config)
    tracker = BallTracker(VisionVariables.load(), calibrator)
    state = track(tracker, calibrator, scene(config, (30.0, -20.0, BALL_DIAMETER_MM), disc_hsv=disc_hsv))
    assert (state.meas_x_mm, state.meas_y_mm) == pytest.approx((30.0, -20.0), abs=POSITION_TOLERANCE_MM)


def test_a_changed_ball_diameter_variable_alone_keeps_the_old_size(config):
    """C.7: ball_diameter_mm applies from the next read_maze, not at once."""
    variables, calibrator = ball_variables(), BoardCalibrator(config)
    tracker = BallTracker(variables, calibrator)
    variables.apply({"ball_diameter_mm": 3 * BALL_DIAMETER_MM})
    state = track(tracker, calibrator, scene(config, (0.0, 0.0, BALL_DIAMETER_MM)))
    assert state.meas_x_mm == pytest.approx(0.0, abs=POSITION_TOLERANCE_MM)


def test_the_ball_diameter_of_a_new_maze_is_used(config):
    """After set_ball_diameter_mm a ball three times smaller than the new size is no ball any more."""
    calibrator = BoardCalibrator(config)
    tracker = BallTracker(ball_variables(), calibrator)
    tracker.set_ball_diameter_mm(3 * BALL_DIAMETER_MM)
    state = track(tracker, calibrator, scene(config, (0.0, 0.0, BALL_DIAMETER_MM)))
    assert (state.meas_x_mm, state.meas_y_mm) == (None, None)


def test_no_measurement_while_the_markers_are_not_seen(config):
    """Without the pixel -> board mapping the ball has no board position; the frame loop must not stop."""
    tracker = BallTracker(ball_variables(), BoardCalibrator(config))
    state = tracker.update(scene(config, (0.0, 0.0, BALL_DIAMETER_MM)), T_S)
    assert (state.meas_x_mm, state.meas_y_mm) == (None, None)


def test_speed_of_a_rolling_ball_is_found_within_3_frames(config):
    calibrator = BoardCalibrator(config)
    tracker = BallTracker(ball_variables(), calibrator)
    state = track_all(tracker, calibrator, rolling_ball(config))[-1]
    assert (state.vx_mm_s, state.vy_mm_s) == pytest.approx((ROLLING_SPEED_MM_S, 0.0), abs=SPEED_TOLERANCE_MM_S)
    assert (state.x_mm, state.y_mm) == pytest.approx(ROLLING_END_MM, abs=POSITION_TOLERANCE_MM)
    assert (state.is_visible, state.is_predicted) == (True, False)


def test_a_hidden_ball_is_predicted_and_then_lost(config):
    """C-R5 at 30 frames per second: the ball is lost in the 6th frame without it, 200 ms after it was seen last."""
    calibrator = BoardCalibrator(config)
    tracker = BallTracker(ball_variables(), calibrator)
    states = track_all(tracker, calibrator, rolling_ball(config) + [scene(config)] * 6)
    first_hidden, last_held, lost = states[3], states[7], states[8]
    predicted_x_mm = ROLLING_END_MM[0] + ROLLING_SPEED_MM_S * FRAME_PERIOD_S
    assert first_hidden.x_mm == pytest.approx(predicted_x_mm, abs=POSITION_TOLERANCE_MM)
    assert (first_hidden.is_visible, first_hidden.is_predicted, first_hidden.meas_x_mm) == (True, True, None)
    assert (last_held.is_visible, last_held.is_predicted) == (True, True)
    assert (lost.is_visible, lost.vx_mm_s, lost.meas_x_mm) == (False, 0.0, None)


def test_lost_timeout_is_live(config):
    variables, calibrator = ball_variables(), BoardCalibrator(config)
    tracker = BallTracker(variables, calibrator)
    variables.apply({"lost_timeout_ms": 400})
    states = track_all(tracker, calibrator, rolling_ball(config) + [scene(config)] * 6)
    assert states[-1].is_visible is True


def test_parallax_is_corrected_after_calibrate_camera(config):
    """The ball centre is half a diameter above the plate, so a camera above the board centre sees it further out."""
    calibrator = BoardCalibrator(config)
    tracker = BallTracker(ball_variables(), calibrator)
    _, camera_height_mm = calibrator.calibrate(scene(config))
    seen_further_out = camera_height_mm / (camera_height_mm - BALL_DIAMETER_MM / 2)
    x_mm, y_mm = 90.0, -90.0
    state = track(tracker, calibrator, scene(config, (x_mm * seen_further_out, y_mm * seen_further_out,
                                                      BALL_DIAMETER_MM)))
    assert (state.meas_x_mm, state.meas_y_mm) == pytest.approx((x_mm, y_mm), abs=POSITION_TOLERANCE_MM)
    assert (state.x_mm, state.y_mm) == pytest.approx((x_mm, y_mm), abs=POSITION_TOLERANCE_MM)


def lag_after_a_jump_mm(config: VisionConfig, filter_noise: float) -> float:
    """How far the filtered position stays behind a resting ball that jumps, with filter_noise set after the start."""
    variables, calibrator = ball_variables(), BoardCalibrator(config)
    tracker = BallTracker(variables, calibrator)
    variables.apply({"filter_noise": filter_noise})
    frames = [scene(config, (0.0, 0.0, BALL_DIAMETER_MM))] * 5 + [scene(config, (JUMP_MM, 0.0, BALL_DIAMETER_MM))]
    state = track_all(tracker, calibrator, frames)[-1]
    return state.meas_x_mm - state.x_mm


def test_filter_noise_is_live(config):
    """C.7: a higher filter_noise reacts faster, so the filtered position follows a jump more closely."""
    lags_mm = [lag_after_a_jump_mm(config, filter_noise) for filter_noise in (0.1, 1.0, 10.0)]
    assert lags_mm[0] > lags_mm[1] + CLEAR_DIFFERENCE_MM
    assert lags_mm[1] > lags_mm[2] + CLEAR_DIFFERENCE_MM
