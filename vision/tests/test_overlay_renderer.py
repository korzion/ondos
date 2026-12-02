"""OverlayRenderer on synthetic camera frames (markers drawn top-down, 1.4 px per mm) with the example maze.

The example maze has 2 x 2 cells of 40 mm from (-40, -40); the wall between cells (0, 0) and (0, 1) runs along
x = 0 from y = -40 to y = 0, and the exit marker (radius 8 mm) is at (20, -20).
"""
from __future__ import annotations

import cv2
import numpy as np
import pytest

from vision.ball_state import BallState
from vision.board_calibrator import BoardCalibrator
from vision.overlay_renderer import (
    BALL_VISIBLE_BGR,
    DIFFERING_WALL_BGR,
    EXIT_BGR,
    IMAGE_WIDTH_PX,
    MARKERS_FOUND_BGR,
    WALL_BGR,
    WALL_HIT_BGR,
    WALL_HIT_SHOW_S,
    OverlayExtras,
    OverlayRenderer,
)
from vision.tests.test_ball_tracker import scene
from vision.tests.test_board_calibrator import board_to_pixel_matrix, pixel_of
from vision.tests.test_path_planner import example_maze
from vision.vision_config import load_vision_config
from vision.vision_variables import VisionVariables

COLOUR_TOLERANCE = 40  # anti-aliased lines: the centre pixel of a 2 px line is close to, not exactly, the colour
MIDDLE_OF_INNER_WALL_MM = (0.0, -20.0)  # on the wall between (0, 0) and (0, 1)
EXIT_MM = (20.0, -20.0)
BALL_MM = (-20.0, 20.0)
WALL_HIT = {"kind": "wall_hit", "cell": {"row": 0, "col": 0}, "x_mm": -8.0, "y_mm": -20.0, "wall_side": "e",
            "impact_speed_mm_s": 200.0}


class FakeClock:
    def __init__(self) -> None:
        self.now_s = 100.0

    def __call__(self) -> float:
        return self.now_s


@pytest.fixture(scope="module")
def config():
    return load_vision_config()


def renderer_and_frame(config, frame: np.ndarray | None = None, clock=None):
    """A renderer whose calibrator has seen the markers of frame (a plain scene when not given)."""
    frame = scene(config) if frame is None else frame
    calibrator = BoardCalibrator(config)
    calibrator.update(frame)
    renderer = OverlayRenderer(calibrator, config, VisionVariables.load(), **({"clock": clock} if clock else {}))
    return renderer, frame


def ball_at(x_mm: float, y_mm: float) -> BallState:
    return BallState(x_mm, y_mm, 0.0, 0.0, True, False, x_mm, y_mm)


def colour_at(image: np.ndarray, point_mm: tuple[float, float], scale: float = 1.0) -> np.ndarray:
    u_px, v_px = pixel_of(board_to_pixel_matrix(), *point_mm)
    return image[round(v_px * scale), round(u_px * scale)].astype(int)


def is_colour(pixel: np.ndarray, bgr: tuple) -> bool:
    return bool(np.all(np.abs(pixel - np.array(bgr)) <= COLOUR_TOLERANCE))


def test_render_gives_a_jpeg_640_px_wide(config):
    renderer, frame = renderer_and_frame(config)
    jpeg = renderer.render(frame, ball_at(*BALL_MM), example_maze())
    image = cv2.imdecode(np.frombuffer(jpeg, np.uint8), cv2.IMREAD_COLOR)
    assert image.shape[1] == IMAGE_WIDTH_PX


