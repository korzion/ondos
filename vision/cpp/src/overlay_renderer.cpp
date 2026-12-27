#include "ondos/vision/overlay_renderer.h"

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <stdexcept>
#include <utility>

#include "ondos/vision/target_point.h"
#include "ondos/vision/vision_config.h"

namespace ondos::vision {
namespace {

constexpr int kJpegQuality = 80;
constexpr int kCirclePoints = 32;  // a circle on the plate is drawn as a polygon, so it is projected like the walls
constexpr double kHalf = 0.5;
constexpr double kPi = 3.14159265358979323846;

const cv::Scalar kDistanceBgr(200, 200, 200);
const cv::Scalar kTextBgr(255, 255, 255);
const cv::Scalar kTextShadowBgr(0, 0, 0);
constexpr int kLinePx = 2;
constexpr int kThickLinePx = 4;
constexpr int kMeasuredMarkSizePx = 8;
constexpr int kFont = cv::FONT_HERSHEY_SIMPLEX;
constexpr double kFontScale = 0.5;
constexpr double kSmallFontScale = 0.35;
constexpr int kTextPx = 1;
constexpr int kTextShadowPx = 3;
constexpr int kTextMarginPx = 8;
constexpr int kTextLinePx = 18;
constexpr std::size_t kNumberTextSize = 64;

// The kOverlayWidthPx wide colour copy of a frame, and the scale from frame to image pixels.
struct SmallCopy {
  cv::Mat image;
  double scale = 1.0;
};

// Python's round(): halves to the even neighbour.
int round_px(double value) { return static_cast<int>(std::nearbyint(value)); }

SmallCopy small_colour_copy(const cv::Mat& frame) {
  SmallCopy copy;
  copy.scale = static_cast<double>(kOverlayWidthPx) / frame.cols;
  cv::resize(frame, copy.image, cv::Size(kOverlayWidthPx, round_px(frame.rows * copy.scale)), 0.0, 0.0,
             cv::INTER_AREA);
  if (copy.image.channels() == 1) {
    cv::cvtColor(copy.image, copy.image, cv::COLOR_GRAY2BGR);
  }
  return copy;
}

struct SideEnds {
  BoardPoint start_mm;
  BoardPoint end_mm;
};

SideEnds side_ends_mm(const MazeGrid& maze, Cell cell, msg::WallSide side) {
  const double size_mm = maze.cell_size_mm();
  const double left_mm = maze.origin_mm().x_mm + cell.col * size_mm;
  const double near_mm = maze.origin_mm().y_mm + cell.row * size_mm;
  const double right_mm = left_mm + size_mm;
  const double far_mm = near_mm + size_mm;
  switch (side) {
    case msg::WallSide::kN:
      return {{left_mm, far_mm}, {right_mm, far_mm}};
    case msg::WallSide::kE:
      return {{right_mm, near_mm}, {right_mm, far_mm}};
    case msg::WallSide::kS:
      return {{left_mm, near_mm}, {right_mm, near_mm}};
    case msg::WallSide::kW:
      return {{left_mm, near_mm}, {left_mm, far_mm}};
  }
  throw std::logic_error("unknown wall side");
}

// Every wall once: the N and E sides of each cell, the S sides of row 0 and the W sides of column 0.
std::vector<SideEnds> walls_mm(const MazeGrid& maze) {
  std::vector<SideEnds> walls;
  for (int row = 0; row < maze.rows(); ++row) {
    for (int col = 0; col < maze.cols(); ++col) {
      const Cell cell{row, col};
      const auto add_wall = [&](msg::WallSide side, std::uint8_t flag) {
        if ((maze.walls(cell) & flag) != 0) {
          walls.push_back(side_ends_mm(maze, cell, side));
        }
      };
      add_wall(msg::WallSide::kN, kWallNorth);
      add_wall(msg::WallSide::kE, kWallEast);
      if (row == 0) {
        add_wall(msg::WallSide::kS, kWallSouth);
      }
      if (col == 0) {
        add_wall(msg::WallSide::kW, kWallWest);
      }
    }
  }
  return walls;
}

cv::Scalar ball_colour(const BallState& state) {
  if (!state.is_visible) {
    return kBallLostBgr;
  }
  return state.is_predicted ? kBallPredictedBgr : kBallVisibleBgr;
}

// A line of text with a dark outline, to be read on any image.
void draw_text(cv::Mat& image, const std::string& text, cv::Point origin, const cv::Scalar& colour) {
  cv::putText(image, text, origin, kFont, kFontScale, kTextShadowBgr, kTextShadowPx, cv::LINE_AA);
  cv::putText(image, text, origin, kFont, kFontScale, colour, kTextPx, cv::LINE_AA);
}

void draw_lines_at_the_top(cv::Mat& image, const std::vector<std::string>& lines, const cv::Scalar& colour) {
  int baseline_px = kTextMarginPx;
  for (const std::string& line : lines) {
    baseline_px += kTextLinePx;
    draw_text(image, line, {kTextMarginPx, baseline_px}, colour);
  }
}

std::string error_text(double error_mm) {
  char text[kNumberTextSize];
  std::snprintf(text, sizeof(text), "%.2f", error_mm);
  return text;
}

std::string markers_text(int markers_found) {
  return std::to_string(markers_found) + "/" + std::to_string(kMarkerCount);
}

}  // namespace

// Draws board positions (mm, plate plane) on the small image.
class OverlayRenderer::Canvas {
 public:
  Canvas(cv::Mat& image, double scale, const BoardCalibrator& calibrator)
      : image_(image), scale_(scale), calibrator_(calibrator) {}

