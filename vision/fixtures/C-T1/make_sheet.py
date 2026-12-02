"""Draws the printed sheet of C-T1 (markers, crosshairs and rings at 9 known positions) as an A4 PNG.

    python vision/fixtures/C-T1/make_sheet.py            (from the repository root)

ASSUMPTION (#53): the sheet is A4 and carries its own marker layout (the 300 mm layout of vision_config.json does not
fit on A4), and the 9 positions are a 3 x 3 grid with 50 mm spacing around the page centre. Both come from sheet.json,
which the instructor can edit. The board frame has its origin at the page centre, +x right and +y to the far edge.
The sheet has no red or green, because Vision looks for the ball (red) and the exit marker (green) by colour.
"""
from __future__ import annotations

import argparse
import json
import struct
import zlib
from pathlib import Path

import cv2
import numpy as np

HERE = Path(__file__).resolve().parent
SHEET_FILE = HERE / "sheet.json"
OUT_FILE = HERE / "sheet_a4.png"
DEFAULT_DPI = 300
MM_PER_INCH = 25.4
METRES_PER_INCH = 0.0254
PIXEL_CENTRE_OFFSET = 0.5  # warpPerspective counts pixel centres: an edge at coordinate c lies at index c - 0.5
WHITE = 255
BLACK = 0
RING_GREY = 160
LINE_WIDTH_MM = 0.3
TEXT_STROKE_MM = 0.2
LABEL_HEIGHT_MM = 2.5  # height of a capital letter
TITLE_HEIGHT_MM = 3.0
LABEL_GAP_MM = 2.0  # between the end of a crosshair arm and its label
SCALE_LINE_LENGTH_MM = 100.0
SCALE_LINE_Y_MM = -120.0
SCALE_TICK_MM = 3.0
SCALE_LABEL_GAP_MM = 1.5  # below the ticks; the label stays under the line, so the line keeps its length
TITLE_Y_MM = 120.0
TITLE = "Ondos C-T1 sheet - print on A4 at 100 % (actual size)"
FONT = cv2.FONT_HERSHEY_SIMPLEX
PNG_SIGNATURE_BYTES = 8
PNG_IHDR_CHUNK_BYTES = 25  # length, type, 13 bytes of data, CRC
PNG_PHYS_UNIT_METRE = 1
TOP_LEVEL_FIELDS = ("page_width_mm", "page_height_mm", "marker_dictionary", "marker_size_mm", "markers",
                    "crosshair_arm_mm", "ring_diameter_mm", "positions")
MARKER_COUNT = 4
MARKER_FIELDS = ("id", "centre_x_mm", "centre_y_mm")
POSITION_FIELDS = ("name", "x_mm", "y_mm")


def load_sheet(path: Path) -> dict:
    """Reads sheet.json; a missing field, a marker count other than 4 or no position raises ValueError."""
    sheet = json.loads(Path(path).read_text(encoding="utf-8"))
    for field in TOP_LEVEL_FIELDS:
        if field not in sheet:
            raise ValueError(f"{path}: missing field '{field}'")
    if len(sheet["markers"]) != MARKER_COUNT:
        raise ValueError(f"{path}: 'markers' must hold {MARKER_COUNT} markers, found {len(sheet['markers'])}")
    if not sheet["positions"]:
        raise ValueError(f"{path}: 'positions' is empty")
    _check_entries(path, "markers", sheet["markers"], MARKER_FIELDS)
    _check_entries(path, "positions", sheet["positions"], POSITION_FIELDS)
    return sheet


def _check_entries(path: Path, list_name: str, entries: list[dict], fields: tuple[str, ...]) -> None:
    for entry in entries:
        for field in fields:
            if field not in entry:
                raise ValueError(f"{path}: an entry of '{list_name}' is missing field '{field}'")


