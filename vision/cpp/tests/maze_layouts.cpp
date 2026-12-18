#include "maze_layouts.h"

#include <algorithm>
#include <cmath>
#include <opencv2/imgproc.hpp>
#include <random>
#include <sstream>
#include <stdexcept>

namespace ondos::vision::tests {

const MazeGridConfig kGrid{8, 8, 25.0, -100.0, -100.0, 2.0, 10.0, 15.0};

namespace {

constexpr char kWallChar = '#';
constexpr char kStartChar = 'x';
constexpr char kExitChar = 'E';
constexpr double kHalf = 0.5;
constexpr double kPixelCentreOffset = 0.5;  // a pixel's centre, as in BoardCalibrator::rectify
constexpr int kMaxLevel = 255;

std::vector<std::string> lines_of(const std::string& text) {
  std::vector<std::string> lines;
  std::istringstream input(text);
  std::string line;
  while (std::getline(input, line)) {
    if (!line.empty()) {
      lines.push_back(line);
    }
  }
  return lines;
}

Json cell_json(int row, int col) { return Json{{"row", row}, {"col", col}}; }

void fill_rect_mm(cv::Mat& image, BoardPoint corner_a, BoardPoint corner_b, const cv::Scalar& bgr) {
  const cv::Point2d top_left = to_px(std::min(corner_a.x_mm, corner_b.x_mm), std::max(corner_a.y_mm, corner_b.y_mm));
  const cv::Point2d bottom_right =
      to_px(std::max(corner_a.x_mm, corner_b.x_mm), std::min(corner_a.y_mm, corner_b.y_mm));
  cv::rectangle(image, cv::Point(round_half_even(top_left.x), round_half_even(top_left.y)),
                cv::Point(round_half_even(bottom_right.x), round_half_even(bottom_right.y)), bgr, cv::FILLED);
}

// The white top of a wall, seen from above: shifted away from the board centre by the parallax.
void draw_wall(cv::Mat& image, const WallSegment& wall, std::optional<double> camera_height_mm) {
  const double half_mm = kGrid.wall_thickness_mm / 2;
  const bool is_vertical = wall.start_mm.x_mm == wall.end_mm.x_mm;
  const double across_mm = is_vertical ? wall.start_mm.x_mm : wall.start_mm.y_mm;
  const double shift_mm = camera_height_mm ? kGrid.wall_height_mm * across_mm / *camera_height_mm : 0.0;
  const double low_mm = across_mm + shift_mm - half_mm;
  const double high_mm = across_mm + shift_mm + half_mm;
  if (is_vertical) {
    fill_rect_mm(image, {low_mm, wall.start_mm.y_mm}, {high_mm, wall.end_mm.y_mm}, kWallBgr);
  } else {
    fill_rect_mm(image, {wall.start_mm.x_mm, low_mm}, {wall.end_mm.x_mm, high_mm}, kWallBgr);
  }
}

void draw_square(cv::Mat& image, BoardPoint centre_mm, double side_mm, const cv::Scalar& bgr) {
  const double half_mm = side_mm / 2;
  fill_rect_mm(image, {centre_mm.x_mm - half_mm, centre_mm.y_mm - half_mm},
               {centre_mm.x_mm + half_mm, centre_mm.y_mm + half_mm}, bgr);
}

void draw_disc(cv::Mat& image, BoardPoint centre_mm, double diameter_mm, const cv::Scalar& bgr) {
  const cv::Point2d centre_px = to_px(centre_mm.x_mm, centre_mm.y_mm);
  cv::circle(image, cv::Point(round_half_even(centre_px.x), round_half_even(centre_px.y)),
             round_half_even(diameter_mm / 2 * kPxPerMm), bgr, cv::FILLED);
}

// Noise on every value of a continuous 8-bit image, clipped and then truncated as numpy's astype(np.uint8).
void add_noise(cv::Mat& image, double sigma, unsigned int seed) {
  std::mt19937 generator(seed);
  std::normal_distribution<double> noise(0.0, sigma);
  const auto values = image.total() * static_cast<std::size_t>(image.channels());
  uchar* level = image.ptr<uchar>();
  for (std::size_t i = 0; i < values; ++i) {
    level[i] = static_cast<uchar>(std::clamp(level[i] + noise(generator), 0.0, static_cast<double>(kMaxLevel)));
  }
}

}  // namespace

const std::vector<std::pair<std::string, std::string>>& layouts() {
  static const std::vector<std::pair<std::string, std::string>> texts{
      {"maze-1", R"(#################
#x..#.....#...#.#
###.#.###.#.#.#.#
#...#.#.#.#.#...#
#.###.#.#.#.###.#
#...#.#...#...#.#
###.#.#.#####.#.#
#.#...#...#...#.#
#.#######.#.###.#
#.....#...#...#.#
#.###.#.#####.#.#
#...#.#...#...#.#
###.#.###.#.###.#
#...#.....#.#...#
#.#########.#.###
#...........#...#
###############E#)"},
      {"maze-2", R"(#################
#x......#.......#
#####.#.###.###.#
#.#.#.#...#...#.#
#.#.#####.#.#####
#...#.#.........#
###.#.#.#########
#.#.........#...#
#.#.#.#########.#
#...#.#.#...#.#.#
#.#####.#.###.#.#
#.#.#...#.......#
#.#.###.#.###.#.#
#...#.#.#...#.#.#
###.#.#.#.#.#.#.#
#.........#.#.#.#
###############E#)"},
      {"maze-3", R"(#################
#x#.....#.......#
#.#####.#######.#
#.#.#.........#.#
#.#.#.#####.###.#
#.#...#.....#...#
#.#######.#.#.###
#.#.....#.#.....#
#.###.#.#.###.###
#.#...#.....#...#
#.###.#.###.#.###
#...#.#...#.#...#
#.#####.#.#####.#
#.....#.#.#.....#
#####.###.#.#####
#.........#.....#
###############E#)"},
      {"maze-4", R"(#################
#x..........#...#
#####.#.#.###.###
#...#.#.#.....#.#
###.#.#.#####.#.#
#...#.#.#.#...#.#
#.#.#####.#.#.#.#
#.#.......#.#...#
#######.#.#####.#
#.......#...#...#
#######.###.#.###
#.#.#...#.#.....#
#.#.###.#.#####.#
#...#...#.#...#.#
#.#.#.###.#.#.###
#.#.........#...#
###############E#)"},
      {"maze-5", R"(#################
#x..............#
#.#.###.###.###.#
#.#...#...#.#...#
#.###.#.#####.#.#
#...#.#...#...#.#
###.###.###.#####
#.....#.#.......#
#.#.#####.#####.#
#.#.#.........#.#
#.###.#.#.###.#.#
#.#...#.#.#...#.#
###.#.#####.#.###
#...#.....#.#...#
#.#.#############
#.#.............#
###############E#)"},
      {"maze-6", R"(#################
#x..............#
###############.#
#.....#.....#...#
#...#.#.###.#.###
#...#.#.#.#.#.#.#
#.###.#.#.#.#.#.#
#...#...#.#...#.#
###.#####.#####.#
#...#.....#.....#
#.#####.#.#.###.#
#.#.....#...#...#
#.#.#########...#
#.#.#...#.......#
#.#.#.###.#######
#...#...........#
###############E#)"},
  };
  return texts;
}

MazeGrid maze_from_text(const std::string& maze_id, const std::string& text) {
  const auto lines = lines_of(text);
  const int rows = kGrid.rows;
  const int cols = kGrid.cols;
  Json walls = Json::array();
  Json start_cell = nullptr;
  for (int row = 0; row < rows; ++row) {
    Json row_flags = Json::array();
    for (int col = 0; col < cols; ++col) {
      const auto line = static_cast<std::size_t>(2 * (rows - 1 - row) + 1);
      const auto c = static_cast<std::size_t>(2 * col + 1);
      int flags = 0;
      flags |= lines.at(line - 1).at(c) == kWallChar ? kWallNorth : 0;
      const char below = lines.at(line + 1).at(c);
      flags |= below == kWallChar || below == kExitChar ? kWallSouth : 0;
      flags |= lines.at(line).at(c + 1) == kWallChar ? kWallEast : 0;
      flags |= lines.at(line).at(c - 1) == kWallChar ? kWallWest : 0;
      row_flags.push_back(flags);
      if (lines.at(line).at(c) == kStartChar) {
        start_cell = cell_json(row, col);
      }
    }
    walls.push_back(row_flags);
  }
  const int exit_row = 0;  // the exit gap is in the near (bottom) border line
  const int exit_col = static_cast<int>((lines.back().find(kExitChar) - 1) / 2);
  return MazeGrid::from_json(Json{
      {"maze_id", maze_id},
      {"cell_size_mm", kGrid.cell_size_mm},
      {"rows", rows},
      {"cols", cols},
      {"origin_x_mm", kGrid.origin_x_mm},
      {"origin_y_mm", kGrid.origin_y_mm},
      {"walls", walls},
      {"wall_thickness_mm", kGrid.wall_thickness_mm},
      {"wall_height_mm", kGrid.wall_height_mm},
      {"start_cell", start_cell},
      {"exit_cell", cell_json(exit_row, exit_col)},
      {"exit_x_mm", kGrid.origin_x_mm + (exit_col + kHalf) * kGrid.cell_size_mm},
      {"exit_y_mm", kGrid.origin_y_mm + (exit_row + kHalf) * kGrid.cell_size_mm},
      {"exit_radius_mm", kGrid.exit_marker_side_mm / 2},
      {"ball_diameter_mm", kBallDiameterMm},
  });
}

std::vector<MazeGrid> all_mazes() {
  std::vector<MazeGrid> mazes;
  for (const auto& [maze_id, text] : layouts()) {
    mazes.push_back(maze_from_text(maze_id, text));
  }
  return mazes;
}

cv::Size image_size_px() {
  return {round_half_even(kPlateWidthMm * kPxPerMm), round_half_even(kPlateHeightMm * kPxPerMm)};
}

cv::Point2d to_px(double x_mm, double y_mm) {
  return {(x_mm + kPlateWidthMm / 2) * kPxPerMm - kPixelCentreOffset,
          (kPlateHeightMm / 2 - y_mm) * kPxPerMm - kPixelCentreOffset};
}

cv::Scalar bgr_of(Hsv hsv) {
  const cv::Mat pixel(1, 1, CV_8UC3, cv::Scalar(hsv.h, hsv.s, hsv.v));
  cv::Mat bgr;
  cv::cvtColor(pixel, bgr, cv::COLOR_HSV2BGR);
  const auto value = bgr.at<cv::Vec3b>(0, 0);
  return {static_cast<double>(value[0]), static_cast<double>(value[1]), static_cast<double>(value[2])};
}

cv::Mat scene(const MazeGrid& maze, const SceneOptions& options) {
  cv::Mat image(image_size_px(), CV_8UC3, kFloorBgr);
  for (const auto& wall : inner_wall_segments(maze)) {
    draw_wall(image, wall, options.camera_height_mm);
  }
  const BoardPoint exit_mm = options.exit_mm.value_or(maze.exit_mm());
  draw_square(image, exit_mm, options.exit_side_mm.value_or(kGrid.exit_marker_side_mm), bgr_of(kExitHsv));
  if (options.ball_mm) {
    draw_disc(image, *options.ball_mm, kBallDiameterMm, bgr_of(options.ball_hsv));
  }
  if (options.noise_sigma > 0) {
    add_noise(image, options.noise_sigma, options.seed);
  }
  return image;
}

std::vector<WallSegment> inner_wall_segments(const MazeGrid& maze) {
  std::vector<WallSegment> segments;
  const double size_mm = maze.cell_size_mm();
  for (int row = 0; row < maze.rows(); ++row) {
    for (int col = 0; col < maze.cols(); ++col) {
      const double x_mm = maze.origin_mm().x_mm + col * size_mm;
      const double y_mm = maze.origin_mm().y_mm + row * size_mm;
      const auto walls = maze.walls({row, col});
      if (col < maze.cols() - 1 && (walls & kWallEast) != 0) {
        segments.push_back({{x_mm + size_mm, y_mm + kPieceGapMm}, {x_mm + size_mm, y_mm + size_mm - kPieceGapMm}});
      }
      if (row < maze.rows() - 1 && (walls & kWallNorth) != 0) {
        segments.push_back({{x_mm + kPieceGapMm, y_mm + size_mm}, {x_mm + size_mm - kPieceGapMm, y_mm + size_mm}});
      }
    }
  }
  return segments;
}

int round_half_even(double value) { return static_cast<int>(std::nearbyint(value)); }

StubCalibrator::StubCalibrator(bool is_calibrated, std::optional<double> camera_height_mm)
    : is_calibrated_(is_calibrated), camera_height_mm_(camera_height_mm) {}

bool StubCalibrator::is_calibrated() const { return is_calibrated_; }

std::optional<double> StubCalibrator::camera_height_mm() const { return camera_height_mm_; }

cv::Size2d StubCalibrator::plate_size_mm() const { return {kPlateWidthMm, kPlateHeightMm}; }

cv::Vec2d StubCalibrator::rectified_px_per_mm(cv::Size size_px) const {
  return {size_px.width / kPlateWidthMm, size_px.height / kPlateHeightMm};
}

cv::Mat StubCalibrator::rectify(const cv::Mat& frame, cv::Size size_px) const {
  if (frame.size() != size_px) {
    throw std::invalid_argument("the test image must have the scan size");
  }
  return frame;
}

}  // namespace ondos::vision::tests
