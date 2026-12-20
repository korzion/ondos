// The printed sheet of C-T1 (#307): markers, crosshairs and rings at the known positions, as
// vision/fixtures/C-T1/make_sheet.py draws it. The test draws it at test time from sheet.json (the texture of the
// simulated clips), and write_sheet() writes the A4 PNG, so an edited sheet.json can be printed
// (`vision_make_sheet`).
//
// ASSUMPTION (#53): the sheet is A4 and carries its own marker layout (the 300 mm layout of vision_config.json does
// not fit on A4), and the 9 positions are a 3 x 3 grid with 50 mm spacing around the page centre. Both come from
// sheet.json, which the instructor can edit. The board frame has its origin at the page centre, +x right and +y to the
// far edge. The sheet has no red or green, because Vision looks for the ball (red) and the exit marker (green) by
// colour.
#pragma once

#include <filesystem>
#include <opencv2/core.hpp>
#include <string>
#include <vector>

#include "ondos/vision/vision_config.h"

namespace ondos::vision::tests {

constexpr double kSheetDefaultDpi = 300.0;
constexpr double kMmPerInch = 25.4;

struct SheetPosition {
  std::string name;
  double x_mm = 0.0;
  double y_mm = 0.0;
};

// sheet.json of C-T1.
struct Sheet {
  double page_width_mm = 0.0;
  double page_height_mm = 0.0;
  std::string marker_dictionary;
  double marker_size_mm = 0.0;
  std::vector<MarkerConfig> markers;
  double crosshair_arm_mm = 0.0;
  double ring_diameter_mm = 0.0;
  std::vector<SheetPosition> positions;
};

// Reads sheet.json. A missing field, a marker count other than 4 or no position throws std::invalid_argument with
// the text of make_sheet.py's ValueError ("<path>: missing field 'markers'"). A file that is not JSON or a field of
// the wrong type ("x_mm": "10") throws std::invalid_argument too, "<path>: " and nlohmann's text: Python loads such a
// sheet and fails later, at its first use of the value.
Sheet load_sheet(const std::filesystem::path& path);

// The whole page as a BGR image on a white ground.
cv::Mat sheet_image(const Sheet& sheet, double px_per_mm);

// Column and row (continuous, pixel area counted) of a board point.
cv::Point2d sheet_board_to_pixel(const Sheet& sheet, double px_per_mm, double x_mm, double y_mm);

// The PNG with a pHYs chunk right after IHDR, so a printer knows the size (OpenCV writes none).
std::vector<unsigned char> with_resolution(std::vector<unsigned char> png, double dpi);

// Writes the PNG at dpi and returns its size in pixels. Throws std::runtime_error when it cannot be written.
cv::Size write_sheet(const Sheet& sheet, const std::filesystem::path& out_path, double dpi);

}  // namespace ondos::vision::tests