def sheet_image(sheet: dict, px_per_mm: float) -> np.ndarray:
    """The whole page as a BGR image on a white ground."""
    width_px = round(sheet["page_width_mm"] * px_per_mm)
    height_px = round(sheet["page_height_mm"] * px_per_mm)
    canvas = np.full((height_px, width_px), WHITE, dtype=np.uint8)
    for marker in sheet["markers"]:
        _draw_marker(canvas, sheet, marker, px_per_mm)
    for position in sheet["positions"]:
        _draw_position(canvas, sheet, position, px_per_mm)
    _draw_scale_line(canvas, sheet, px_per_mm)
    _draw_title(canvas, sheet, px_per_mm)
    return cv2.cvtColor(canvas, cv2.COLOR_GRAY2BGR)


def board_to_pixel(sheet: dict, px_per_mm: float, x_mm: float, y_mm: float) -> tuple[float, float]:
    """Column and row (continuous, pixel area counted) of a board point."""
    column = (sheet["page_width_mm"] / 2 + x_mm) * px_per_mm
    row = (sheet["page_height_mm"] / 2 - y_mm) * px_per_mm
    return column, row


def _draw_marker(canvas: np.ndarray, sheet: dict, marker: dict, px_per_mm: float) -> None:
    """Upright marker (its top is board +y) whose corners fall on the exact board coordinates."""
    dictionary = cv2.aruco.getPredefinedDictionary(getattr(cv2.aruco, sheet["marker_dictionary"]))
    side_px = round(sheet["marker_size_mm"] * px_per_mm)
    image = cv2.aruco.generateImageMarker(dictionary, marker["id"], side_px)
    source = np.array([[0, 0], [side_px, 0], [side_px, side_px], [0, side_px]], dtype=np.float32)
    source -= PIXEL_CENTRE_OFFSET
    half_mm = sheet["marker_size_mm"] / 2
    corners_mm = ((-half_mm, half_mm), (half_mm, half_mm), (half_mm, -half_mm), (-half_mm, -half_mm))
    target = np.array([board_to_pixel(sheet, px_per_mm, marker["centre_x_mm"] + dx_mm, marker["centre_y_mm"] + dy_mm)
                       for dx_mm, dy_mm in corners_mm], dtype=np.float32)
    target -= PIXEL_CENTRE_OFFSET
    warp = cv2.getPerspectiveTransform(source, target)
    height_px, width_px = canvas.shape
    # BORDER_TRANSPARENT leaves the pixels outside the marker as they are; NEAREST keeps the edges sharp
    cv2.warpPerspective(image, warp, (width_px, height_px), dst=canvas, flags=cv2.INTER_NEAREST,
                        borderMode=cv2.BORDER_TRANSPARENT)


def _draw_position(canvas: np.ndarray, sheet: dict, position: dict, px_per_mm: float) -> None:
    """Crosshair, ring and name of one position."""
    column, row = board_to_pixel(sheet, px_per_mm, position["x_mm"], position["y_mm"])
    centre = (round(column), round(row))
    arm_px = round(sheet["crosshair_arm_mm"] * px_per_mm)
    line_px = _width_px(LINE_WIDTH_MM, px_per_mm)
    cv2.line(canvas, (centre[0] - arm_px, centre[1]), (centre[0] + arm_px, centre[1]), BLACK, line_px, cv2.LINE_AA)
    cv2.line(canvas, (centre[0], centre[1] - arm_px), (centre[0], centre[1] + arm_px), BLACK, line_px, cv2.LINE_AA)
    ring_radius_px = round(sheet["ring_diameter_mm"] / 2 * px_per_mm)
    cv2.circle(canvas, centre, ring_radius_px, RING_GREY, line_px, cv2.LINE_AA)
    label_top_mm = position["y_mm"] - sheet["crosshair_arm_mm"] - LABEL_GAP_MM
    _put_text(canvas, position["name"], column, board_to_pixel(sheet, px_per_mm, 0.0, label_top_mm)[1],
              LABEL_HEIGHT_MM, px_per_mm)


