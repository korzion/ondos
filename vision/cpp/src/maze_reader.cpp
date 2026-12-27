#include "ondos/vision/maze_reader.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <opencv2/imgproc.hpp>

#include "maze_copy.h"
#include "ondos/vision/hsv_range.h"

namespace ondos::vision {
namespace {

constexpr const char* kScannedMazeId = "scan";  // placeholder: the scan path gives every published maze its real id

constexpr double kScanPxPerMm = 2.0;  // resolution of the rectified image: a 2 mm wall is about 4 px wide
constexpr double kHalf = 0.5;
constexpr double kPixelCentreOffset = 0.5;  // the rectify() layout counts pixel areas, OpenCV pixel centres
constexpr double kMaxGreyLevel = 255.0;

// STARTING VALUES, to be tuned on the real plate and camera (C-T3).
// ASSUMPTION (#48): the exit marker counts as hidden (ball or hand on it) when less than this part of its area is seen.
constexpr double kExitVisibleAreaFraction = 0.8;
constexpr double kEdgeSampleFraction = 0.6;  // only the middle part of an edge is read, not the ends where pieces meet
constexpr double kEdgeMarginMm = 1.0;        // extra width on each side of the band read for a wall
constexpr double kWallFillFraction = 0.5;    // an edge has a wall when at least this part of its length is white
constexpr double kMinWallGreyLevel = 100.0;  // below this nothing is a wall, also when the plate has no wall to split
// ASSUMPTION (#48): before calibrate_camera the camera height is not known; this low height gives a wide band.
constexpr double kFallbackCameraHeightMm = 300.0;

constexpr ColourVariables kLowestExitColour{"exit_h_min", "exit_s_min", "exit_v_min"};
constexpr ColourVariables kHighestExitColour{"exit_h_max", "exit_s_max", "exit_v_max"};
constexpr ColourVariables kLowestBallColour{"ball_h_min", "ball_s_min", "ball_v_min"};
constexpr ColourVariables kHighestBallColour{"ball_h_max", "ball_s_max", "ball_v_max"};

// Python's round(): halves to the even neighbour (the default rounding mode of nearbyint).
int round_half_even(double value) { return static_cast<int>(std::nearbyint(value)); }

// Pixels inside the HSV range of the control variables (lowest names, highest names), C.7.
cv::Mat colour_mask(const cv::Mat& hsv, const VisionVariables& variables, const ColourVariables& lowest_names,
                    const ColourVariables& highest_names) {
  return in_hsv_range(hsv, colour_of(variables, lowest_names), colour_of(variables, highest_names));
}

// Python's slice(first, stop) of an axis of this size: both ends cut to 0 .. size.
cv::Range clipped_range(int first, int stop, int size) {
  const int start = std::clamp(first, 0, size);
  return {start, std::clamp(stop, start, size)};
}

std::uint8_t border_flags(int row, int col, const MazeGridConfig& grid) {
  std::uint8_t flags = 0;
  if (row == 0) {
    flags |= kWallSouth;
  }
  if (row == grid.rows - 1) {
    flags |= kWallNorth;
  }
  if (col == 0) {
    flags |= kWallWest;
  }
  if (col == grid.cols - 1) {
    flags |= kWallEast;
  }
  return flags;
}

}  // namespace

// Pixel <-> board frame of BoardCalibrator::rectify(): column 0 = -x edge, row 0 = +y edge, constant px per mm.
struct MazeReader::Layout {
  double width_mm = 0.0;
  double height_mm = 0.0;
  double px_per_mm_x = 0.0;
  double px_per_mm_y = 0.0;
  cv::Size size_px;

  [[nodiscard]] double mm2_per_px() const { return 1.0 / (px_per_mm_x * px_per_mm_y); }

  // (column, row) of a board point, as OpenCV pixel coordinates.
  [[nodiscard]] cv::Point2d to_px(double x_mm, double y_mm) const {
    return {(x_mm + width_mm * kHalf) * px_per_mm_x - kPixelCentreOffset,
            (height_mm * kHalf - y_mm) * px_per_mm_y - kPixelCentreOffset};
  }

