// Test data for the maze scan, as vision/tests/maze_layouts.py (#298): the six maze layouts of the team, and top-down
// images drawn from them.
//
// The layouts are copied from the team's maze sheet: '#' wall, '.' open, 'x' start, 'E' exit; the top line is the
// back (+y). Cell (row r, col c) is text line 2 * (7 - r) + 1, character 2 * c + 1. The expected MazeGrid of every
// test comes from this text, never from MazeReader.
#pragma once

#include <opencv2/core.hpp>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "ondos/board_point.h"
#include "ondos/maze_grid.h"
#include "ondos/vision/vision_config.h"

namespace ondos::vision::tests {

// The grid of the team's maze sheet.
extern const MazeGridConfig kGrid;
constexpr double kPlateWidthMm = 300.0;
constexpr double kPlateHeightMm = 300.0;
constexpr double kPxPerMm = 2.0;  // the scan resolution of MazeReader, written out again so the test does not use it
constexpr double kBallDiameterMm = 14.0;
constexpr double kPieceGapMm = 0.5;  // wall pieces meet with a small gap at the grid nodes

// A colour as OpenCV's HSV (hue 0-179).
struct Hsv {
  int h = 0;
  int s = 0;
  int v = 0;
};

const cv::Scalar kFloorBgr(25, 25, 25);    // the black plate
const cv::Scalar kWallBgr(235, 235, 235);  // the white walls
constexpr Hsv kExitHsv{72, 198, 204};     // the green of the exit square (about #2ECC71)
// A light red ball, inside the default ball_* range of config/variables.json: as bright as a wall in grey, so only
// its colour keeps it out of the walls. Red lies on both ends of the hue circle, so the tests use a hue below 179
// and one past 0.
constexpr Hsv kBallHsv{176, 125, 255};
constexpr Hsv kBallHsvPastZero{3, 125, 255};

// (maze_id, text) of the six layouts, in order.
const std::vector<std::pair<std::string, std::string>>& layouts();

// The MazeGrid of a text layout, with the grid of kGrid; the perimeter (and its exit gap) is closed.
MazeGrid maze_from_text(const std::string& maze_id, const std::string& text);
std::vector<MazeGrid> all_mazes();

cv::Size image_size_px();

// (column, row) in the rectified image, from the layout of BoardCalibrator::rectify.
cv::Point2d to_px(double x_mm, double y_mm);

cv::Scalar bgr_of(Hsv hsv);

struct SceneOptions {
  // Only the white wall tops are drawn, shifted outward as a camera above the board centre sees them; their sides
  // stay dark, as under a lamp above the plate. Without it: the walls as seen straight down.
  std::optional<double> camera_height_mm;
  std::optional<BoardPoint> ball_mm;
  std::optional<BoardPoint> exit_mm;     // moves the green square (default: the maze's exit)
  std::optional<double> exit_side_mm;    // resizes it (default: kGrid.exit_marker_side_mm)
  double noise_sigma = 0.0;              // camera noise; follows the seed, but not Python's numbers
  unsigned int seed = 0;
  Hsv ball_hsv = kBallHsv;
};

// A rectified top-down colour image (BGR) of the maze plate.
cv::Mat scene(const MazeGrid& maze, const SceneOptions& options = {});

struct WallSegment {
  BoardPoint start_mm;
  BoardPoint end_mm;
};

// Each inner wall as one segment per cell edge, shortened by the gap at the nodes.
std::vector<WallSegment> inner_wall_segments(const MazeGrid& maze);

// Python's round(): halves to the even neighbour, as OpenCV's drawing in the Python tests got its pixels.
int round_half_even(double value);

// What MazeReader needs of BoardCalibrator; rectify() gives back the prepared top-down image.
class StubCalibrator {
 public:
  explicit StubCalibrator(bool is_calibrated = true, std::optional<double> camera_height_mm = std::nullopt);

  [[nodiscard]] bool is_calibrated() const;
  [[nodiscard]] std::optional<double> camera_height_mm() const;
  [[nodiscard]] cv::Size2d plate_size_mm() const;
  [[nodiscard]] cv::Vec2d rectified_px_per_mm(cv::Size size_px) const;
  // Throws std::invalid_argument when the image does not have the scan size.
  [[nodiscard]] cv::Mat rectify(const cv::Mat& frame, cv::Size size_px) const;

 private:
  bool is_calibrated_;
  std::optional<double> camera_height_mm_;
};

}  // namespace ondos::vision::tests
