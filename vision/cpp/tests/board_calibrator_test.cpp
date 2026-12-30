// Unit tests of BoardCalibrator (#301) on synthetic frames: the 4 markers drawn through a known plate -> image mapping,
// as vision/tests/test_board_calibrator.py. They check the results against the drawn truth; the comparison test checks
// that they are the results of the Python calibrator.
#include <gtest/gtest.h>

#include <cmath>
#include <cstddef>
#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/objdetect/aruco_dictionary.hpp>
#include <set>
#include <stdexcept>
#include <utility>
#include <vector>

#include "ondos/vision/aruco_dictionary.h"
#include "ondos/vision/board_calibrator.h"
#include "plate_config.h"

namespace ondos::vision::tests {
namespace {

constexpr int kFrameWidthPx = 640;
constexpr int kFrameHeightPx = 480;
constexpr double kPixelsPerMm = 1.4;
constexpr int kMarkerPixelSize = 100;
constexpr unsigned char kGrey = 128;
constexpr unsigned char kWhite = 255;
constexpr double kPointToleranceMm = 0.2;         // to_board_mm on a synthetic frame (the drawing is exact to ~0.03 mm)
constexpr double kReprojectionToleranceMm = 0.5;  // corner detection on the small synthetic markers: about 0.3 px
constexpr double kPixelCentreOffset = 0.5;
constexpr double kHeightToleranceMm = 15.0;
constexpr double kCameraHeightMm = 400.0;
constexpr double kFocalPx = kPixelsPerMm * kCameraHeightMm;  // 560 px: about the nominal field of view of 60 degrees
constexpr double kTiltToleranceDeg = 0.5;  // exact synthetic frames; the level limit of the maze scan is 2.5 degrees
constexpr double kFlatToleranceDeg = 0.1;
constexpr double kPi = 3.14159265358979323846;

const PlateConfig& real_plate() {
  static const PlateConfig config = read_plate_config(ONDOS_VISION_CONFIG);
  return config;
}

double radians(double degrees) { return degrees * kPi / 180.0; }
double degrees(double radians) { return radians * 180.0 / kPi; }

// Top-down view: board +x is image right, board +y is image up, the board centre is the image centre plus the offset.
cv::Matx33d board_to_pixel_matrix(cv::Point2d offset_px = {}) {
  return {kPixelsPerMm, 0.0, kFrameWidthPx / 2.0 + offset_px.x,
          0.0, -kPixelsPerMm, kFrameHeightPx / 2.0 + offset_px.y,
          0.0, 0.0, 1.0};
}

// Plate rotation: tilt around the board x axis, then around the y axis, then around the vertical axis.
cv::Matx33d rotation_matrix(double tilt_x_deg, double tilt_y_deg, double yaw_deg = 0.0) {
  const double ax = radians(tilt_x_deg);
  const double ay = radians(tilt_y_deg);
  const double az = radians(yaw_deg);
  const cv::Matx33d rot_x(1, 0, 0, 0, std::cos(ax), -std::sin(ax), 0, std::sin(ax), std::cos(ax));
  const cv::Matx33d rot_y(std::cos(ay), 0, std::sin(ay), 0, 1, 0, -std::sin(ay), 0, std::cos(ay));
  const cv::Matx33d rot_z(std::cos(az), -std::sin(az), 0, std::sin(az), std::cos(az), 0, 0, 0, 1);
  return rot_z * rot_y * rot_x;
}

struct View {
  double tilt_x_deg = 0.0;
  double tilt_y_deg = 0.0;
  double yaw_deg = 0.0;
  cv::Point2d shift_mm;
  double focal_px = kFocalPx;
};

View tilt(double tilt_x_deg, double tilt_y_deg) {
  View view;
  view.tilt_x_deg = tilt_x_deg;
  view.tilt_y_deg = tilt_y_deg;
  return view;
}

// Pinhole camera kCameraHeightMm above the plate centre, looking straight down; the plate is rotated about its centre.
cv::Matx33d tilted_board_to_pixel(const View& view = {}) {
  const cv::Matx33d to_camera = cv::Matx33d::diag({1.0, -1.0, -1.0}) *
                                rotation_matrix(view.tilt_x_deg, view.tilt_y_deg, view.yaw_deg);
  const cv::Matx33d camera(view.focal_px, 0.0, kFrameWidthPx / 2.0, 0.0, view.focal_px, kFrameHeightPx / 2.0,
                           0.0, 0.0, 1.0);
  const cv::Matx33d columns(to_camera(0, 0), to_camera(0, 1), view.shift_mm.x,
                            to_camera(1, 0), to_camera(1, 1), -view.shift_mm.y,
                            to_camera(2, 0), to_camera(2, 1), kCameraHeightMm);
  const cv::Matx33d matrix = camera * columns;
  return matrix * (1.0 / matrix(2, 2));
}

// The angle between the plate normal and the vertical.
double true_tilt_deg(double tilt_x_deg, double tilt_y_deg) {
  return degrees(std::acos(rotation_matrix(tilt_x_deg, tilt_y_deg)(2, 2)));
}

cv::Point2d pixel_of(const cv::Matx33d& board_to_pixel, double x_mm, double y_mm) {
  std::vector<cv::Point2d> points{{x_mm, y_mm}};
  cv::perspectiveTransform(points, points, board_to_pixel);
  return points.front();
}

// A grey frame with the configured markers drawn where board_to_pixel puts them.
cv::Mat draw_frame(const PlateConfig& config, const cv::Matx33d& board_to_pixel, const std::set<int>& hidden_ids = {}) {
  const cv::aruco::Dictionary dictionary = aruco_dictionary(config.marker_dictionary);
  const cv::Size frame_size(kFrameWidthPx, kFrameHeightPx);
  cv::Mat frame(frame_size, CV_8UC1, cv::Scalar(kGrey));
  const double half_mm = config.marker_size_mm / 2;
  for (const auto& marker : config.markers) {
    if (hidden_ids.count(marker.marker_id) != 0) {
      continue;
    }
    cv::Mat image;
    cv::aruco::generateImageMarker(dictionary, marker.marker_id, kMarkerPixelSize, image);
    // warpPerspective counts pixel centres: the marker image spans -0.5 .. kMarkerPixelSize - 0.5.
    const auto edge = static_cast<float>(kMarkerPixelSize - kPixelCentreOffset);
    const auto start = static_cast<float>(-kPixelCentreOffset);
    const std::vector<cv::Point2f> source{{start, start}, {edge, start}, {edge, edge}, {start, edge}};
    std::vector<cv::Point2f> target{
        {static_cast<float>(marker.centre_x_mm - half_mm), static_cast<float>(marker.centre_y_mm + half_mm)},
        {static_cast<float>(marker.centre_x_mm + half_mm), static_cast<float>(marker.centre_y_mm + half_mm)},
        {static_cast<float>(marker.centre_x_mm + half_mm), static_cast<float>(marker.centre_y_mm - half_mm)},
        {static_cast<float>(marker.centre_x_mm - half_mm), static_cast<float>(marker.centre_y_mm - half_mm)}};
    cv::perspectiveTransform(target, target, board_to_pixel);
    const cv::Mat warp = cv::getPerspectiveTransform(source, target);
    cv::Mat warped;
    cv::Mat mask;
    cv::warpPerspective(image, warped, warp, frame_size);
    cv::warpPerspective(cv::Mat(image.size(), CV_8UC1, cv::Scalar(kWhite)), mask, warp, frame_size);
    warped.copyTo(frame, mask);
  }
  return frame;
}

std::set<int> first_marker() { return {real_plate().markers.front().marker_id}; }

BoardCalibrator calibrated_on_flat_plate(const View& flat_view = {}) {
  BoardCalibrator calibrator(real_plate());
  calibrator.calibrate(draw_frame(real_plate(), tilted_board_to_pixel(flat_view)));
  return calibrator;
}

TEST(BoardCalibrator, NotCalibratedBeforeAnyFrame) {
  const BoardCalibrator calibrator(real_plate());
  EXPECT_FALSE(calibrator.is_calibrated());
  EXPECT_EQ(calibrator.markers_found(), 0);
  EXPECT_EQ(calibrator.reprojection_error_mm(), 0.0);
  EXPECT_FALSE(calibrator.camera_height_mm());
  EXPECT_THROW((void)calibrator.to_board_mm(10.0, 10.0), NotCalibratedError);
  EXPECT_THROW((void)calibrator.to_image_px({0.0, 0.0}), NotCalibratedError);
  EXPECT_THROW((void)calibrator.rectify(cv::Mat::zeros(kFrameHeightPx, kFrameWidthPx, CV_8UC1), {160, 120}),
               NotCalibratedError);
}

TEST(BoardCalibrator, UnknownDictionaryIsRefused) {
  PlateConfig config = real_plate();
  config.marker_dictionary = "DICT_4X4_51";
  EXPECT_THROW(BoardCalibrator{config}, std::invalid_argument);
}

TEST(BoardCalibrator, UpdateFindsAllMarkers) {
  BoardCalibrator calibrator(real_plate());
  EXPECT_TRUE(calibrator.update(draw_frame(real_plate(), board_to_pixel_matrix())));
  EXPECT_EQ(calibrator.markers_found(), kMarkerCount);
}

TEST(BoardCalibrator, SeesAllMarkersOnlyWhenAllFourAreInTheFrameAndChangesNothing) {
  const BoardCalibrator calibrator(real_plate());
  EXPECT_TRUE(calibrator.sees_all_markers(draw_frame(real_plate(), board_to_pixel_matrix())));
  EXPECT_FALSE(calibrator.sees_all_markers(draw_frame(real_plate(), board_to_pixel_matrix(), {3})));
  EXPECT_FALSE(calibrator.is_calibrated());
  EXPECT_EQ(calibrator.markers_found(), 0);
}

TEST(BoardCalibrator, ColourFramesAreAccepted) {
  cv::Mat colour;
  cv::cvtColor(draw_frame(real_plate(), board_to_pixel_matrix()), colour, cv::COLOR_GRAY2BGR);
  EXPECT_TRUE(BoardCalibrator(real_plate()).update(colour));
}

TEST(BoardCalibrator, ToBoardMmInvertsTheKnownMapping) {
  for (const cv::Point2d offset_px : {cv::Point2d(0.0, 0.0), cv::Point2d(25.0, -15.0)}) {
    const cv::Matx33d matrix = board_to_pixel_matrix(offset_px);
    BoardCalibrator calibrator(real_plate());
    calibrator.update(draw_frame(real_plate(), matrix));
    for (const cv::Point2d point_mm : {cv::Point2d(0.0, 0.0), cv::Point2d(50.0, -30.0), cv::Point2d(-100.0, 80.0)}) {
      const cv::Point2d pixel = pixel_of(matrix, point_mm.x, point_mm.y);
      const BoardPoint got = calibrator.to_board_mm(pixel.x, pixel.y);
      EXPECT_NEAR(got.x_mm, point_mm.x, kPointToleranceMm);
      EXPECT_NEAR(got.y_mm, point_mm.y, kPointToleranceMm);
    }
  }
}

TEST(BoardCalibrator, ToImagePxIsTheInverseOfToBoardMm) {
  const cv::Matx33d matrix = board_to_pixel_matrix({7.0, -5.0});
  BoardCalibrator calibrator(real_plate());
  calibrator.update(draw_frame(real_plate(), matrix));
  for (const BoardPoint point_mm : {BoardPoint{0.0, 0.0}, BoardPoint{-90.0, 60.0}, BoardPoint{120.0, -110.0}}) {
    const cv::Point2d pixel = calibrator.to_image_px(point_mm);
    const cv::Point2d expected = pixel_of(matrix, point_mm.x_mm, point_mm.y_mm);
    EXPECT_NEAR(pixel.x, expected.x, kPointToleranceMm * kPixelsPerMm);
    EXPECT_NEAR(pixel.y, expected.y, kPointToleranceMm * kPixelsPerMm);
    const BoardPoint back = calibrator.to_board_mm(pixel.x, pixel.y);
    EXPECT_NEAR(back.x_mm, point_mm.x_mm, 1e-6);
    EXPECT_NEAR(back.y_mm, point_mm.y_mm, 1e-6);
  }
}

TEST(BoardCalibrator, LastHomographyIsKeptBrieflyThenDropped) {
  const cv::Matx33d matrix = board_to_pixel_matrix();
  BoardCalibrator calibrator(real_plate());
  calibrator.update(draw_frame(real_plate(), matrix));
  const cv::Mat hidden = draw_frame(real_plate(), matrix, first_marker());
  for (int frame = 0; frame < kLastHomographyHoldFrames; ++frame) {
    EXPECT_TRUE(calibrator.update(hidden));
  }
  EXPECT_EQ(calibrator.markers_found(), kMarkerCount - 1);
  EXPECT_FALSE(calibrator.update(hidden));
  EXPECT_THROW((void)calibrator.to_board_mm(0.0, 0.0), NotCalibratedError);
}

TEST(BoardCalibrator, MarkersComingBackRestoreTheCalibration) {
  BoardCalibrator calibrator(real_plate());
  const cv::Mat empty(kFrameHeightPx, kFrameWidthPx, CV_8UC1, cv::Scalar(kGrey));
  for (int frame = 0; frame < kLastHomographyHoldFrames + 2; ++frame) {
    calibrator.update(empty);
  }
  EXPECT_FALSE(calibrator.is_calibrated());
  EXPECT_TRUE(calibrator.update(draw_frame(real_plate(), board_to_pixel_matrix())));
}

TEST(BoardCalibrator, CalibrateReportsASmallErrorAndTheCameraHeight) {
  // Pinhole camera: scale = focal / height, so the height is the one that gives kPixelsPerMm.
  const double focal_px = (kFrameWidthPx / 2.0) / std::tan(radians(kNominalHorizontalFovDeg) / 2.0);
  BoardCalibrator calibrator(real_plate());
  const Calibration calibration = calibrator.calibrate(draw_frame(real_plate(), board_to_pixel_matrix()));
  EXPECT_LT(calibration.reprojection_error_mm, kReprojectionToleranceMm);
  EXPECT_NEAR(calibration.camera_height_mm, focal_px / kPixelsPerMm, kHeightToleranceMm);
  EXPECT_EQ(calibrator.reprojection_error_mm(), calibration.reprojection_error_mm);
  EXPECT_EQ(calibrator.camera_height_mm(), calibration.camera_height_mm);
}

TEST(BoardCalibrator, CalibrateNeedsAllMarkersAndThenKeepsNoCameraHeight) {
  BoardCalibrator calibrator(real_plate());
  EXPECT_THROW(calibrator.calibrate(draw_frame(real_plate(), board_to_pixel_matrix(), first_marker())),
               NotCalibratedError);
  EXPECT_FALSE(calibrator.camera_height_mm());
}

TEST(BoardCalibrator, MarkerSizeOfTheConfigurationReachesTheCalibrator) {
  PlateConfig big = real_plate();
  big.marker_size_mm *= 1.5;
  const cv::Mat frame = draw_frame(big, board_to_pixel_matrix());
  EXPECT_LT(BoardCalibrator(big).calibrate(frame).reprojection_error_mm, kReprojectionToleranceMm);
  EXPECT_GT(BoardCalibrator(real_plate()).calibrate(frame).reprojection_error_mm, kReprojectionToleranceMm);
}

TEST(BoardCalibrator, MarkerCornersAreTheConfiguredSquares) {
  const BoardCalibrator calibrator(real_plate());
  const double half_mm = real_plate().marker_size_mm / 2;
  ASSERT_EQ(calibrator.marker_corners_mm().size(), real_plate().markers.size());
  for (std::size_t i = 0; i < real_plate().markers.size(); ++i) {
    const MarkerConfig& marker = real_plate().markers[i];
    const MarkerCornersMm& corners = calibrator.marker_corners_mm()[i];
    // OpenCV's order: top-left, top-right, bottom-right, bottom-left of the printed marker (top towards +y).
    EXPECT_DOUBLE_EQ(corners[0].x_mm, marker.centre_x_mm - half_mm);
    EXPECT_DOUBLE_EQ(corners[0].y_mm, marker.centre_y_mm + half_mm);
    EXPECT_DOUBLE_EQ(corners[2].x_mm, marker.centre_x_mm + half_mm);
    EXPECT_DOUBLE_EQ(corners[2].y_mm, marker.centre_y_mm - half_mm);
  }
}

TEST(BoardCalibrator, RectifyScaleIsConstantAndCoversTheWholePlate) {
  const BoardCalibrator calibrator(real_plate());
  EXPECT_EQ(calibrator.plate_size_mm(), cv::Size2d(real_plate().plate_width_mm, real_plate().plate_height_mm));
  const cv::Vec2d scale = calibrator.rectified_px_per_mm({160, 120});
  EXPECT_DOUBLE_EQ(scale[0] * real_plate().plate_width_mm, 160.0);
  EXPECT_DOUBLE_EQ(scale[1] * real_plate().plate_height_mm, 120.0);
}

TEST(BoardCalibrator, RectifyPutsBoardPointsWhereTheLayoutSays) {
  // Column 0 = left edge (-x), row 0 = far edge (+y), constant pixels per mm over the whole plate.
  constexpr double kDotToleranceMm = 3.0;
  constexpr int kDotRadiusPx = 3;
  const cv::Matx33d matrix = board_to_pixel_matrix();
  const cv::Mat frame = draw_frame(real_plate(), matrix);
  BoardCalibrator calibrator(real_plate());
  calibrator.update(frame);
  const cv::Size size_px(400, 300);
  const cv::Vec2d scale = calibrator.rectified_px_per_mm(size_px);
  const cv::Mat baseline = calibrator.rectify(frame, size_px);
  ASSERT_EQ(baseline.size(), size_px);
  for (const cv::Point2d point_mm :
       {cv::Point2d(0.0, 0.0), cv::Point2d(40.0, 30.0), cv::Point2d(-60.0, -20.0), cv::Point2d(-90.0, 90.0)}) {
    const cv::Point2d pixel = pixel_of(matrix, point_mm.x, point_mm.y);
    cv::Mat painted = frame.clone();
    cv::circle(painted, {static_cast<int>(std::lround(pixel.x)), static_cast<int>(std::lround(pixel.y))},
               kDotRadiusPx, cv::Scalar(kWhite), cv::FILLED);
    cv::Mat dot;
    cv::absdiff(calibrator.rectify(painted, size_px), baseline, dot);  // the markers are white in places too
    cv::GaussianBlur(dot, dot, {5, 5}, 0);
    cv::Point brightest;
    cv::minMaxLoc(dot, nullptr, nullptr, nullptr, &brightest);
    EXPECT_NEAR((brightest.x + 0.5) / scale[0] - real_plate().plate_width_mm / 2, point_mm.x, kDotToleranceMm);
    EXPECT_NEAR(real_plate().plate_height_mm / 2 - (brightest.y + 0.5) / scale[1], point_mm.y, kDotToleranceMm);
  }
}

TEST(BoardCalibratorTilt, TheTiltedCameraModelMatchesTheFlatTopDownView) {
  EXPECT_LT(cv::norm(tilted_board_to_pixel() - board_to_pixel_matrix(), cv::NORM_INF), 1e-9);
}

TEST(BoardCalibratorTilt, UnknownBeforeCalibrateAndNotLevel) {
  BoardCalibrator calibrator(real_plate());
  EXPECT_FALSE(calibrator.plate_tilt_deg());
  calibrator.update(draw_frame(real_plate(), tilted_board_to_pixel()));
  EXPECT_FALSE(calibrator.plate_tilt_deg());  // update() alone has no flat reference
  EXPECT_FALSE(calibrator.is_plate_level());
}

TEST(BoardCalibratorTilt, ZeroOnTheFlatPlate) {
  BoardCalibrator calibrator = calibrated_on_flat_plate();
  EXPECT_NEAR(calibrator.plate_tilt_deg().value(), 0.0, kFlatToleranceDeg);
  calibrator.update(draw_frame(real_plate(), tilted_board_to_pixel()));
  EXPECT_NEAR(calibrator.plate_tilt_deg().value(), 0.0, kFlatToleranceDeg);
  EXPECT_TRUE(calibrator.is_plate_level());
}

TEST(BoardCalibratorTilt, FollowsTheRealTilt) {
  const std::vector<std::pair<double, double>> tilts_deg{{1.0, 0.0},  {0.0, 1.0},  {3.0, 0.0},  {0.0, -3.0},
                                                         {-5.0, 0.0}, {0.0, 5.0},  {10.0, 0.0}, {0.0, -10.0},
                                                         {4.0, 4.0},  {-6.0, 6.0}, {7.0, -2.0}};
  for (const auto& [tilt_x_deg, tilt_y_deg] : tilts_deg) {
    BoardCalibrator calibrator = calibrated_on_flat_plate();
    calibrator.update(draw_frame(real_plate(), tilted_board_to_pixel(tilt(tilt_x_deg, tilt_y_deg))));
    EXPECT_NEAR(calibrator.plate_tilt_deg().value(), true_tilt_deg(tilt_x_deg, tilt_y_deg), kTiltToleranceDeg)
        << tilt_x_deg << ", " << tilt_y_deg;
  }
}

TEST(BoardCalibratorTilt, ATurnedOrMovedFlatPlateIsNotTilted) {
  BoardCalibrator calibrator = calibrated_on_flat_plate();
  View turned;
  turned.yaw_deg = 30.0;
  turned.shift_mm = {30.0, -20.0};
  calibrator.update(draw_frame(real_plate(), tilted_board_to_pixel(turned)));
  EXPECT_NEAR(calibrator.plate_tilt_deg().value(), 0.0, kTiltToleranceDeg);
}

TEST(BoardCalibratorTilt, WorksWhenThePlateIsOffTheCameraAxis) {
  View flat;
  flat.shift_mm = {15.0, 10.0};
  BoardCalibrator calibrator = calibrated_on_flat_plate(flat);
  View tilted = flat;
  tilted.tilt_x_deg = 5.0;
  calibrator.update(draw_frame(real_plate(), tilted_board_to_pixel(tilted)));
  EXPECT_NEAR(calibrator.plate_tilt_deg().value(), true_tilt_deg(5.0, 0.0), kTiltToleranceDeg);
}

TEST(BoardCalibratorTilt, AWrongFieldOfViewScalesTheTiltByTheKnownRatio) {
  // Measured = true * tan(FOV_true / 2) / tan(30 degrees): a narrower lens reads too low (the unsafe side).
  constexpr double kRatioToleranceDeg = 0.3;
  for (const double focal_factor : {1.12, 0.9}) {
    View flat;
    flat.focal_px = kFocalPx * focal_factor;
    const double true_half_fov_rad = std::atan(kFrameWidthPx / 2.0 / flat.focal_px);
    const double ratio = std::tan(true_half_fov_rad) / std::tan(radians(kNominalHorizontalFovDeg / 2.0));
    BoardCalibrator calibrator = calibrated_on_flat_plate(flat);
    View tilted = flat;
    tilted.tilt_x_deg = 3.0;
    calibrator.update(draw_frame(real_plate(), tilted_board_to_pixel(tilted)));
    EXPECT_NEAR(calibrator.plate_tilt_deg().value(), true_tilt_deg(3.0, 0.0) * ratio, kRatioToleranceDeg)
        << focal_factor;
  }
}

TEST(BoardCalibratorTilt, TheLevelLimitSeparatesARestingPlateFromATiltedOne) {
  BoardCalibrator calibrator = calibrated_on_flat_plate();
  calibrator.update(draw_frame(real_plate(), tilted_board_to_pixel(tilt(1.8, 0.0))));
  EXPECT_LT(calibrator.plate_tilt_deg().value(), kPlateLevelLimitDeg);
  EXPECT_TRUE(calibrator.is_plate_level());
  calibrator.update(draw_frame(real_plate(), tilted_board_to_pixel(tilt(3.5, 0.0))));
  EXPECT_GT(calibrator.plate_tilt_deg().value(), kPlateLevelLimitDeg);
  EXPECT_FALSE(calibrator.is_plate_level());
}

TEST(BoardCalibratorTilt, KeptBrieflyWhenMarkersAreLostThenUnknown) {
  const cv::Matx33d matrix = tilted_board_to_pixel(tilt(4.0, 0.0));
  BoardCalibrator calibrator = calibrated_on_flat_plate();
  calibrator.update(draw_frame(real_plate(), matrix));
  const cv::Mat hidden = draw_frame(real_plate(), matrix, first_marker());
  for (int frame = 0; frame < kLastHomographyHoldFrames; ++frame) {
    calibrator.update(hidden);
  }
  EXPECT_NEAR(calibrator.plate_tilt_deg().value(), true_tilt_deg(4.0, 0.0), kTiltToleranceDeg);
  calibrator.update(hidden);
  EXPECT_FALSE(calibrator.plate_tilt_deg());
  calibrator.update(draw_frame(real_plate(), tilted_board_to_pixel()));
  EXPECT_NEAR(calibrator.plate_tilt_deg().value(), 0.0, kFlatToleranceDeg);
}

TEST(BoardCalibratorTilt, CalibrateAgainTakesThePlateAsTheNewFlatReference) {
  BoardCalibrator calibrator = calibrated_on_flat_plate();
  calibrator.calibrate(draw_frame(real_plate(), tilted_board_to_pixel(tilt(3.0, 0.0))));
  EXPECT_NEAR(calibrator.plate_tilt_deg().value(), 0.0, kFlatToleranceDeg);
}

TEST(BoardCalibratorTilt, AFailedCalibrateKeepsTheOldFlatReference) {
  BoardCalibrator calibrator = calibrated_on_flat_plate();
  const cv::Matx33d tilted = tilted_board_to_pixel(tilt(3.0, 0.0));
  EXPECT_THROW(calibrator.calibrate(draw_frame(real_plate(), tilted, first_marker())), NotCalibratedError);
  calibrator.update(draw_frame(real_plate(), tilted));
  EXPECT_NEAR(calibrator.plate_tilt_deg().value(), 3.0, kTiltToleranceDeg);
}

}  // namespace
}  // namespace ondos::vision::tests
