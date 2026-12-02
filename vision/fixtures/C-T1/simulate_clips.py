"""Writes simulated clips of C-T1 (the ball resting at the 9 positions of the sheet), until real clips exist.

    python vision/fixtures/C-T1/simulate_clips.py OUT_DIR [--params PATH] [--sheet PATH]   (from the repository root)

ASSUMPTION (#53): no real clip has been recorded yet. This script draws the printed sheet (make_sheet.py) and the ball
through its own small pinhole camera: it looks straight down, has no lens distortion and sees the plate tilted by
tilt_x_deg and tilt_y_deg. It does not use BoardCalibrator or BallTracker, so a test that checks them against the
known ball positions does not grade the code with itself. The clips are written with ClipWriter, the same writer
that records real clips. The same seed always gives the same files.

Pixel convention: the camera formula gives pixel coordinates that are used as they are, for the sheet and the ball
alike, so both share one convention and the calibration of Vision absorbs any constant offset.
"""
from __future__ import annotations

import argparse
import json
import math
import sys
from pathlib import Path
from typing import NamedTuple

import cv2
import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))  # this folder, for `import make_sheet`
sys.path.insert(0, str(HERE.parents[2]))  # repository root, for `import vision`

from make_sheet import PIXEL_CENTRE_OFFSET, SHEET_FILE, load_sheet, sheet_image  # noqa: E402
from vision.clip_writer import ClipWriter  # noqa: E402

PARAMS_FILE = HERE / "params.json"
TEXTURE_PX_PER_MM = 4.0  # about twice the camera's density (1.9 px/mm in the default set-up), so the warp keeps detail
OUTSIDE_GREY = (60, 60, 60)  # the table around the page
BALL_HSV = (0, 255, 200)  # red, inside the default ball range of variables.json (hue 165-10, S >= 120, V >= 50)
BALL_SHIFT_BITS = 4  # cv2.circle sub-pixel precision: coordinates are in units of 1 / 2**4 pixel
HALF = 0.5
MAX_COLOUR = 255
RUN_FOLDER = "run_{}"


class FieldRule(NamedTuple):
    """What a simulation field must be: a number (or an integer) in a range; None = no limit."""

    name: str
    is_integer: bool = False
    low: float | None = None
    is_low_included: bool = False
    high: float | None = None  # always excluded


FIELD_RULES = (
    FieldRule("tilt_x_deg"),
    FieldRule("tilt_y_deg"),
    FieldRule("camera_height_mm", low=0.0),
    FieldRule("camera_x_mm"),
    FieldRule("camera_y_mm"),
    FieldRule("horizontal_fov_deg", low=0.0, high=180.0),
    FieldRule("frame_width_px", is_integer=True, low=0.0),
    FieldRule("frame_height_px", is_integer=True, low=0.0),
    FieldRule("fps_hz", low=0.0),
    FieldRule("seconds_per_position", low=0.0),
    FieldRule("seconds_between_positions", low=0.0, is_low_included=True),
    FieldRule("placement_error_mm"),
    FieldRule("noise_sigma", low=0.0, is_low_included=True),
    FieldRule("seed", is_integer=True),
)


def check_simulation(simulation: dict) -> None:
    """A missing field raises KeyError; a value that is not a number or is out of range raises ValueError."""
    for rule in FIELD_RULES:
        if rule.name not in simulation:
            raise KeyError(f"simulation field '{rule.name}' is missing")
        _check_value(rule, simulation[rule.name])


def _check_value(rule: FieldRule, value: object) -> None:
    kind = int if rule.is_integer else (int, float)
    if isinstance(value, bool) or not isinstance(value, kind):
        raise ValueError(f"simulation field '{rule.name}' must be {'an integer' if rule.is_integer else 'a number'}, "
                         f"got {value!r}")
    if rule.low is not None and (value < rule.low or (value == rule.low and not rule.is_low_included)):
        raise ValueError(f"simulation field '{rule.name}' must be {'>=' if rule.is_low_included else '>'} "
                         f"{rule.low:g}, got {value!r}")
    if rule.high is not None and value >= rule.high:
        raise ValueError(f"simulation field '{rule.name}' must be < {rule.high:g}, got {value!r}")


