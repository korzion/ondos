// Unit tests of BallTracker (#303) on synthetic camera frames: the maze plate with its markers (camera_frames.h) and a
// ball-coloured disc at a known board position. The behaviours of vision/tests/test_ball_tracker.py, checked against
// the drawn truth; the comparison test checks that the results are those of the Python tracker.
#include <gtest/gtest.h>

#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#include <optional>
#include <vector>

#include "camera_frames.h"
#include "maze_layouts.h"
#include "ondos/board_point.h"
#include "ondos/json.h"
#include "ondos/vision/ball_state.h"
#include "ondos/vision/ball_tracker.h"
#include "ondos/vision/board_calibrator.h"
#include "ondos/vision/vision_variables.h"
#include "plate_config.h"

namespace ondos::vision::tests {
namespace {

constexpr Hsv kOrangeHsv{15, 200, 150};  // the ball of these tests, in OpenCV units (H 0-179, S and V 0-255)
// Each colour is outside the orange thresholds in one channel only.
constexpr Hsv kOtherColoursHsv[] = {{0, 200, 150},  {40, 200, 150}, {15, 120, 150},
                                    {15, 255, 150}, {15, 200, 70},  {15, 200, 230}};
// A red ball inside the default range of the ball_* variables, below hue 179 and past hue 0.
constexpr Hsv kRedHsv[] = {{176, 200, 150}, {3, 200, 150}};
constexpr double kDiameterMm = 12.7;  // the default of ball_diameter_mm
constexpr double kOtherBlobDiameterMm = 16.0;  // near enough to the ball size to be taken for the ball
// Past the edge of the 300 mm plate (150 mm), still inside the camera frame.
constexpr BoardPoint kOutsideThePlateMm[] = {{190.0, 0.0}, {-190.0, 0.0}, {0.0, 160.0}, {0.0, -160.0}};
constexpr double kEdgeGapMm = 1.0;  // between the ball and the plate edge, for the ball that lies against the perimeter
constexpr int kSubpixelShift = 4;     // the disc is drawn in 1/16 pixel steps, so its centre is not rounded to a pixel
constexpr double kTimeS = 10.0;
constexpr double kFramePeriodS = 1.0 / 30.0;
constexpr double kRollingSpeedMmS = 90.0;  // 3 mm per frame
constexpr BoardPoint kRollingEndMm{-24.0, 20.0};
constexpr std::size_t kEmptyFrames = 6;  // 200 ms without the ball
constexpr std::size_t kFramesAtRest = 5;
constexpr double kJumpMm = 5.0;
constexpr double kPositionToleranceMm = 0.5;
constexpr double kSpeedToleranceMmS = 5.0;
constexpr double kClearDifferenceMm = 0.2;  // more than the tracker's own error on these frames

// The saturation and value ranges differ, so that the ball is not found when the two are mixed up.
Json orange_thresholds() {
  return {{"ball_h_min", 5},   {"ball_h_max", 25},  {"ball_s_min", 160},
          {"ball_s_max", 240}, {"ball_v_min", 110}, {"ball_v_max", 190}};
}

// The orange ball is outside this hue range.
Json green_hue_thresholds() {
  Json thresholds = orange_thresholds();
  thresholds["ball_h_min"] = 40;
  thresholds["ball_h_max"] = 60;
  return thresholds;
}

struct Disc {
  double x_mm = 0.0;
  double y_mm = 0.0;
  double diameter_mm = kDiameterMm;
};

const PlateConfig& plate() { return synthetic_plate_config(); }

// A camera frame from straight above: the maze plate with its markers, and one disc for each entry.
cv::Mat scene(const std::vector<Disc>& discs = {}, Hsv disc_hsv = kOrangeHsv) {
  static const cv::Mat empty_plate = camera_frame(all_mazes().front(), plate());
  cv::Mat frame = empty_plate.clone();
  const cv::Matx33d board_to_pixel = board_to_pixel_matrix(plate(), CameraPose{});
  const int steps = 1 << kSubpixelShift;
  for (const Disc& disc : discs) {
    std::vector<cv::Point2d> centre_px{{disc.x_mm, disc.y_mm}};
    cv::perspectiveTransform(centre_px, centre_px, board_to_pixel);
    cv::circle(frame, cv::Point(cvRound(centre_px.front().x * steps), cvRound(centre_px.front().y * steps)),
               cvRound(disc.diameter_mm * kDefaultPxPerMm / 2 * steps), bgr_of(disc_hsv), cv::FILLED, cv::LINE_8,
               kSubpixelShift);
  }
  return frame;
}

VisionVariables variables_with(const Json& values) {
  VisionVariables variables;
  const VariablesUpdate update = variables.apply(values);
  EXPECT_FALSE(update.is_rejected()) << update.rejection;
  return variables;
}

// A tracker with the variables and the calibrator it reads.
struct Tracking {
  explicit Tracking(const Json& values = orange_thresholds())
      : Tracking(values, {plate().plate_width_mm, plate().plate_height_mm}) {}
  Tracking(const Json& values, cv::Size2d plate_size_mm)
      : variables(variables_with(values)),
        calibrator(plate().marker_dictionary, plate().marker_size_mm, plate().markers, plate_size_mm),
        tracker(variables, calibrator) {}