  void line(const SideEnds& ends_mm, const cv::Scalar& colour, int thickness) const {
    cv::line(image_, px(ends_mm.start_mm), px(ends_mm.end_mm), colour, thickness, cv::LINE_AA);
  }

  void polyline(const std::vector<BoardPoint>& points_mm, const cv::Scalar& colour) const {
    cv::polylines(image_, px(points_mm), false, colour, kLinePx, cv::LINE_AA);
  }

  void outline(const std::vector<BoardPoint>& corners_mm, const cv::Scalar& colour) const {
    cv::polylines(image_, px(corners_mm), true, colour, kLinePx, cv::LINE_AA);
  }

  // A circle on the plate looks like an ellipse when the plate tilts.
  void circle(BoardPoint centre_mm, double radius_mm, const cv::Scalar& colour) const {
    outline(circle_points_mm(centre_mm, radius_mm), colour);
  }

  void filled_circle(BoardPoint centre_mm, double radius_mm, const cv::Scalar& colour) const {
    cv::fillPoly(image_, std::vector<std::vector<cv::Point>>{px(circle_points_mm(centre_mm, radius_mm))}, colour,
                 cv::LINE_AA);
  }

  void cross(BoardPoint centre_mm, const cv::Scalar& colour) const {
    cv::drawMarker(image_, px(centre_mm), colour, cv::MARKER_CROSS, kMeasuredMarkSizePx, kLinePx);
  }

  // Text centred on a board position.
  void text(BoardPoint centre_mm, const std::string& label, const cv::Scalar& colour, double font_scale) const {
    int baseline = 0;
    const cv::Size size_px = cv::getTextSize(label, kFont, font_scale, kTextPx, &baseline);
    const cv::Point centre_px = px(centre_mm);
    cv::putText(image_, label, {centre_px.x - size_px.width / 2, centre_px.y + size_px.height / 2}, kFont, font_scale,
                colour, kTextPx, cv::LINE_AA);
  }

 private:
  [[nodiscard]] cv::Point px(BoardPoint point_mm) const {
    const cv::Point2d frame_px = calibrator_.to_image_px(point_mm);
    return {round_px(frame_px.x * scale_), round_px(frame_px.y * scale_)};
  }

  [[nodiscard]] std::vector<cv::Point> px(const std::vector<BoardPoint>& points_mm) const {
    std::vector<cv::Point> points_px;
    points_px.reserve(points_mm.size());
    for (const BoardPoint& point_mm : points_mm) {
      points_px.push_back(px(point_mm));
    }
    return points_px;
  }

  static std::vector<BoardPoint> circle_points_mm(BoardPoint centre_mm, double radius_mm) {
    std::vector<BoardPoint> points_mm;
    points_mm.reserve(kCirclePoints);
    for (int i = 0; i < kCirclePoints; ++i) {
      const double angle = i * (2.0 * kPi / kCirclePoints);
      points_mm.push_back(
          {centre_mm.x_mm + radius_mm * std::cos(angle), centre_mm.y_mm + radius_mm * std::sin(angle)});
    }
    return points_mm;
  }