def tilt_matrix(tilt_x_deg: float, tilt_y_deg: float) -> np.ndarray:
    """R = Ry(tilt_y) @ Rx(tilt_x) about the board origin; positive tilt_x lifts the far (+y) edge, positive tilt_y the
    left (-x) edge."""
    x_rad, y_rad = math.radians(tilt_x_deg), math.radians(tilt_y_deg)
    about_x = np.array([[1.0, 0.0, 0.0],
                        [0.0, math.cos(x_rad), -math.sin(x_rad)],
                        [0.0, math.sin(x_rad), math.cos(x_rad)]])
    about_y = np.array([[math.cos(y_rad), 0.0, math.sin(y_rad)],
                        [0.0, 1.0, 0.0],
                        [-math.sin(y_rad), 0.0, math.cos(y_rad)]])
    return about_y @ about_x


def focal_length_px(simulation: dict) -> float:
    return (simulation["frame_width_px"] / 2) / math.tan(math.radians(simulation["horizontal_fov_deg"]) / 2)


def project_point(simulation: dict, rotation: np.ndarray, point_mm: tuple[float, float, float]
                  ) -> tuple[float, float, float]:
    """Pixel column, row and depth (mm) of a board point (z up from the plate) seen by the camera."""
    tilted = rotation @ np.array(point_mm)
    depth_mm = simulation["camera_height_mm"] - tilted[2]
    focal_px = focal_length_px(simulation)
    column = simulation["frame_width_px"] / 2 + focal_px * (tilted[0] - simulation["camera_x_mm"]) / depth_mm
    row = simulation["frame_height_px"] / 2 - focal_px * (tilted[1] - simulation["camera_y_mm"]) / depth_mm
    return float(column), float(row), float(depth_mm)


def background_frame(sheet: dict, simulation: dict, rotation: np.ndarray) -> np.ndarray:
    """The frame without the ball: the sheet warped to its place, dark grey around it. Drawn once per clip."""
    texture = sheet_image(sheet, TEXTURE_PX_PER_MM)
    texture_height_px, texture_width_px = texture.shape[:2]
    source = np.array([[0, 0], [texture_width_px, 0], [texture_width_px, texture_height_px], [0, texture_height_px]],
                       dtype=np.float32) - PIXEL_CENTRE_OFFSET
    half_width_mm, half_height_mm = sheet["page_width_mm"] / 2, sheet["page_height_mm"] / 2
    page_corners_mm = ((-half_width_mm, half_height_mm), (half_width_mm, half_height_mm),
                       (half_width_mm, -half_height_mm), (-half_width_mm, -half_height_mm))
    target = np.array([project_point(simulation, rotation, (x_mm, y_mm, 0.0))[:2] for x_mm, y_mm in page_corners_mm],
                      dtype=np.float32)
    warp = cv2.getPerspectiveTransform(source, target)
    size = (simulation["frame_width_px"], simulation["frame_height_px"])
    return cv2.warpPerspective(texture, warp, size, flags=cv2.INTER_LINEAR, borderValue=OUTSIDE_GREY)


def ball_colour_bgr() -> tuple[int, int, int]:
    bgr = cv2.cvtColor(np.array([[BALL_HSV]], dtype=np.uint8), cv2.COLOR_HSV2BGR)[0, 0]
    return int(bgr[0]), int(bgr[1]), int(bgr[2])


