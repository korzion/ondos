// BoardCalibrator of C · Vision (design document C.5): finds the 4 ArUco markers and keeps the pixel -> board mapping.
//
// The four markers sit on the corners of the maze plate, so they move with the plate: a point mapped through the
// homography is a position in the board frame (D4) even when the plate is tilted.
#pragma once

#include <array>
#include <map>
#include <opencv2/core.hpp>
#include <opencv2/objdetect/aruco_detector.hpp>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "ondos/board_point.h"
#include "ondos/vision/vision_config.h"

namespace ondos::vision {

// C.8: when fewer than 4 markers are seen, the last homography is kept for a short time.
// STARTING VALUE (about 1 s at 30 fps), to be tuned in tests.
constexpr int kLastHomographyHoldFrames = 30;

// The camera height and the plate tilt need the focal length, which depends on the camera (D8 is open).
// STARTING VALUE until the camera is chosen; replace it with the measured field of view (#117, item 6).
constexpr double kNominalHorizontalFovDeg = 60.0;

// Maze scan (5.5): the plate counts as level below this tilt from the markers. The plate hangs on
// fishing lines, which stretch: with level servos it rests up to about 2 deg off.
constexpr double kPlateLevelLimitDeg = 2.5;

// There is no valid pixel -> board mapping: the markers are not (or no longer) seen.
class NotCalibratedError : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

// What calibrate() measured.
struct Calibration {
  double reprojection_error_mm = 0.0;
  double camera_height_mm = 0.0;
};

// The 4 corners of a marker in the board frame, in OpenCV's corner order (top-left, top-right, bottom-right,
// bottom-left of the printed marker).
using MarkerCornersMm = std::array<BoardPoint, 4>;

// Finds the ArUco markers in each frame and converts pixel positions to board positions in mm.
class BoardCalibrator {
 public:
  // Takes the marker and plate fields of the Vision configuration: any type with marker_dictionary, marker_size_mm,
  // markers (MarkerConfig), plate_width_mm and plate_height_mm, so the VisionConfig of #300 is passed as it is. The
  // configuration is checked when it is read: kMarkerCount markers with different IDs.
  // Throws std::invalid_argument when marker_dictionary is not an ArUco dictionary of OpenCV.
  template <typename Config>
  explicit BoardCalibrator(const Config& config)
      : BoardCalibrator(config.marker_dictionary, config.marker_size_mm, config.markers,
                        cv::Size2d(config.plate_width_mm, config.plate_height_mm)) {}

  BoardCalibrator(const std::string& marker_dictionary, double marker_size_mm, const std::vector<MarkerConfig>& markers,
                  cv::Size2d plate_size_mm);

  // True while the homography is valid: all markers seen now, or lost only for kLastHomographyHoldFrames frames.
  [[nodiscard]] bool is_calibrated() const;
  // Configured markers seen in the last frame (0-4).
  [[nodiscard]] int markers_found() const;
  // Quality of the last calibrate(); 0 before the first one.
  [[nodiscard]] double reprojection_error_mm() const;
  // Camera height from the last successful calibrate() (for the parallax correction); empty before that.
  [[nodiscard]] std::optional<double> camera_height_mm() const;

  // Angle between the plate now and the plate at the last calibrate() (which needs the plate flat), in degrees.
  // The level check of the maze scan uses it (5.5). Empty before calibrate(); with markers lost, the value of the last
  // frame with all of them is kept while is_calibrated() allows, then empty.
  //
  // ASSUMPTION (#117): not in the C.5 table. The plate normal comes from the homography through the 4 marker centres
  // and the nominal field of view. solvePnP on the 16 corners is not used: a flat target has two possible poses and
  // the choice flips for a symmetric view. Only the change of the plate normal counts, so the camera mounting does not
  // matter, and a turn of the plate around the vertical axis is not a tilt.
  //
  // LIMIT: a wrong field of view scales the angle, measured = true * tan(FOV_true / 2) / tan(30 degrees). A lens wider
  // than 60 degrees reads too high (safe side), a narrower one too low (unsafe: 50 degrees reads 0.81 times).
  [[nodiscard]] std::optional<double> plate_tilt_deg() const;
  // plate_tilt_deg() below kPlateLevelLimitDeg; an unknown tilt is not level.
  [[nodiscard]] bool is_plate_level() const;