  cv::Mat& image_;
  double scale_;
  const BoardCalibrator& calibrator_;
};

OverlayRenderer::OverlayRenderer(const BoardCalibrator& calibrator, const VisionVariables& variables, Clock clock)
    : calibrator_(calibrator), variables_(variables), clock_(std::move(clock)) {}

std::vector<std::uint8_t> OverlayRenderer::render(const cv::Mat& frame, const BallState& state,
                                                  const std::optional<MazeGrid>& maze, const OverlayExtras& extras) {
  std::vector<std::uint8_t> jpeg;
  if (!cv::imencode(".jpg", draw(frame, state, maze, extras), jpeg, {cv::IMWRITE_JPEG_QUALITY, kJpegQuality})) {
    throw std::runtime_error("the overlay could not be encoded as JPEG");
  }
  return jpeg;
}

cv::Mat OverlayRenderer::draw(const cv::Mat& frame, const BallState& state, const std::optional<MazeGrid>& maze,
                              const OverlayExtras& extras) {
  forget_old_wall_hits();
  SmallCopy copy = small_colour_copy(frame);
  if (!calibrator_.is_calibrated()) {
    draw_lines_at_the_top(copy.image, {"markers not seen (" + markers_text(calibrator_.markers_found()) + ")"},
                          kWarningBgr);
    return copy.image;
  }
  const Canvas canvas(copy.image, copy.scale, calibrator_);
  draw_markers(canvas);
  if (maze) {
    draw_maze(canvas, *maze, extras);
  }
  draw_ball(canvas, state, maze, extras.route_points_mm);
  draw_lines_at_the_top(copy.image, status_lines(maze), kTextBgr);
  if (extras.scan_failure_reason) {
    draw_text(copy.image, "scan failed: " + std::string(msg::to_string(*extras.scan_failure_reason)),
              {kTextMarginPx, copy.image.rows - kTextMarginPx}, kWarningBgr);
  }
  return copy.image;
}

void OverlayRenderer::show_wall_hits(const std::vector<msg::VisionEvent>& events) {
  forget_old_wall_hits();  // here too: with image_rate_hz = 0 nothing is drawn
  const double found_s = clock_();
  for (const msg::VisionEvent& event : events) {
    if (event.wall_side) {
      wall_hits_.push_back({found_s, event.cell, *event.wall_side});
    }
  }
}

// ------------------------------------------------------------ parts

void OverlayRenderer::draw_markers(const Canvas& canvas) const {
  const bool is_complete = calibrator_.markers_found() == kMarkerCount;
  for (const MarkerCornersMm& corners_mm : calibrator_.marker_corners_mm()) {
    canvas.outline({corners_mm.begin(), corners_mm.end()}, is_complete ? kMarkersFoundBgr : kMarkersMissingBgr);
  }
}

void OverlayRenderer::draw_maze(const Canvas& canvas, const MazeGrid& maze, const OverlayExtras& extras) const {
  if (extras.distance_steps) {
    draw_distances(canvas, maze, *extras.distance_steps);
  }
  for (const SideEnds& wall_mm : walls_mm(maze)) {
    canvas.line(wall_mm, kOverlayWallBgr, kLinePx);
  }
  for (const DifferingWall& wall : extras.differing_walls) {
    canvas.line(side_ends_mm(maze, wall.cell, wall.side), kDifferingWallBgr, kThickLinePx);
  }
  for (const WallHit& hit : wall_hits_) {
    canvas.line(side_ends_mm(maze, hit.cell, hit.side), kWallHitBgr, kThickLinePx);
  }
  const BoardPoint exit_mm = target_mm(maze, extras.target_cell);
  if (extras.is_on_exit) {
    canvas.filled_circle(exit_mm, maze.exit_radius_mm(), kOverlayExitBgr);
  } else {
    canvas.circle(exit_mm, maze.exit_radius_mm(), kOverlayExitBgr);
  }
  if (const std::optional<Cell> start_cell = maze.start_cell()) {
    canvas.text(maze.cell_centre_mm(*start_cell), "S", kTextBgr, kFontScale);
  }
}

// The steps to the exit in each cell; '-' where the exit cannot be reached.
void OverlayRenderer::draw_distances(const Canvas& canvas, const MazeGrid& maze, const DistanceMap& steps) {
  for (int row = 0; row < maze.rows(); ++row) {
    for (int col = 0; col < maze.cols(); ++col) {
      const int cell_steps = steps.at(static_cast<std::size_t>(row)).at(static_cast<std::size_t>(col));
      canvas.text(maze.cell_centre_mm({row, col}), cell_steps == kUnreachableSteps ? "-" : std::to_string(cell_steps),
                  kDistanceBgr, kSmallFontScale);
    }
  }
}

void OverlayRenderer::draw_ball(const Canvas& canvas, const BallState& state, const std::optional<MazeGrid>& maze,
                                const std::vector<BoardPoint>& route_points_mm) const {
  const BoardPoint ball_mm{state.x_mm, state.y_mm};
  if (state.is_visible && !route_points_mm.empty()) {
    std::vector<BoardPoint> route_mm{ball_mm};
    route_mm.insert(route_mm.end(), route_points_mm.begin(), route_points_mm.end());
    canvas.polyline(route_mm, kRouteBgr);
  }
  const double diameter_mm =
      maze ? maze->ball_diameter_mm() : variables_.get("ball_diameter_mm").get<double>();
  canvas.circle(ball_mm, diameter_mm * kHalf, ball_colour(state));
  if (state.meas_x_mm && state.meas_y_mm) {
    canvas.cross({*state.meas_x_mm, *state.meas_y_mm}, ball_colour(state));
  }
}

void OverlayRenderer::forget_old_wall_hits() {
  const double oldest_s = clock_() - kWallHitShowS;
  std::vector<WallHit> recent;
  for (const WallHit& hit : wall_hits_) {
    if (hit.found_s >= oldest_s) {
      recent.push_back(hit);
    }
  }
  wall_hits_ = std::move(recent);
}

std::vector<std::string> OverlayRenderer::status_lines(const std::optional<MazeGrid>& maze) const {
  return {"markers " + markers_text(calibrator_.markers_found()) + "  error " +
              error_text(calibrator_.reprojection_error_mm()) + " mm",
          maze ? "maze " + maze->maze_id() : "no maze"};
}

}  // namespace ondos::vision