def draw_ball(frame: np.ndarray, simulation: dict, rotation: np.ndarray, centre_mm: tuple[float, float, float],
              ball_diameter_mm: float) -> None:
    """Filled disc at the projected ball centre. A sphere seen off the axis is a slightly stretched ellipse; the
    difference is far below the 3 mm target, so a circle is drawn."""
    column, row, depth_mm = project_point(simulation, rotation, centre_mm)
    radius_px = focal_length_px(simulation) * (ball_diameter_mm / 2) / depth_mm
    unit = 1 << BALL_SHIFT_BITS
    cv2.circle(frame, (round(column * unit), round(row * unit)), round(radius_px * unit), ball_colour_bgr(),
               cv2.FILLED, cv2.LINE_AA, BALL_SHIFT_BITS)


def add_noise(frame: np.ndarray, noise_sigma: float, rng: np.random.Generator) -> np.ndarray:
    """Normal noise on every pixel value, clipped to 0-255."""
    noisy = frame + rng.normal(0.0, noise_sigma, frame.shape)
    return np.clip(np.rint(noisy), 0, MAX_COLOUR).astype(np.uint8)


def placements(sheet: dict, simulation: dict) -> list[dict]:
    """Where in the clip the ball rests at each position (first and last frame, both included).

    The ball is absent for seconds_between_positions before each position (a hand carries it there)."""
    hold_frames = max(1, round(simulation["fps_hz"] * simulation["seconds_per_position"]))
    gap_frames = round(simulation["fps_hz"] * simulation["seconds_between_positions"])
    result = []
    next_frame = 0
    for position in sheet["positions"]:
        first_frame = next_frame + gap_frames
        result.append({"position": position["name"], "first_frame": first_frame,
                       "last_frame": first_frame + hold_frames - 1})
        next_frame = first_frame + hold_frames
    return result


def simulate_clip(sheet: dict, simulation: dict, ball_diameter_mm: float, clip_dir: Path) -> list[dict]:
    """Writes one clip to clip_dir and returns its placements."""
    check_simulation(simulation)
    rotation = tilt_matrix(simulation["tilt_x_deg"], simulation["tilt_y_deg"])
    background = background_frame(sheet, simulation, rotation)
    plan = placements(sheet, simulation)
    ball_centres_mm = {}
    for entry, position in zip(plan, sheet["positions"]):
        centre_mm = (position["x_mm"] + simulation["placement_error_mm"], position["y_mm"], ball_diameter_mm * HALF)
        ball_centres_mm.update({frame: centre_mm for frame in range(entry["first_frame"], entry["last_frame"] + 1)})
    rng = np.random.default_rng(simulation["seed"])
    writer = ClipWriter(clip_dir, simulation["fps_hz"])
    try:
        for frame_index in range(plan[-1]["last_frame"] + 1):
            frame = background.copy()
            if frame_index in ball_centres_mm:
                draw_ball(frame, simulation, rotation, ball_centres_mm[frame_index], ball_diameter_mm)
            writer.write(add_noise(frame, simulation["noise_sigma"], rng), frame_index / simulation["fps_hz"])
    finally:
        writer.close()
    return plan


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Write the simulated clips of C-T1, one folder per run.")
    parser.add_argument("out_dir", type=Path, help="folder that gets run_1, run_2, ...")
    parser.add_argument("--params", type=Path, default=PARAMS_FILE, help="test parameters (default: params.json)")
    parser.add_argument("--sheet", type=Path, default=SHEET_FILE, help="sheet description (default: sheet.json)")
    args = parser.parse_args(argv)
    sheet = load_sheet(args.sheet)
    params = json.loads(args.params.read_text(encoding="utf-8"))
    runs = [run for run in params["runs"] if "simulation" in run]
    for number, run in enumerate(runs, start=1):
        clip_dir = args.out_dir / RUN_FOLDER.format(number)
        try:
            plan = simulate_clip(sheet, run["simulation"], params["ball_diameter_mm"], clip_dir)
        except FileExistsError as error:
            print(f"error: {error}", file=sys.stderr)
            return 1
        print(f"{clip_dir}: {plan[-1]['last_frame'] + 1} frames")
        for entry in plan:
            print(f"  {entry['position']}: frames {entry['first_frame']} to {entry['last_frame']}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
