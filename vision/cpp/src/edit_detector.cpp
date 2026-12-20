#include "ondos/vision/edit_detector.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <opencv2/imgproc.hpp>

namespace ondos::vision {
namespace {

constexpr int kBlurKernelPx = 3;
constexpr int kMotionOpenKernelPx = 3;  // removes single noisy pixels
// A 2 mm wall is only about 1.6 px wide in the 160 x 120 copy, so walls (also moved ones) vanish when the bright areas
// are opened with this larger kernel; a hand stays. The ball (about 14 mm) stays below edit_min_area_mm2.
constexpr int kBlobOpenKernelPx = 7;
constexpr double kPixelCentreOffset = 0.5;  // the layout of BoardCalibrator::rectify counts pixel areas
constexpr double kHalf = 0.5;
constexpr double kPi = 3.14159265358979323846;
constexpr unsigned char kMasked = 1;
constexpr double kFullTurnDeg = 360.0;

// Each wall side as (x0, y0, x1, y1) in cell units from the cell's origin corner: north is the top edge, east the
// right edge, and so on.
struct WallSide {
  std::uint8_t flag;
  std::array<int, 4> ends;
};
constexpr std::array<WallSide, 4> kWallSides{{{kWallNorth, {0, 1, 1, 1}},
                                              {kWallEast, {1, 0, 1, 1}},
                                              {kWallSouth, {0, 0, 1, 0}},
                                              {kWallWest, {0, 0, 0, 1}}}};

// Python's round() of a pixel coordinate: halves to the even neighbour.
int round_half_even(double value) { return static_cast<int>(std::nearbyint(value)); }

cv::Mat prepared(const cv::Mat& frame) {
  cv::Mat grey = frame;
  if (frame.channels() != 1) {
    cv::cvtColor(frame, grey, cv::COLOR_BGR2GRAY);
  }
  cv::Mat blurred;
  cv::GaussianBlur(grey, blurred, {kBlurKernelPx, kBlurKernelPx}, 0);
  return blurred;
}

// The number of pixels left after opening the mask with a square kernel.
int opened_area_px(const cv::Mat& mask, int kernel_px) {
  cv::Mat opened;
  cv::morphologyEx(mask, opened, cv::MORPH_OPEN, cv::Mat::ones(kernel_px, kernel_px, CV_8UC1));
  return cv::countNonZero(opened);
}

int motion_area_px(const cv::Mat& previous, const cv::Mat& current, const cv::Mat& ignored) {
  cv::Mat difference;
  cv::absdiff(previous, current, difference);
  return opened_area_px((difference > kMotionLevel) & (ignored == 0), kMotionOpenKernelPx);
}

int bright_blob_area_px(const cv::Mat& current, const cv::Mat& ignored) {
  return opened_area_px((current > kFloorMaxLevel) & (ignored == 0), kBlobOpenKernelPx);
}

}  // namespace

EditSettings edit_settings_from(const VisionVariables& variables) {
  EditSettings settings;
  settings.edit_detection_enabled = variables.get("edit_detection_enabled").get<bool>();
  settings.occluded_frames = variables.get("occluded_frames").get<int>();
  settings.edit_min_area_mm2 = variables.get("edit_min_area_mm2").get<double>();
  settings.edit_enter_frames = variables.get("edit_enter_frames").get<int>();
  settings.edit_clear_time_s = variables.get("edit_clear_time_s").get<double>();
  settings.ball_diameter_mm = variables.get("ball_diameter_mm").get<double>();
  return settings;
}

EditDetector::EditDetector(const EditSettings& settings, cv::Size2d plate_size_mm, Clock clock,
                           std::vector<MarkerCornersMm> marker_corners_mm)
    : settings_(settings),
      plate_size_mm_(plate_size_mm),
      clock_(std::move(clock)),
      marker_corners_mm_(std::move(marker_corners_mm)) {}

void EditDetector::set_settings(const EditSettings& settings) { settings_ = settings; }

EditObservation EditDetector::observation() const {
  if (is_occluded_) {
    return {msg::EditState::kOccluded, msg::EditReason::kMarkersHidden, false};
  }
  if (is_hand_) {
    return {msg::EditState::kHandPresent, msg::EditReason::kHand, false};
  }
  return {msg::EditState::kClear, std::nullopt, is_rescan_due()};
}

std::optional<EditCheck> EditDetector::last_check() const { return last_check_; }

void EditDetector::set_maze(const MazeGrid& maze) {
  const bool is_first_maze = !maze_.has_value();
  maze_ = maze;
  static_masks_.clear();
  if (is_first_maze) {
    hand_checks_ = 0;
    is_hand_ = false;
    is_edit_pending_ = false;
  }
}

EditObservation EditDetector::update(const cv::Mat& frame, int markers_found, std::optional<BoardPoint> ball_mm) {
  last_check_.reset();
  if (!settings_.edit_detection_enabled) {
    reset();
    return observation();
  }
  if (markers_found < kMarkerCount) {
    note_missing_markers();
    return observation();
  }
  markers_missing_frames_ = 0;
  is_occluded_ = false;
  cv::Mat current = prepared(frame);
  if (!previous_.empty()) {
    check_playfield(previous_, current, ignored_mask(current.size(), ball_mm));
  }
  previous_ = std::move(current);
  return observation();
}

void EditDetector::mark_scanned() { is_edit_pending_ = false; }

void EditDetector::note_missing_markers() {
  ++markers_missing_frames_;
  previous_.release();  // a frame without a valid board mapping cannot be compared
  still_since_s_.reset();
  if (markers_missing_frames_ >= settings_.occluded_frames) {
    is_occluded_ = true;
    is_edit_pending_ = true;  // a wall could have been changed behind the occlusion
  }
}

void EditDetector::check_playfield(const cv::Mat& previous, const cv::Mat& current, const cv::Mat& ignored) {
  const double area_mm2_per_px = mm2_per_px(current.size());
  EditCheck check;
  check.motion_mm2 = motion_area_px(previous, current, ignored) * area_mm2_per_px;
  check.bright_blob_mm2 = bright_blob_area_px(current, ignored) * area_mm2_per_px;
  last_check_ = check;
  update_hand(check.bright_blob_mm2 > settings_.edit_min_area_mm2);
  update_stillness(check.motion_mm2 < kStillMaxAreaMm2 && !is_hand_);
}

void EditDetector::update_hand(bool is_candidate) {
  if (is_candidate) {
    ++hand_checks_;
    clear_checks_ = 0;
    if (hand_checks_ >= settings_.edit_enter_frames) {
      is_hand_ = true;
      is_edit_pending_ = true;
    }
    return;
  }
  hand_checks_ = 0;
  ++clear_checks_;
  if (clear_checks_ >= kHandExitChecks) {
    is_hand_ = false;
  }
}

void EditDetector::update_stillness(bool is_still) {
  if (!is_still) {
    still_since_s_.reset();
  } else if (!still_since_s_) {
    still_since_s_ = clock_();
  }
}

bool EditDetector::is_rescan_due() const {
  if (!is_edit_pending_ || !still_since_s_) {
    return false;
  }
  return clock_() - *still_since_s_ >= settings_.edit_clear_time_s;
}

double EditDetector::mm2_per_px(cv::Size size_px) const {
  return (plate_size_mm_.width / size_px.width) * (plate_size_mm_.height / size_px.height);
}

cv::Mat EditDetector::ignored_mask(cv::Size size_px, std::optional<BoardPoint> ball_mm) {
  cv::Mat mask = static_mask(size_px).clone();
  if (ball_mm) {
    const double diameter_mm = maze_ ? maze_->ball_diameter_mm() : settings_.ball_diameter_mm;
    fill_circle(mask, *ball_mm, diameter_mm * kBallMaskFactor);
  }
  return mask;
}

const cv::Mat& EditDetector::static_mask(cv::Size size_px) {
  const std::pair<int, int> key{size_px.width, size_px.height};
  const auto found = static_masks_.find(key);
  if (found != static_masks_.end()) {
    return found->second;
  }
  cv::Mat mask = cv::Mat::zeros(size_px, CV_8UC1);
  for (const auto& corners_mm : marker_corners_mm_) {
    fill_marker(mask, corners_mm);
  }
  if (maze_) {
    draw_walls(mask, *maze_);
    fill_circle(mask, maze_->exit_mm(), maze_->exit_radius_mm());
  }
  return static_masks_.emplace(key, mask).first->second;
}

void EditDetector::draw_walls(cv::Mat& mask, const MazeGrid& maze) const {
  const double tilt_shift_mm = 2 * maze.wall_height_mm() * std::tan(kMaxTiltDeg * (kPi / 180.0));
  const double scale_x = mask.cols / plate_size_mm_.width;
  const double scale_y = mask.rows / plate_size_mm_.height;
  const int thickness_px =
      std::max(1, round_half_even((maze.wall_thickness_mm() + tilt_shift_mm) * (scale_x + scale_y) * kHalf));
  const BoardPoint origin = maze.origin_mm();
  const double cell_mm = maze.cell_size_mm();
  for (int row = 0; row < maze.rows(); ++row) {
    for (int col = 0; col < maze.cols(); ++col) {
      const std::uint8_t flags = maze.walls({row, col});
      for (const WallSide& side : kWallSides) {
        if ((flags & side.flag) == 0) {
          continue;
        }
        const cv::Point start = to_pixel(mask.size(), {origin.x_mm + (col + side.ends[0]) * cell_mm,
                                                       origin.y_mm + (row + side.ends[1]) * cell_mm});
        const cv::Point end = to_pixel(mask.size(), {origin.x_mm + (col + side.ends[2]) * cell_mm,
                                                     origin.y_mm + (row + side.ends[3]) * cell_mm});
        cv::line(mask, start, end, cv::Scalar(kMasked), thickness_px);
      }
    }
  }
}

// The marker square with its white border; the markers are printed upright, so the square is axis-aligned.
void EditDetector::fill_marker(cv::Mat& mask, const MarkerCornersMm& corners_mm) const {
  const auto [low_x, high_x] = std::minmax({corners_mm[0].x_mm, corners_mm[1].x_mm, corners_mm[2].x_mm,
                                            corners_mm[3].x_mm});
  const auto [low_y, high_y] = std::minmax({corners_mm[0].y_mm, corners_mm[1].y_mm, corners_mm[2].y_mm,
                                            corners_mm[3].y_mm});
  const cv::Point top_left = to_pixel(mask.size(), {low_x - kMarkerMaskMarginMm, high_y + kMarkerMaskMarginMm});
  const cv::Point bottom_right = to_pixel(mask.size(), {high_x + kMarkerMaskMarginMm, low_y - kMarkerMaskMarginMm});
  cv::rectangle(mask, top_left, bottom_right, cv::Scalar(kMasked), cv::FILLED);
}

void EditDetector::fill_circle(cv::Mat& mask, BoardPoint centre_mm, double radius_mm) const {
  const double scale_x = mask.cols / plate_size_mm_.width;
  const double scale_y = mask.rows / plate_size_mm_.height;
  const cv::Size axes(std::max(1, round_half_even(radius_mm * scale_x)),
                      std::max(1, round_half_even(radius_mm * scale_y)));
  cv::ellipse(mask, to_pixel(mask.size(), centre_mm), axes, 0, 0, kFullTurnDeg, cv::Scalar(kMasked), cv::FILLED);
}

// Board frame (mm) -> pixel of the rectified image (layout of BoardCalibrator::rectify).
cv::Point EditDetector::to_pixel(cv::Size size_px, BoardPoint point_mm) const {
  const double column = (point_mm.x_mm + plate_size_mm_.width * kHalf) * size_px.width / plate_size_mm_.width -
                        kPixelCentreOffset;
  const double row = (plate_size_mm_.height * kHalf - point_mm.y_mm) * size_px.height / plate_size_mm_.height -
                     kPixelCentreOffset;
  return {round_half_even(column), round_half_even(row)};
}

void EditDetector::reset() {
  previous_.release();
  hand_checks_ = 0;
  clear_checks_ = 0;
  markers_missing_frames_ = 0;
  is_hand_ = false;
  is_occluded_ = false;
  is_edit_pending_ = true;  // switching detection on again counts as an unscanned edit
  still_since_s_.reset();
}

}  // namespace ondos::vision