  // Width and height of the whole plate; rectify() returns exactly this area (board frame, centre at the origin).
  [[nodiscard]] cv::Size2d plate_size_mm() const;
  // The 4 corners of each configured marker in the board frame, in the order of the configuration.
  // ASSUMPTION (#50): not in the C.5 table; EditDetector ignores these squares (a printed marker is no hand).
  [[nodiscard]] const std::vector<MarkerCornersMm>& marker_corners_mm() const;
  // Scale of rectify(frame, size_px): pixels per mm along x and along y. Constant over the image.
  [[nodiscard]] cv::Vec2d rectified_px_per_mm(cv::Size size_px) const;

  // Whether this frame shows all configured markers. Changes nothing: for a camera that is not known to be ours (#444).
  [[nodiscard]] bool sees_all_markers(const cv::Mat& frame) const;

  // Looks for the markers in this frame (grey or BGR) and refreshes the homography; true if it is valid.
  bool update(const cv::Mat& frame);

  // Board position of an image pixel. Throws NotCalibratedError without a valid homography.
  [[nodiscard]] BoardPoint to_board_mm(double u_px, double v_px) const;
  // Image pixel of a board position on the plate plane: the inverse of to_board_mm.
  // ASSUMPTION (#52): an addition to C.5, so that OverlayRenderer can draw board positions on the camera image.
  // Throws NotCalibratedError without a valid homography.
  [[nodiscard]] cv::Point2d to_image_px(BoardPoint point_mm) const;

  // The whole plate as a top-down image of size_px, the one image EditDetector and MazeReader use.
  //
  // Layout (fixed): the image covers the plate, x_mm in [-W/2, W/2] and y_mm in [-H/2, H/2] (board frame, D4), with
  // the constant scale (sx, sy) = rectified_px_per_mm(size_px). Column 0 is the left edge (-x), row 0 the far edge
  // (+y). The centre of pixel (column c, row r) is x_mm = -W/2 + (c + 0.5) / sx, y_mm = H/2 - (r + 0.5) / sy.
  // ASSUMPTION (#50): not in the C.5 table; added so that EditDetector and MazeReader share one image.
  // Throws NotCalibratedError without a valid homography.
  [[nodiscard]] cv::Mat rectify(const cv::Mat& frame, cv::Size size_px) const;

  // calibrate_camera (plate flat). Throws NotCalibratedError when not all markers are seen.
  Calibration calibrate(const cv::Mat& frame);

 private:
  // Image corners of a marker (as OpenCV gives them) and their board positions.
  struct MarkerPoints {
    std::vector<cv::Point2f> image_px;
    std::vector<cv::Point2d> board_mm;
  };

  // Image corners of every configured marker seen in the frame, by marker ID.
  [[nodiscard]] std::map<int, std::array<cv::Point2f, 4>> detect_markers(const cv::Mat& frame) const;
  void register_markers(const std::map<int, std::array<cv::Point2f, 4>>& detected, cv::Size frame_size_px);
  // The image corners and their board positions in the same order, 4 per marker, by marker ID.
  [[nodiscard]] MarkerPoints matching_points(const std::map<int, std::array<cv::Point2f, 4>>& detected) const;
  void require_calibrated(const char* mapping) const;

  cv::aruco::ArucoDetector detector_;
  std::vector<int> marker_ids_;                 // in the order of the configuration
  std::vector<MarkerCornersMm> board_corners_;  // same order
  cv::Size2d plate_size_mm_;
  std::optional<cv::Matx33d> homography_;  // pixel -> board mm
  int frames_without_all_markers_ = 0;
  int markers_found_ = 0;
  double reprojection_error_mm_ = 0.0;
  std::optional<double> camera_height_mm_;
  // The last frame with all markers: its marker corners, for plate_tilt_deg().
  std::optional<MarkerPoints> last_points_;
  cv::Size last_frame_size_px_;
  std::optional<cv::Vec3d> flat_plate_normal_;  // plate normal (camera frame) at calibrate(): plate flat
};

}  // namespace ondos::vision
