#include "ondos/vision/ball_tracker.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <opencv2/imgproc.hpp>
#include <string_view>

#include "ondos/vision/hsv_range.h"

namespace ondos::vision {
namespace {

using ColourVariables = std::array<std::string_view, 3>;  // hue, saturation, value
constexpr ColourVariables kLowestColourVariables{"ball_h_min", "ball_s_min", "ball_v_min"};
constexpr ColourVariables kHighestColourVariables{"ball_h_max", "ball_s_max", "ball_v_max"};

// The (H, S, V) of three colour variables; their ranges (C.7) keep every value inside one byte.
cv::Vec3b colour_of(const VisionVariables& variables, const ColourVariables& names) {
  const auto channel = [&](std::size_t index) {
    return static_cast<unsigned char>(variables.get(names[index]).get<int>());
  };
  return {channel(0), channel(1), channel(2)};
}

}  // namespace

BallTracker::BallTracker(const VisionVariables& variables, const BoardCalibrator& calibrator)
    : variables_(variables),
      calibrator_(calibrator),
      // C.7 uses a new ball_diameter_mm from the next read_maze, so the variable is read here only for the start;
      // after each valid scan VisionNode gives the maze's value to set_ball_diameter_mm().
      ball_diameter_mm_(variables.get("ball_diameter_mm").get<double>()),
      filter_(variables.get("filter_noise").get<double>(), variables.get("lost_timeout_ms").get<double>()) {}

void BallTracker::set_ball_diameter_mm(double diameter_mm) { ball_diameter_mm_ = diameter_mm; }

BallState BallTracker::update(const cv::Mat& frame, double t_s) {
  // ASSUMPTION (#47): meas_x_mm and meas_y_mm (IF-04: the unfiltered measurement) are parallax corrected, like x_mm
  // and y_mm: they are what the filter gets.
  const std::optional<BoardPoint> measured_mm = measure(frame);
  use_live_filter_settings();
  const BallEstimate estimate = filter_.update(measured_mm, t_s);
  BallState state;
  state.x_mm = estimate.x_mm;
  state.y_mm = estimate.y_mm;
  state.vx_mm_s = estimate.vx_mm_s;
  state.vy_mm_s = estimate.vy_mm_s;
  state.is_visible = estimate.is_visible;
  state.is_predicted = estimate.is_predicted;
  if (measured_mm) {
    state.meas_x_mm = measured_mm->x_mm;
    state.meas_y_mm = measured_mm->y_mm;
  }
  return state;
}

void BallTracker::use_live_filter_settings() {
  filter_.set_filter_noise(variables_.get("filter_noise").get<double>());
  filter_.set_lost_timeout_ms(variables_.get("lost_timeout_ms").get<double>());
}

std::optional<BoardPoint> BallTracker::measure(const cv::Mat& frame) const {
  if (!calibrator_.is_calibrated()) {
    return std::nullopt;  // without the pixel -> board mapping neither the size nor the position is known
  }
  const std::optional<cv::Point2d> ball_centre_px = find_ball_px(frame);
  if (!ball_centre_px) {
    return std::nullopt;
  }
  return correct_parallax(calibrator_.to_board_mm(ball_centre_px->x, ball_centre_px->y));
}

BoardPoint BallTracker::correct_parallax(BoardPoint seen_mm) const {
  const std::optional<double> camera_height_mm = calibrator_.camera_height_mm();
  if (!camera_height_mm) {
    // ASSUMPTION (#47): the camera height comes from calibrate_camera. Before it has run nothing is corrected.
    return seen_mm;
  }
  // ASSUMPTION (#47): the camera is above the board origin (C.4: fixed above the maze centre) and the plate is level.
  // The ball centre is half a diameter above the plate, so it is seen further from the origin than it is.
  const double ball_centre_height_mm = ball_diameter_mm_ / 2;
  const double scale = (*camera_height_mm - ball_centre_height_mm) / *camera_height_mm;
  return {seen_mm.x_mm * scale, seen_mm.y_mm * scale};
}

std::optional<cv::Point2d> BallTracker::find_ball_px(const cv::Mat& frame) const {
  std::optional<cv::Point2d> ball_centre_px;
  double smallest_size_error_mm = kBallSizeTolerance * ball_diameter_mm_;
  for (const auto& contour : ball_coloured_contours(frame)) {
    const cv::Moments moments = cv::moments(contour);
    const double area_px2 = moments.m00;
    if (area_px2 <= 0.0) {  // a single pixel or a line has no area and no centre
      continue;
    }
    const cv::Point2d centre_px(moments.m10 / area_px2, moments.m01 / area_px2);
    if (!is_on_the_plate(centre_px)) {
      continue;
    }
    const double size_error_mm = std::abs(diameter_mm(centre_px, area_px2) - ball_diameter_mm_);
    if (size_error_mm <= smallest_size_error_mm) {
      ball_centre_px = centre_px;
      smallest_size_error_mm = size_error_mm;
    }
  }
  return ball_centre_px;
}

bool BallTracker::is_on_the_plate(cv::Point2d centre_px) const {
  const BoardPoint centre_mm = calibrator_.to_board_mm(centre_px.x, centre_px.y);
  const cv::Size2d plate_size_mm = calibrator_.plate_size_mm();
  return std::abs(centre_mm.x_mm) <= plate_size_mm.width / 2 && std::abs(centre_mm.y_mm) <= plate_size_mm.height / 2;
}

double BallTracker::diameter_mm(cv::Point2d centre_px, double area_px2) const {
  const double radius_px = std::sqrt(area_px2 / CV_PI);
  const BoardPoint left_mm = calibrator_.to_board_mm(centre_px.x - radius_px, centre_px.y);
  const BoardPoint right_mm = calibrator_.to_board_mm(centre_px.x + radius_px, centre_px.y);
  return std::hypot(right_mm.x_mm - left_mm.x_mm, right_mm.y_mm - left_mm.y_mm);
}

std::vector<std::vector<cv::Point>> BallTracker::ball_coloured_contours(const cv::Mat& frame) const {
  cv::Mat hsv;
  cv::cvtColor(frame, hsv, cv::COLOR_BGR2HSV);
  const cv::Mat mask = in_hsv_range(hsv, colour_of(variables_, kLowestColourVariables),
                                    colour_of(variables_, kHighestColourVariables));
  std::vector<std::vector<cv::Point>> contours;
  cv::findContours(mask, contours, cv::RETR_EXTERNAL, cv::CHAIN_APPROX_SIMPLE);
  return contours;
}

}  // namespace ondos::vision