def _draw_scale_line(canvas: np.ndarray, sheet: dict, px_per_mm: float) -> None:
    """A line of exactly 100 mm with a tick at each end, so the printout can be checked with a ruler."""
    half_mm = SCALE_LINE_LENGTH_MM / 2
    column, row = board_to_pixel(sheet, px_per_mm, -half_mm, SCALE_LINE_Y_MM)
    first_column = round(column)
    last_column = first_column + round(SCALE_LINE_LENGTH_MM * px_per_mm) - 1
    line_px = _width_px(LINE_WIDTH_MM, px_per_mm)
    tick_px = _width_px(SCALE_TICK_MM, px_per_mm)
    line_top = round(row) - line_px // 2
    tick_top = round(row) - tick_px // 2
    cv2.rectangle(canvas, (first_column, line_top), (last_column, line_top + line_px - 1), BLACK, cv2.FILLED)
    for tick_first in (first_column, last_column - line_px + 1):
        cv2.rectangle(canvas, (tick_first, tick_top), (tick_first + line_px - 1, tick_top + tick_px - 1), BLACK,
                      cv2.FILLED)
    label_top_row = tick_top + tick_px + SCALE_LABEL_GAP_MM * px_per_mm
    _put_text(canvas, f"{SCALE_LINE_LENGTH_MM:g} mm", (first_column + last_column) / 2, label_top_row,
              LABEL_HEIGHT_MM, px_per_mm)


def _draw_title(canvas: np.ndarray, sheet: dict, px_per_mm: float) -> None:
    column, row = board_to_pixel(sheet, px_per_mm, 0.0, TITLE_Y_MM)
    _put_text(canvas, TITLE, column, row, TITLE_HEIGHT_MM, px_per_mm)


def _put_text(canvas: np.ndarray, text: str, centre_column: float, top_row: float, cap_height_mm: float,
              px_per_mm: float) -> None:
    """Black text centred on centre_column whose capital letters start at top_row."""
    unit_cap_height_px = cv2.getTextSize("H", FONT, 1.0, 1)[0][1]
    scale = cap_height_mm * px_per_mm / unit_cap_height_px
    stroke_px = _width_px(TEXT_STROKE_MM, px_per_mm)
    text_width_px = cv2.getTextSize(text, FONT, scale, stroke_px)[0][0]
    origin = (round(centre_column - text_width_px / 2), round(top_row + cap_height_mm * px_per_mm))
    cv2.putText(canvas, text, origin, FONT, scale, BLACK, stroke_px, cv2.LINE_AA)


def _width_px(width_mm: float, px_per_mm: float) -> int:
    return max(1, round(width_mm * px_per_mm))


def with_resolution(png: bytes, dpi: float) -> bytes:
    """The PNG with a pHYs chunk right after IHDR, so a printer knows the size (OpenCV writes none)."""
    pixels_per_metre = round(dpi / METRES_PER_INCH)
    data = struct.pack(">IIB", pixels_per_metre, pixels_per_metre, PNG_PHYS_UNIT_METRE)
    chunk_body = b"pHYs" + data
    chunk = struct.pack(">I", len(data)) + chunk_body + struct.pack(">I", zlib.crc32(chunk_body))
    insert_at = PNG_SIGNATURE_BYTES + PNG_IHDR_CHUNK_BYTES
    return png[:insert_at] + chunk + png[insert_at:]


def write_sheet(sheet: dict, out_path: Path, dpi: float) -> tuple[int, int]:
    """Writes the PNG and returns its width and height in pixels."""
    image = sheet_image(sheet, dpi / MM_PER_INCH)
    is_encoded, encoded = cv2.imencode(".png", image)
    if not is_encoded:
        raise OSError(f"cannot encode {out_path}")
    Path(out_path).write_bytes(with_resolution(encoded.tobytes(), dpi))
    height_px, width_px = image.shape[:2]
    return width_px, height_px


def main() -> None:
    parser = argparse.ArgumentParser(description="Draw the printed sheet of C-T1 as an A4 PNG.")
    parser.add_argument("--sheet", type=Path, default=SHEET_FILE, help="sheet description (default: sheet.json)")
    parser.add_argument("--out", type=Path, default=OUT_FILE, help="PNG to write (default: sheet_a4.png)")
    parser.add_argument("--dpi", type=float, default=DEFAULT_DPI, help="resolution of the PNG (default: 300)")
    args = parser.parse_args()
    width_px, height_px = write_sheet(load_sheet(args.sheet), args.out, args.dpi)
    print(f"{args.out}: {width_px} x {height_px} px at {args.dpi:g} dpi")


if __name__ == "__main__":
    main()