  // One frame as VisionNode handles it: the calibration first, then the ball.
  BallState track(const cv::Mat& frame, double t_s = kTimeS) {
    calibrator.update(frame);
    return tracker.update(frame, t_s);
  }

  VisionVariables variables;
  BoardCalibrator calibrator;
  BallTracker tracker;
};

std::optional<BoardPoint> measured(const BallState& state) {
  if (!state.meas_x_mm || !state.meas_y_mm) {
    return std::nullopt;
  }
  return BoardPoint{*state.meas_x_mm, *state.meas_y_mm};
}

// What a new tracker measures in one frame.
std::optional<BoardPoint> measurement(const cv::Mat& frame) { return measured(Tracking().track(frame)); }

// The ball states of frames that follow each other at 30 frames per second.
std::vector<BallState> track_all(Tracking& tracking, const std::vector<cv::Mat>& frames) {
  std::vector<BallState> states;
  for (std::size_t index = 0; index < frames.size(); ++index) {
    states.push_back(tracking.track(frames[index], kTimeS + static_cast<double>(index) * kFramePeriodS));
  }
  return states;
}

// 3 frames of a ball that rolls along +x at kRollingSpeedMmS and ends at kRollingEndMm.
std::vector<cv::Mat> rolling_ball() {
  const double step_mm = kRollingSpeedMmS * kFramePeriodS;
  std::vector<cv::Mat> frames;
  for (const int frames_left : {2, 1, 0}) {
    frames.push_back(scene({{kRollingEndMm.x_mm - frames_left * step_mm, kRollingEndMm.y_mm}}));
  }
  return frames;
}

std::vector<cv::Mat> followed_by_empty_frames(std::vector<cv::Mat> frames) {
  frames.insert(frames.end(), kEmptyFrames, scene());
  return frames;
}

void expect_at(const std::optional<BoardPoint>& actual, BoardPoint expected) {
  ASSERT_TRUE(actual);
  EXPECT_NEAR(actual->x_mm, expected.x_mm, kPositionToleranceMm);
  EXPECT_NEAR(actual->y_mm, expected.y_mm, kPositionToleranceMm);
}

TEST(BallTracker, BallIsMeasuredAtItsBoardPosition) {
  for (const BoardPoint ball_mm : {BoardPoint{0.0, 0.0}, BoardPoint{50.0, -30.0}, BoardPoint{-83.0, 61.5}}) {
    SCOPED_TRACE(testing::Message() << ball_mm.x_mm << ", " << ball_mm.y_mm);
    expect_at(measurement(scene({{ball_mm.x_mm, ball_mm.y_mm}})), ball_mm);
  }
}

TEST(BallTracker, NoMeasurementWithoutABall) { EXPECT_FALSE(measurement(scene())); }

TEST(BallTracker, ADiscOfAnotherColourIsNotTheBall) {
  for (const Hsv disc_hsv : kOtherColoursHsv) {
    SCOPED_TRACE(testing::Message() << disc_hsv.h << ", " << disc_hsv.s << ", " << disc_hsv.v);
    EXPECT_FALSE(measurement(scene({{0.0, 0.0}}, disc_hsv)));
  }
}

TEST(BallTracker, ABlobOfTheWrongSizeIsNotTheBall) {
  for (const double diameter_mm : {4.0, 20.0}) {
    SCOPED_TRACE(diameter_mm);
    EXPECT_FALSE(measurement(scene({{30.0, 30.0, diameter_mm}})));
  }
}

TEST(BallTracker, ABlobNearTheBallSizeIsTheBall) {
  for (const double diameter_mm : {8.0, 16.0}) {
    SCOPED_TRACE(diameter_mm);
    expect_at(measurement(scene({{30.0, 30.0, diameter_mm}})), {30.0, 30.0});
  }
}

TEST(BallTracker, TheBlobNearestToTheBallSizeIsTheBall) {
  for (const double ball_y_mm : {-40.0, 40.0}) {
    SCOPED_TRACE(ball_y_mm);
    expect_at(measurement(scene({{20.0, ball_y_mm}, {20.0, -ball_y_mm, kOtherBlobDiameterMm}})), {20.0, ball_y_mm});
  }
}

// A red cable or button next to the plate, in the camera frame: the ball cannot be there.
TEST(BallTracker, ABallColouredBlobOutsideThePlateIsNotTheBall) {
  for (const BoardPoint outside_mm : kOutsideThePlateMm) {
    SCOPED_TRACE(testing::Message() << outside_mm.x_mm << ", " << outside_mm.y_mm);
    EXPECT_FALSE(measurement(scene({{outside_mm.x_mm, outside_mm.y_mm}})));
  }
}

TEST(BallTracker, ABallAtTheEdgeOfThePlateIsFound) {
  const double edge_x_mm = plate().plate_width_mm / 2 - kDiameterMm / 2 - kEdgeGapMm;
  expect_at(measurement(scene({{edge_x_mm, 0.0}})), {edge_x_mm, 0.0});
}

// The same positions are outside the plate of the configuration and on a plate that is wider or longer.
TEST(BallTracker, ThePlateEdgeFollowsTheWidthAndTheHeightOfTheConfiguration) {
  Tracking wider(orange_thresholds(), {400.0, 300.0});
  expect_at(measured(wider.track(scene({{190.0, 0.0}}))), {190.0, 0.0});
  Tracking longer(orange_thresholds(), {300.0, 340.0});
  expect_at(measured(longer.track(scene({{0.0, 160.0}}))), {0.0, 160.0});
}

TEST(BallTracker, TheBallOnThePlateIsFoundBesideABetterFittingBlobOutsideThePlate) {
  const BoardPoint outside_mm = kOutsideThePlateMm[0];
  expect_at(measurement(scene({{20.0, 40.0, kOtherBlobDiameterMm}, {outside_mm.x_mm, outside_mm.y_mm}})),
            {20.0, 40.0});
}

TEST(BallTracker, ASinglePixelOfTheBallColourIsIgnored) {
  cv::Mat frame = scene({{0.0, 0.0}});
  const cv::Scalar ball_bgr = bgr_of(kOrangeHsv);
  frame.at<cv::Vec3b>(100, 320) = cv::Vec3b(static_cast<unsigned char>(ball_bgr[0]),
                                            static_cast<unsigned char>(ball_bgr[1]),
                                            static_cast<unsigned char>(ball_bgr[2]));
  expect_at(measurement(frame), {0.0, 0.0});
}

// Without the pixel -> board mapping the ball has no board position; the frame loop must not stop.
TEST(BallTracker, NoMeasurementWhileTheMarkersAreNotSeen) {
  Tracking tracking;
  EXPECT_FALSE(measured(tracking.tracker.update(scene({{0.0, 0.0}}), kTimeS)));
}

TEST(BallTracker, ColourThresholdsAreLive) {
  Tracking tracking(green_hue_thresholds());
  const cv::Mat frame = scene({{0.0, 0.0}});
  EXPECT_FALSE(measured(tracking.track(frame)));
  tracking.variables.apply(orange_thresholds());
  expect_at(measured(tracking.track(frame)), {0.0, 0.0});
}

// The default ball range is red and wraps through 179 to 0 (ball_h_min 165 above ball_h_max 10).
TEST(BallTracker, DefaultThresholdsFindARedBallOnBothEndsOfTheHueRange) {
  for (const Hsv disc_hsv : kRedHsv) {
    SCOPED_TRACE(testing::Message() << "hue " << disc_hsv.h);
    Tracking tracking(Json::object());
    expect_at(measured(tracking.track(scene({{30.0, -20.0}}, disc_hsv))), {30.0, -20.0});
  }
}

// C.7: ball_diameter_mm applies from the next read_maze, not at once.
TEST(BallTracker, AChangedBallDiameterVariableAloneKeepsTheOldSize) {
  Tracking tracking;
  tracking.variables.apply({{"ball_diameter_mm", 3 * kDiameterMm}});
  expect_at(measured(tracking.track(scene({{0.0, 0.0}}))), {0.0, 0.0});
}

// After set_ball_diameter_mm a ball three times smaller than the new size is no ball any more.
TEST(BallTracker, TheBallDiameterOfANewMazeIsUsed) {
  Tracking tracking;
  tracking.tracker.set_ball_diameter_mm(3 * kDiameterMm);
  EXPECT_FALSE(measured(tracking.track(scene({{0.0, 0.0}}))));
}

TEST(BallTracker, SpeedOfARollingBallIsFoundWithin3Frames) {
  Tracking tracking;
  const BallState state = track_all(tracking, rolling_ball()).back();
  EXPECT_NEAR(state.vx_mm_s, kRollingSpeedMmS, kSpeedToleranceMmS);
  EXPECT_NEAR(state.vy_mm_s, 0.0, kSpeedToleranceMmS);
  EXPECT_NEAR(state.x_mm, kRollingEndMm.x_mm, kPositionToleranceMm);
  EXPECT_NEAR(state.y_mm, kRollingEndMm.y_mm, kPositionToleranceMm);
  EXPECT_TRUE(state.is_visible);
  EXPECT_FALSE(state.is_predicted);
}

// C-R5 at 30 frames per second: the ball is lost in the 6th frame without it, 200 ms after it was seen last.
TEST(BallTracker, AHiddenBallIsPredictedAndThenLost) {
  Tracking tracking;
  const std::vector<BallState> states = track_all(tracking, followed_by_empty_frames(rolling_ball()));
  const BallState& first_hidden = states[3];
  const BallState& last_held = states[7];
  const BallState& lost = states[8];
  EXPECT_NEAR(first_hidden.x_mm, kRollingEndMm.x_mm + kRollingSpeedMmS * kFramePeriodS, kPositionToleranceMm);
  EXPECT_TRUE(first_hidden.is_visible);
  EXPECT_TRUE(first_hidden.is_predicted);
  EXPECT_FALSE(first_hidden.meas_x_mm);
  EXPECT_TRUE(last_held.is_visible);
  EXPECT_TRUE(last_held.is_predicted);
  EXPECT_FALSE(lost.is_visible);
  EXPECT_EQ(lost.vx_mm_s, 0.0);
  EXPECT_FALSE(lost.meas_x_mm);
}

TEST(BallTracker, LostTimeoutIsLive) {
  Tracking tracking;
  tracking.variables.apply({{"lost_timeout_ms", 400}});
  EXPECT_TRUE(track_all(tracking, followed_by_empty_frames(rolling_ball())).back().is_visible);
}

// The ball centre is half a diameter above the plate, so a camera above the board centre sees it further out.
TEST(BallTracker, ParallaxIsCorrectedAfterCalibrateCamera) {
  Tracking tracking;
  const double camera_height_mm = tracking.calibrator.calibrate(scene()).camera_height_mm;
  const double seen_further_out = camera_height_mm / (camera_height_mm - kDiameterMm / 2);
  const BoardPoint ball_mm{90.0, -90.0};
  const BallState state =
      tracking.track(scene({{ball_mm.x_mm * seen_further_out, ball_mm.y_mm * seen_further_out}}));
  expect_at(measured(state), ball_mm);
  expect_at(BoardPoint{state.x_mm, state.y_mm}, ball_mm);
}

// How far the filtered position stays behind a resting ball that jumps, with filter_noise set after the start.
double lag_after_a_jump_mm(double filter_noise) {
  Tracking tracking;
  tracking.variables.apply({{"filter_noise", filter_noise}});
  std::vector<cv::Mat> frames(kFramesAtRest, scene({{0.0, 0.0}}));
  frames.push_back(scene({{kJumpMm, 0.0}}));
  const BallState state = track_all(tracking, frames).back();
  return state.meas_x_mm.value() - state.x_mm;  // throws, and so fails the test, when the ball was not found
}

// C.7: a higher filter_noise reacts faster, so the filtered position follows a jump more closely.
TEST(BallTracker, FilterNoiseIsLive) {
  const double slow_lag_mm = lag_after_a_jump_mm(0.1);
  const double default_lag_mm = lag_after_a_jump_mm(1.0);
  const double fast_lag_mm = lag_after_a_jump_mm(10.0);
  EXPECT_GT(slow_lag_mm, default_lag_mm + kClearDifferenceMm);
  EXPECT_GT(default_lag_mm, fast_lag_mm + kClearDifferenceMm);
}

}  // namespace
}  // namespace ondos::vision::tests