  // Board point of an OpenCV pixel coordinate (column, row).
  [[nodiscard]] BoardPoint to_mm(double column, double row) const {
    return {-width_mm * kHalf + (column + kPixelCentreOffset) / px_per_mm_x,
            height_mm * kHalf - (row + kPixelCentreOffset) / px_per_mm_y};
  }

  // Columns whose centres lie between two x values.
  [[nodiscard]] cv::Range column_range(double low_x_mm, double high_x_mm) const {
    return centres_between(to_px(low_x_mm, 0.0).x, to_px(high_x_mm, 0.0).x, size_px.width);
  }

  // Rows whose centres lie between two y values (row numbers grow towards -y).
  [[nodiscard]] cv::Range row_range(double low_y_mm, double high_y_mm) const {
    return centres_between(to_px(0.0, high_y_mm).y, to_px(0.0, low_y_mm).y, size_px.height);
  }

 private:
  static cv::Range centres_between(double first_px, double last_px, int size) {
    return clipped_range(std::max(static_cast<int>(std::ceil(first_px)), 0),
                         std::max(static_cast<int>(std::floor(last_px)) + 1, 0), size);
  }
};

// One cell edge: the grid line it lies on (across) and where it starts and ends along that line, in mm.
struct MazeReader::Edge {
  bool is_vertical = false;
  double across_mm = 0.0;
  double along_start_mm = 0.0;
  double along_end_mm = 0.0;
};

MazeReader::~MazeReader() = default;
MazeReader::MazeReader(MazeReader&&) noexcept = default;

std::optional<MazeGrid> MazeReader::scan(const cv::Mat& frame, std::optional<Cell> target_cell) {
  last_failure_reason_.reset();
  if (!plate_->is_calibrated()) {
    return fail(msg::EditReason::kMarkersHidden);
  }
  const Layout plate_layout = layout();
  const cv::Mat image = plate_->rectify(frame, plate_layout.size_px);
  cv::Mat hsv;
  cv::cvtColor(image, hsv, cv::COLOR_BGR2HSV);
  const cv::Mat exit_mask = colour_mask(hsv, variables_, kLowestExitColour, kHighestExitColour);
  const std::optional<BoardPoint> exit_centre_mm = find_exit_mm(exit_mask, plate_layout);
  is_exit_marker_found_ = exit_centre_mm.has_value();
  if (!exit_centre_mm && !target_cell) {
    return fail(msg::EditReason::kExitHidden);
  }
  const cv::Mat walls_seen = wall_mask(image, hsv, exit_mask, plate_layout);
  std::optional<MazeGrid> maze = build_maze(read_walls(walls_seen, plate_layout), exit_centre_mm, target_cell);
  if (!maze || !maze->validate()) {
    return fail(msg::EditReason::kScanInvalid);
  }
  return maze;
}

std::optional<MazeGrid> MazeReader::match(const MazeGrid& scan, const std::vector<MazeGrid>& files,
                                          bool is_exit_marker_found) const {
  for (const MazeGrid& maze_file : files) {
    if (is_exit_marker_found ? is_same_layout(scan, maze_file) : is_same_walls(scan, maze_file)) {
      const MazeGrid matched = with_field(maze_file, "ball_diameter_mm", scan.ball_diameter_mm());
      return is_exit_marker_found ? matched : with_exit(matched, scan.exit_cell(), scan.exit_mm());
    }
  }
  return std::nullopt;
}

bool MazeReader::is_exit_marker_found() const { return is_exit_marker_found_; }

std::optional<msg::EditReason> MazeReader::last_failure_reason() const { return last_failure_reason_; }

std::optional<MazeGrid> MazeReader::fail(msg::EditReason reason) {
  last_failure_reason_ = reason;
  return std::nullopt;
}

MazeReader::Layout MazeReader::layout() const {
  const cv::Size2d plate_mm = plate_->plate_size_mm();
  const cv::Size size_px(round_half_even(plate_mm.width * kScanPxPerMm), round_half_even(plate_mm.height * kScanPxPerMm));
  const cv::Vec2d px_per_mm = plate_->rectified_px_per_mm(size_px);
  return {plate_mm.width, plate_mm.height, px_per_mm[0], px_per_mm[1], size_px};
}

// ---- exit

std::optional<BoardPoint> MazeReader::find_exit_mm(const cv::Mat& exit_mask, const Layout& layout) const {
  // Centre of the exit marker, or nothing when it is not (fully enough) visible.
  std::vector<std::vector<cv::Point>> contours;
  cv::findContours(exit_mask, contours, cv::RETR_EXTERNAL, cv::CHAIN_APPROX_SIMPLE);
  if (contours.empty()) {
    return std::nullopt;
  }
  // The first of equally large outlines, as Python's max().
  const auto largest = std::max_element(contours.begin(), contours.end(), [](const auto& left, const auto& right) {
    return cv::contourArea(left) < cv::contourArea(right);
  });
  const cv::Moments moments = cv::moments(*largest);
  const double area_mm2 = moments.m00 * layout.mm2_per_px();
  const double expected_area_mm2 = grid_.exit_marker_side_mm * grid_.exit_marker_side_mm;
  // New guard: an outline without area has no centre (Python divided by zero for an exit_marker_side_mm of 0).
  if (moments.m00 <= 0.0 || area_mm2 < kExitVisibleAreaFraction * expected_area_mm2) {
    return std::nullopt;
  }
  return layout.to_mm(moments.m10 / moments.m00, moments.m01 / moments.m00);
}

// ---- walls

cv::Mat MazeReader::wall_mask(const cv::Mat& image, const cv::Mat& hsv, const cv::Mat& exit_mask,
                              const Layout& layout) const {
  // White pixels of the walls: bright, and not of the ball or the exit colour.
  cv::Mat grey;
  cv::cvtColor(image, grey, cv::COLOR_BGR2GRAY);
  const cv::Mat ball_mask = colour_mask(hsv, variables_, kLowestBallColour, kHighestBallColour);
  const cv::Mat is_floor_or_wall = (ball_mask == 0) & (exit_mask == 0);
  return (grey > wall_grey_level(grey, is_floor_or_wall, layout)) & is_floor_or_wall;
}

double MazeReader::wall_grey_level(const cv::Mat& grey, const cv::Mat& is_floor_or_wall, const Layout& layout) const {
  // Grey level between the black floor and the white walls (Otsu), from the floor and wall pixels of the playing area
  // only: the ball and the exit marker must not move it.
  const cv::Rect area = playing_area_px(layout);
  const cv::Mat area_grey = grey(area);
  const cv::Mat area_mask = is_floor_or_wall(area);
  std::vector<unsigned char> floor_and_walls;
  for (int row = 0; row < area_grey.rows; ++row) {
    const auto* grey_row = area_grey.ptr<unsigned char>(row);
    const auto* mask_row = area_mask.ptr<unsigned char>(row);
    for (int column = 0; column < area_grey.cols; ++column) {
      if (mask_row[column] != 0) {
        floor_and_walls.push_back(grey_row[column]);
      }
    }
  }
  if (floor_and_walls.empty()) {
    return kMaxGreyLevel;
  }
  const cv::Mat values(static_cast<int>(floor_and_walls.size()), 1, CV_8UC1, floor_and_walls.data());
  cv::Mat ignored;
  const double otsu_level = cv::threshold(values, ignored, 0.0, kMaxGreyLevel, cv::THRESH_BINARY | cv::THRESH_OTSU);
  return std::max(otsu_level, kMinWallGreyLevel);
}

cv::Rect MazeReader::playing_area_px(const Layout& layout) const {
  const double far_y_mm = grid_.origin_y_mm + grid_.rows * grid_.cell_size_mm;
  const double right_x_mm = grid_.origin_x_mm + grid_.cols * grid_.cell_size_mm;
  const cv::Point2d far_left = layout.to_px(grid_.origin_x_mm, far_y_mm);
  const cv::Point2d near_right = layout.to_px(right_x_mm, grid_.origin_y_mm);
  const auto clipped = [](double value_px, int size) { return std::clamp(round_half_even(value_px), 0, size); };
  const cv::Range columns = clipped_range(clipped(far_left.x, layout.size_px.width),
                                          clipped(near_right.x, layout.size_px.width), layout.size_px.width);
  const cv::Range rows = clipped_range(clipped(far_left.y, layout.size_px.height),
                                       clipped(near_right.y, layout.size_px.height), layout.size_px.height);
  return {columns.start, rows.start, columns.size(), rows.size()};
}

std::vector<std::vector<int>> MazeReader::read_walls(const cv::Mat& wall_mask, const Layout& layout) const {
  // Wall flags of every cell. Only the inner edges are read; the perimeter is always closed.
  // ASSUMPTION (#48): the perimeter wall is black and part of the plate, so the camera cannot see it.
  std::vector<std::vector<int>> walls(static_cast<std::size_t>(grid_.rows));
  for (int row = 0; row < grid_.rows; ++row) {
    for (int col = 0; col < grid_.cols; ++col) {
      walls[row].push_back(border_flags(row, col, grid_));
    }
  }
  for (int row = 0; row < grid_.rows; ++row) {
    for (int col = 0; col + 1 < grid_.cols; ++col) {
      if (has_wall(wall_mask, layout, vertical_edge(row, col + 1))) {
        walls[row][col] |= kWallEast;
        walls[row][col + 1] |= kWallWest;
      }
    }
  }
  for (int row = 0; row + 1 < grid_.rows; ++row) {
    for (int col = 0; col < grid_.cols; ++col) {
      if (has_wall(wall_mask, layout, horizontal_edge(row + 1, col))) {
        walls[row][col] |= kWallNorth;
        walls[row + 1][col] |= kWallSouth;
      }
    }
  }
  return walls;
}

MazeReader::Edge MazeReader::vertical_edge(int row, int line) const {
  // The edge on the vertical grid line `line` (x), between rows `row` and `row + 1` (y).
  const double y_start_mm = grid_.origin_y_mm + row * grid_.cell_size_mm;
  return {true, grid_.origin_x_mm + line * grid_.cell_size_mm, y_start_mm, y_start_mm + grid_.cell_size_mm};
}

MazeReader::Edge MazeReader::horizontal_edge(int line, int col) const {
  // The edge on the horizontal grid line `line` (y), between columns `col` and `col + 1` (x).
  const double x_start_mm = grid_.origin_x_mm + col * grid_.cell_size_mm;
  return {false, grid_.origin_y_mm + line * grid_.cell_size_mm, x_start_mm, x_start_mm + grid_.cell_size_mm};
}

bool MazeReader::has_wall(const cv::Mat& wall_mask, const Layout& layout, const Edge& edge) const {
  // True when the white part along the middle of the edge's band reaches kWallFillFraction.
  const cv::Mat band = wall_mask(band_px(layout, edge));
  if (band.empty()) {
    return false;
  }
  // Along the edge: the rows of a vertical edge, the columns of a horizontal one.
  const int length_px = edge.is_vertical ? band.rows : band.cols;
  int white_px = 0;
  for (int along = 0; along < length_px; ++along) {
    const cv::Mat across = edge.is_vertical ? band.row(along) : band.col(along);
    white_px += cv::countNonZero(across) > 0 ? 1 : 0;
  }
  return static_cast<double>(white_px) / length_px >= kWallFillFraction;
}

cv::Rect MazeReader::band_px(const Layout& layout, const Edge& edge) const {
  // The band read for an edge: the wall seen from above, base to top, plus a margin. The wall top is seen further from
  // the board centre than its base (the camera is above the centre): by wall_height * distance / camera_height.
  const std::optional<double> measured_height_mm = plate_->camera_height_mm();
  // As Python's `or`: a height of 0 is no height either.
  const double camera_height_mm =
      measured_height_mm && *measured_height_mm != 0.0 ? *measured_height_mm : kFallbackCameraHeightMm;
  const double top_shift_mm = grid_.wall_height_mm * edge.across_mm / camera_height_mm;
  const double half_wall_mm = grid_.wall_thickness_mm * kHalf + kEdgeMarginMm;
  const double across_low_mm = std::min(edge.across_mm, edge.across_mm + top_shift_mm) - half_wall_mm;
  const double across_high_mm = std::max(edge.across_mm, edge.across_mm + top_shift_mm) + half_wall_mm;
  const double skipped_mm = (edge.along_end_mm - edge.along_start_mm) * (1.0 - kEdgeSampleFraction) * kHalf;
  const double along_low_mm = edge.along_start_mm + skipped_mm;
  const double along_high_mm = edge.along_end_mm - skipped_mm;
  const cv::Range rows = edge.is_vertical ? layout.row_range(along_low_mm, along_high_mm)
                                          : layout.row_range(across_low_mm, across_high_mm);
  const cv::Range columns = edge.is_vertical ? layout.column_range(across_low_mm, across_high_mm)
                                             : layout.column_range(along_low_mm, along_high_mm);
  return {columns.start, rows.start, columns.size(), rows.size()};
}

// ---- maze

std::optional<MazeGrid> MazeReader::build_maze(const std::vector<std::vector<int>>& walls,
                                               std::optional<BoardPoint> exit_centre_mm,
                                               std::optional<Cell> target_cell) const {
  // The scanned maze; nothing when the exit marker is outside the grid. Without the marker the exit is the target.
  const Json fields = {
      {"maze_id", kScannedMazeId},
      {"cell_size_mm", grid_.cell_size_mm},
      {"rows", grid_.rows},
      {"cols", grid_.cols},
      {"origin_x_mm", grid_.origin_x_mm},
      {"origin_y_mm", grid_.origin_y_mm},
      {"walls", walls},
      {"wall_thickness_mm", grid_.wall_thickness_mm},
      {"wall_height_mm", grid_.wall_height_mm},
      {"start_cell", nullptr},
      // The exit is set below, with the cell lookup of MazeGrid.
      {"exit_cell", {{"row", 0}, {"col", 0}}},
      {"exit_x_mm", 0.0},
      {"exit_y_mm", 0.0},
      // ASSUMPTION (#48): the exit marker is a square; its inscribed circle is the exit_radius_mm of IF-04.
      {"exit_radius_mm", grid_.exit_marker_side_mm * kHalf},
      // C.7: ball_diameter_mm is used from the next read_maze, so it is read at every scan.
      {"ball_diameter_mm", variables_.get("ball_diameter_mm").get<double>()},
  };
  const MazeGrid maze = MazeGrid::from_json(fields);
  if (!exit_centre_mm) {
    return target_cell ? std::optional<MazeGrid>(with_exit_at_target(maze, *target_cell)) : std::nullopt;
  }
  const std::optional<Cell> exit_cell = maze.cell_of(*exit_centre_mm);
  if (!exit_cell) {
    return std::nullopt;
  }
  return with_exit(maze, *exit_cell, *exit_centre_mm);
}

bool is_same_layout(const MazeGrid& first, const MazeGrid& second) {
  return is_same_walls(first, second) && first.exit_cell() == second.exit_cell();
}

bool is_same_walls(const MazeGrid& first, const MazeGrid& second) {
  if (first.rows() != second.rows() || first.cols() != second.cols() ||
      first.cell_size_mm() != second.cell_size_mm() || first.origin_mm().x_mm != second.origin_mm().x_mm ||
      first.origin_mm().y_mm != second.origin_mm().y_mm) {
    return false;
  }
  for (int row = 0; row < first.rows(); ++row) {
    for (int col = 0; col < first.cols(); ++col) {
      if (first.walls(Cell{row, col}) != second.walls(Cell{row, col})) {
        return false;
      }
    }
  }
  return true;
}

}  // namespace ondos::vision