def test_a_larger_frame_is_scaled_down_and_the_overlay_follows(config):
    big_frame = cv2.resize(scene(config), None, fx=2.0, fy=2.0, interpolation=cv2.INTER_NEAREST)
    renderer, _ = renderer_and_frame(config, big_frame)
    image = renderer.draw(big_frame, ball_at(*BALL_MM), example_maze())
    assert image.shape[:2] == (big_frame.shape[0] // 2, IMAGE_WIDTH_PX)
    assert is_colour(colour_at(image, MIDDLE_OF_INNER_WALL_MM), WALL_BGR)


def test_walls_exit_and_ball_are_drawn_where_they_are_on_the_plate(config):
    renderer, frame = renderer_and_frame(config)
    maze = example_maze()
    image = renderer.draw(frame, ball_at(*BALL_MM), maze, OverlayExtras(is_on_exit=True))
    assert is_colour(colour_at(image, MIDDLE_OF_INNER_WALL_MM), WALL_BGR)
    assert is_colour(colour_at(image, EXIT_MM), EXIT_BGR)  # filled while the ball is on the exit
    ball_edge_mm = (BALL_MM[0] + maze.ball_diameter_mm / 2, BALL_MM[1])
    assert is_colour(colour_at(image, ball_edge_mm), BALL_VISIBLE_BGR)


def test_the_exit_is_only_an_outline_while_the_ball_is_not_on_it(config):
    renderer, frame = renderer_and_frame(config)
    image = renderer.draw(frame, ball_at(*BALL_MM), example_maze())
    assert not is_colour(colour_at(image, EXIT_MM), EXIT_BGR)


def test_the_markers_are_outlined_in_green_when_all_four_are_found(config):
    renderer, frame = renderer_and_frame(config)
    marker = config.markers[0]
    half_mm = config.marker_size_mm / 2
    image = renderer.draw(frame, ball_at(*BALL_MM), None)
    corner_mm = (marker.centre_x_mm - half_mm, marker.centre_y_mm)  # middle of its left side
    assert is_colour(colour_at(image, corner_mm), MARKERS_FOUND_BGR)


def test_differing_walls_are_drawn_in_red(config):
    renderer, frame = renderer_and_frame(config)
    extras = OverlayExtras(differing_walls=(((0, 0), "e"),))
    image = renderer.draw(frame, ball_at(*BALL_MM), example_maze(), extras)
    assert is_colour(colour_at(image, MIDDLE_OF_INNER_WALL_MM), DIFFERING_WALL_BGR)


def test_a_wall_hit_is_shown_for_a_short_time(config):
    clock = FakeClock()
    renderer, frame = renderer_and_frame(config, clock=clock)
    renderer.show_wall_hits([WALL_HIT])
    hit_image = renderer.draw(frame, ball_at(*BALL_MM), example_maze())
    assert is_colour(colour_at(hit_image, MIDDLE_OF_INNER_WALL_MM), WALL_HIT_BGR)
    clock.now_s += WALL_HIT_SHOW_S * 1.2
    later_image = renderer.draw(frame, ball_at(*BALL_MM), example_maze())
    assert is_colour(colour_at(later_image, MIDDLE_OF_INNER_WALL_MM), WALL_BGR)


def test_a_failed_scan_is_written_on_the_image(config):
    renderer, frame = renderer_and_frame(config)
    plain = renderer.draw(frame, ball_at(*BALL_MM), example_maze())
    failed = renderer.draw(frame, ball_at(*BALL_MM), example_maze(), OverlayExtras(scan_failure_reason="exit_hidden"))
    bottom_rows = slice(plain.shape[0] - 40, plain.shape[0])
    assert np.any(plain[bottom_rows] != failed[bottom_rows])


def test_without_the_markers_only_the_frame_and_a_note_are_shown(config):
    grey_frame = np.full_like(scene(config), 128)
    renderer, _ = renderer_and_frame(config, grey_frame)
    image = renderer.draw(grey_frame, ball_at(*BALL_MM), example_maze(), OverlayExtras(is_on_exit=True))
    assert image.shape[1] == IMAGE_WIDTH_PX
    assert np.all(colour_at(image, EXIT_MM) == 128)  # nothing is drawn on the plate without the mapping


def test_route_and_distances_are_drawn(config):
    renderer, frame = renderer_and_frame(config)
    plain = renderer.draw(frame, ball_at(*BALL_MM), example_maze())
    extras = OverlayExtras(route_points_mm=((20.0, 20.0), EXIT_MM), distance_steps=[[3, 0], [2, 1]])
    with_extras = renderer.draw(frame, ball_at(*BALL_MM), example_maze(), extras)
    assert np.count_nonzero(np.any(plain != with_extras, axis=2)) > 0
