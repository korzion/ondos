#include "ondos/vision/board_calibrator.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <utility>
#include <opencv2/calib3d.hpp>
#include <opencv2/imgproc.hpp>

#include "ondos/vision/aruco_dictionary.h"

namespace ondos::vision {
namespace {

constexpr double kHalf = 0.5;
constexpr double kPi = 3.14159265358979323846;
constexpr double kDegPerRad = 180.0 / kPi;  // as Python's math.degrees
constexpr double kRadPerDeg = kPi / 180.0;  // as Python's math.radians
constexpr std::size_t kPointsPerMarker = 4;
constexpr double kPixelCentreOffset = 0.5;  // OpenCV pixel coordinates are pixel centres; the layout counts areas

// OpenCV gives the corners of a marker as top-left, top-right, bottom-right, bottom-left of the printed marker. The
// markers are printed upright, so "up" is board +y and "right" is board +x. Each pair is the (x, y) direction of that
// corner from the marker centre.
constexpr std::array<std::array<int, 2>, kPointsPerMarker> kMarkerCornerDirections{
    {{-1, 1}, {1, 1}, {1, -1}, {-1, -1}}};

// Corner accuracy matters for the 3 mm target of C-R1.
constexpr auto kCornerRefinement = cv::aruco::CORNER_REFINE_SUBPIX;

cv::aruco::ArucoDetector make_detector(const std::string& marker_dictionary) {
  cv::aruco::DetectorParameters parameters;
  parameters.cornerRefinementMethod = kCornerRefinement;
  return cv::aruco::ArucoDetector(aruco_dictionary(marker_dictionary), parameters);
}

MarkerCornersMm board_corners_mm(const MarkerConfig& marker, double marker_size_mm) {
  const double half_size_mm = marker_size_mm * kHalf;
  MarkerCornersMm corners;
  for (std::size_t i = 0; i < kPointsPerMarker; ++i) {
    corners[i] = {marker.centre_x_mm + kMarkerCornerDirections[i][0] * half_size_mm,
                  marker.centre_y_mm + kMarkerCornerDirections[i][1] * half_size_mm};
  }
  return corners;
}

cv::Point2d transformed(const cv::Matx33d& homography, cv::Point2d point) {
  std::vector<cv::Point2d> points{point};
  cv::perspectiveTransform(points, points, homography);
  return points.front();
}

// Root mean square distance between the mapped marker corners and their known board positions.
double reprojection_error_mm(const cv::Matx33d& homography, const std::vector<cv::Point2f>& image_px,
                             const std::vector<cv::Point2d>& board_mm) {
  std::vector<cv::Point2f> mapped_mm;  // single precision, as OpenCV maps single-precision points
  cv::perspectiveTransform(image_px, mapped_mm, homography);
  double sum_of_squares = 0.0;
  for (std::size_t i = 0; i < mapped_mm.size(); ++i) {
    const double dx_mm = static_cast<double>(mapped_mm[i].x) - board_mm[i].x;
    const double dy_mm = static_cast<double>(mapped_mm[i].y) - board_mm[i].y;
    sum_of_squares += dx_mm * dx_mm + dy_mm * dy_mm;
  }
  return std::sqrt(sum_of_squares / static_cast<double>(mapped_mm.size()));
}

// Pinhole camera matrix from the nominal field of view, principal point in the centre.
cv::Matx33d camera_matrix(cv::Size frame_size_px) {
  const double focal_px = (frame_size_px.width * kHalf) / std::tan(kNominalHorizontalFovDeg * kRadPerDeg * kHalf);
  return {focal_px, 0.0, frame_size_px.width * kHalf, 0.0, focal_px, frame_size_px.height * kHalf, 0.0, 0.0, 1.0};
}

// Distance of the camera from the plate, for the parallax correction (needs the nominal field of view).
double camera_height_mm(cv::Size frame_size_px, const std::vector<cv::Point2f>& image_px,
                        const std::vector<cv::Point2d>& board_mm) {
  std::vector<cv::Point3d> plate_points_mm;
  plate_points_mm.reserve(board_mm.size());
  for (const auto& point : board_mm) {
    plate_points_mm.emplace_back(point.x, point.y, 0.0);
  }
  cv::Mat rotation_vector;
  cv::Mat translation_vector;
  if (!cv::solvePnP(plate_points_mm, image_px, camera_matrix(frame_size_px), cv::noArray(), rotation_vector,
                    translation_vector, false, cv::SOLVEPNP_IPPE)) {
    throw NotCalibratedError("the camera height could not be estimated from the markers");
  }
  cv::Matx33d rotation;
  cv::Rodrigues(rotation_vector, rotation);
  const cv::Vec3d camera_position_mm = -(rotation.t() * cv::Vec3d(translation_vector));
  return std::abs(camera_position_mm[2]);
}

// The mean of each marker's 4 corners, which averages out the corner noise. The image corners are averaged in single
// precision, as numpy averages them in Python.
template <typename Point>
std::vector<Point> marker_centres(const std::vector<Point>& corners) {
  std::vector<Point> centres;
  for (std::size_t first = 0; first + kPointsPerMarker <= corners.size(); first += kPointsPerMarker) {
    Point sum = corners[first];
    for (std::size_t i = 1; i < kPointsPerMarker; ++i) {
      sum += corners[first + i];
    }
    centres.push_back(sum / static_cast<decltype(sum.x)>(kPointsPerMarker));
  }
  return centres;
}

// The normal of the plate (board +z) in the camera frame, from the homography of the marker centres; empty when the
// homography cannot be estimated.
std::optional<cv::Vec3d> plate_normal(cv::Size frame_size_px, const std::vector<cv::Point2f>& image_px,
                                      const std::vector<cv::Point2d>& board_mm) {
  const cv::Mat homography = cv::findHomography(marker_centres(board_mm), marker_centres(image_px));
  if (homography.empty()) {
    return std::nullopt;
  }
  const cv::Matx33d columns = camera_matrix(frame_size_px).inv() * cv::Matx33d(homography);
  const cv::Vec3d first_column(columns(0, 0), columns(1, 0), columns(2, 0));
  const cv::Vec3d second_column(columns(0, 1), columns(1, 1), columns(2, 1));
  const double scale = 2.0 / (cv::norm(first_column) + cv::norm(second_column));
  const cv::Vec3d x_axis = scale * first_column;
  const cv::Vec3d y_axis = scale * second_column;
  const cv::Vec3d z_axis = x_axis.cross(y_axis);
  const cv::Matx33d axes(x_axis[0], y_axis[0], z_axis[0], x_axis[1], y_axis[1], z_axis[1], x_axis[2], y_axis[2],
                         z_axis[2]);
  // The nearest rotation to the axes (u * vt of their SVD); its third column is the plate normal.
  cv::Matx31d singular_values;
  cv::Matx33d u;
  cv::Matx33d vt;
  cv::SVD::compute(axes, singular_values, u, vt);
  const cv::Matx33d rotation = u * vt;
  return cv::Vec3d(rotation(0, 2), rotation(1, 2), rotation(2, 2));
}

}  // namespace

BoardCalibrator::BoardCalibrator(const std::string& marker_dictionary, double marker_size_mm,
                                 const std::vector<MarkerConfig>& markers, cv::Size2d plate_size_mm)
    : detector_(make_detector(marker_dictionary)), plate_size_mm_(plate_size_mm) {
  for (const auto& marker : markers) {
    marker_ids_.push_back(marker.marker_id);
    board_corners_.push_back(board_corners_mm(marker, marker_size_mm));
  }
}

bool BoardCalibrator::is_calibrated() const {
  return homography_.has_value() && frames_without_all_markers_ <= kLastHomographyHoldFrames;
}

int BoardCalibrator::markers_found() const { return markers_found_; }

double BoardCalibrator::reprojection_error_mm() const { return reprojection_error_mm_; }

std::optional<double> BoardCalibrator::camera_height_mm() const { return camera_height_mm_; }

std::optional<double> BoardCalibrator::plate_tilt_deg() const {
  if (!is_calibrated() || !flat_plate_normal_ || !last_points_) {
    return std::nullopt;
  }
  const auto normal = plate_normal(last_frame_size_px_, last_points_->image_px, last_points_->board_mm);
  if (!normal) {
    return std::nullopt;
  }
  const double cosine = normal->dot(*flat_plate_normal_);
  return std::acos(std::clamp(cosine, -1.0, 1.0)) * kDegPerRad;
}

bool BoardCalibrator::is_plate_level() const {
  const auto tilt_deg = plate_tilt_deg();
  return tilt_deg && *tilt_deg < kPlateLevelLimitDeg;
}

cv::Size2d BoardCalibrator::plate_size_mm() const { return plate_size_mm_; }

const std::vector<MarkerCornersMm>& BoardCalibrator::marker_corners_mm() const { return board_corners_; }

cv::Vec2d BoardCalibrator::rectified_px_per_mm(cv::Size size_px) const {
  return {size_px.width / plate_size_mm_.width, size_px.height / plate_size_mm_.height};
}

bool BoardCalibrator::sees_all_markers(const cv::Mat& frame) const {
  return detect_markers(frame).size() == static_cast<std::size_t>(kMarkerCount);
}

bool BoardCalibrator::update(const cv::Mat& frame) {
  register_markers(detect_markers(frame), frame.size());
  return is_calibrated();
}

BoardPoint BoardCalibrator::to_board_mm(double u_px, double v_px) const {
  require_calibrated("pixel -> board");
  const cv::Point2d point_mm = transformed(*homography_, {u_px, v_px});
  return {point_mm.x, point_mm.y};
}

cv::Point2d BoardCalibrator::to_image_px(BoardPoint point_mm) const {
  require_calibrated("board -> pixel");
  return transformed(homography_->inv(), {point_mm.x_mm, point_mm.y_mm});
}

cv::Mat BoardCalibrator::rectify(const cv::Mat& frame, cv::Size size_px) const {
  require_calibrated("pixel -> board");
  const cv::Vec2d scale = rectified_px_per_mm(size_px);
  const cv::Matx33d board_to_image(
      scale[0], 0.0, plate_size_mm_.width * kHalf * scale[0] - kPixelCentreOffset,
      0.0, -scale[1], plate_size_mm_.height * kHalf * scale[1] - kPixelCentreOffset,
      0.0, 0.0, 1.0);
  cv::Mat rectified;
  cv::warpPerspective(frame, rectified, board_to_image * *homography_, size_px);
  return rectified;
}

Calibration BoardCalibrator::calibrate(const cv::Mat& frame) {
  const auto detected = detect_markers(frame);
  if (detected.size() != static_cast<std::size_t>(kMarkerCount)) {
    throw NotCalibratedError("calibrate_camera needs " + std::to_string(kMarkerCount) + " markers, " +
                             std::to_string(detected.size()) + " seen");
  }
  register_markers(detected, frame.size());
  const MarkerPoints points = matching_points(detected);
  if (!homography_) {
    throw NotCalibratedError("the pixel -> board mapping could not be estimated from the markers");
  }
  reprojection_error_mm_ = vision::reprojection_error_mm(*homography_, points.image_px, points.board_mm);
  camera_height_mm_ = vision::camera_height_mm(frame.size(), points.image_px, points.board_mm);
  flat_plate_normal_ = plate_normal(frame.size(), points.image_px, points.board_mm);
  return {reprojection_error_mm_, *camera_height_mm_};
}

std::map<int, std::array<cv::Point2f, 4>> BoardCalibrator::detect_markers(const cv::Mat& frame) const {
  cv::Mat grey = frame;
  if (frame.channels() != 1) {
    cv::cvtColor(frame, grey, cv::COLOR_BGR2GRAY);
  }
  std::vector<std::vector<cv::Point2f>> corners;
  std::vector<int> ids;
  detector_.detectMarkers(grey, corners, ids);
  std::map<int, std::array<cv::Point2f, 4>> seen;
  for (std::size_t i = 0; i < ids.size(); ++i) {
    if (std::find(marker_ids_.begin(), marker_ids_.end(), ids[i]) != marker_ids_.end()) {
      std::copy(corners[i].begin(), corners[i].end(), seen[ids[i]].begin());
    }
  }
  return seen;
}

void BoardCalibrator::register_markers(const std::map<int, std::array<cv::Point2f, 4>>& detected,
                                       cv::Size frame_size_px) {
  markers_found_ = static_cast<int>(detected.size());
  if (detected.size() != static_cast<std::size_t>(kMarkerCount)) {
    // Counting stops once the hold is over, so a long run without markers cannot overflow.
    frames_without_all_markers_ = std::min(frames_without_all_markers_ + 1, kLastHomographyHoldFrames + 1);
    return;
  }
  MarkerPoints points = matching_points(detected);
  const cv::Mat homography = cv::findHomography(points.image_px, points.board_mm);
  homography_ = homography.empty() ? std::nullopt : std::optional<cv::Matx33d>(homography);
  frames_without_all_markers_ = 0;
  last_points_ = std::move(points);
  last_frame_size_px_ = frame_size_px;
}

BoardCalibrator::MarkerPoints BoardCalibrator::matching_points(
    const std::map<int, std::array<cv::Point2f, 4>>& detected) const {
  MarkerPoints points;
  for (const auto& [marker_id, image_corners] : detected) {
    const auto index = static_cast<std::size_t>(
        std::find(marker_ids_.begin(), marker_ids_.end(), marker_id) - marker_ids_.begin());
    for (std::size_t i = 0; i < kPointsPerMarker; ++i) {
      points.image_px.push_back(image_corners[i]);
      points.board_mm.emplace_back(board_corners_[index][i].x_mm, board_corners_[index][i].y_mm);
    }
  }
  return points;
}

void BoardCalibrator::require_calibrated(const char* mapping) const {
  if (!is_calibrated()) {
    throw NotCalibratedError(std::string("the markers are not seen, so there is no ") + mapping + " mapping");
  }
}

}  // namespace ondos::vision
