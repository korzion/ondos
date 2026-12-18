// BallFilter (C.5 BallTracker, IF-08): a ball moving along +x at 2 mm per frame; the frame period 1/32 s is exact in
// binary, so the timeout of 250 ms falls exactly on frame 8 after the last detection.
#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <optional>
#include <stdexcept>
#include <vector>

#include "ondos/ball_filter.h"

namespace ondos {
namespace {

constexpr double kFilterNoise = 1.0;      // the starting value of the Vision variable filter_noise
constexpr double kLostTimeoutMs = 250.0;  // 8 frames
constexpr double kFrameS = 1.0 / 32.0;
constexpr double kSpeedMmS = 64.0;        // 2 mm per frame
constexpr int kTrackedFrames = 40;        // the last detection is in frame 39
constexpr int kLostFrame = 39 + 8;        // the first frame kLostTimeoutMs after the last detection
constexpr double kNan = std::numeric_limits<double>::quiet_NaN();
constexpr double kInf = std::numeric_limits<double>::infinity();

BallFilter new_filter() { return BallFilter(kFilterNoise, kLostTimeoutMs); }

// One detection per frame; gives the estimate of the last frame.
BallEstimate track_along_x(BallFilter& filter, int frames, double frame_s = kFrameS) {
  BallEstimate estimate;
  for (int frame = 0; frame < frames; ++frame) {
    estimate = filter.update(BoardPoint{kSpeedMmS * frame * frame_s, -20.0}, frame * frame_s);
  }
  return estimate;
}

// Frames without a detection; gives the estimate of the last one.
BallEstimate miss_frames(BallFilter& filter, int first_frame, int last_frame) {
  BallEstimate estimate;
  for (int frame = first_frame; frame <= last_frame; ++frame) {
    estimate = filter.update(std::nullopt, frame * kFrameS);
  }
  return estimate;
}

void expect_estimate(const BallEstimate& estimate, double x_mm, double y_mm, double vx_mm_s, double vy_mm_s,
                     bool is_visible, bool is_predicted) {
  EXPECT_EQ(estimate.x_mm, x_mm);
  EXPECT_EQ(estimate.y_mm, y_mm);
  EXPECT_EQ(estimate.vx_mm_s, vx_mm_s);
  EXPECT_EQ(estimate.vy_mm_s, vy_mm_s);
  EXPECT_EQ(estimate.is_visible, is_visible);
  EXPECT_EQ(estimate.is_predicted, is_predicted);
}

TEST(BallFilter, BeforeTheFirstDetectionTheBallIsNotVisible) {
  BallFilter filter = new_filter();
  expect_estimate(filter.update(std::nullopt, 0.0), 0.0, 0.0, 0.0, 0.0, false, false);
}

TEST(BallFilter, TheFirstDetectionIsGivenBackAsMeasuredAndAtRest) {
  BallFilter filter = new_filter();
  expect_estimate(filter.update(BoardPoint{10.0, -20.0}, 0.0), 10.0, -20.0, 0.0, 0.0, true, false);
}

TEST(BallFilter, ATrackedBallGetsItsVelocityOnTheAxisItMovesAlong) {
  BallFilter filter = new_filter();
  const BallEstimate estimate = track_along_x(filter, kTrackedFrames);
  EXPECT_NEAR(estimate.vx_mm_s, kSpeedMmS, 0.64);
  EXPECT_NEAR(estimate.x_mm, 78.0, 0.05);
  EXPECT_EQ(estimate.y_mm, -20.0);
  EXPECT_EQ(estimate.vy_mm_s, 0.0);
  EXPECT_TRUE(estimate.is_visible);
  EXPECT_FALSE(estimate.is_predicted);
}

TEST(BallFilter, AHigherFilterNoiseReactsFasterOnBothAxes) {
  // The ball rests in the board centre and then jumps 10 mm on both axes.
  const auto one_frame_after_the_jump = [](double filter_noise) {
    BallFilter filter(filter_noise, kLostTimeoutMs);
    for (int frame = 0; frame < 40; ++frame) {
      filter.update(BoardPoint{0.0, 0.0}, frame * kFrameS);
    }
    return filter.update(BoardPoint{10.0, 10.0}, 40 * kFrameS);
  };
  const BallEstimate smooth = one_frame_after_the_jump(0.1);
  const BallEstimate normal = one_frame_after_the_jump(1.0);
  const BallEstimate fast = one_frame_after_the_jump(10.0);
  EXPECT_LT(0.0, smooth.x_mm);
  EXPECT_LT(smooth.x_mm, normal.x_mm);
  EXPECT_LT(normal.x_mm, fast.x_mm);
  EXPECT_LT(fast.x_mm, 10.0);
  EXPECT_EQ(smooth.y_mm, smooth.x_mm);
  EXPECT_EQ(fast.y_mm, fast.x_mm);
}

TEST(BallFilter, FramesWithoutADetectionArePredictedAtTheSameVelocity) {
  BallFilter filter = new_filter();
  const BallEstimate detected = track_along_x(filter, kTrackedFrames);
  const BallEstimate one_frame = miss_frames(filter, 40, 40);
  EXPECT_NEAR(one_frame.x_mm, detected.x_mm + detected.vx_mm_s * kFrameS, 1e-9);
  EXPECT_EQ(one_frame.y_mm, detected.y_mm);
  EXPECT_EQ(one_frame.vx_mm_s, detected.vx_mm_s);
  EXPECT_TRUE(one_frame.is_visible);
  EXPECT_TRUE(one_frame.is_predicted);
  const BallEstimate two_frames = miss_frames(filter, 41, 41);
  EXPECT_NEAR(two_frames.x_mm, detected.x_mm + detected.vx_mm_s * 2 * kFrameS, 1e-9);
  EXPECT_EQ(two_frames.vx_mm_s, detected.vx_mm_s);
}

TEST(BallFilter, AfterThePredictionTimeTheBallIsHeldAtRestUntilItIsLost) {
  BallFilter filter = new_filter();
  track_along_x(filter, kTrackedFrames);
  const BallEstimate last_predicted = miss_frames(filter, 40, 41);  // 62.5 ms after the detection, within 70 ms
  for (int frame = 42; frame < kLostFrame; ++frame) {
    expect_estimate(miss_frames(filter, frame, frame), last_predicted.x_mm, last_predicted.y_mm, 0.0, 0.0, true, true);
  }
}

TEST(BallFilter, ThePredictionTimeIsATimeAndNotANumberOfFrames) {
  BallFilter filter = new_filter();
  track_along_x(filter, kTrackedFrames);
  std::vector<bool> is_moving;  // a camera twice as fast: 4 of its frames fit in the time of 2
  for (int step = 1; step <= 6; ++step) {
    is_moving.push_back(filter.update(std::nullopt, 39 * kFrameS + step * kFrameS / 2).vx_mm_s != 0.0);
  }
  EXPECT_EQ(is_moving, (std::vector<bool>{true, true, true, true, false, false}));
}

TEST(BallFilter, ADetectionWithinThePredictionTimeGoesOnWithTheTrack) {
  BallFilter filter = new_filter();
  track_along_x(filter, kTrackedFrames);
  miss_frames(filter, 40, 40);
  const BallEstimate found = filter.update(BoardPoint{kSpeedMmS * 41 * kFrameS, -20.0}, 41 * kFrameS);
  EXPECT_NEAR(found.vx_mm_s, kSpeedMmS, 0.64);
  EXPECT_TRUE(found.is_visible);
  EXPECT_FALSE(found.is_predicted);
}

TEST(BallFilter, ADetectionAfterThePredictionTimeStartsANewTrack) {
  BallFilter filter = new_filter();
  track_along_x(filter, kTrackedFrames);
  miss_frames(filter, 40, 42);
  expect_estimate(filter.update(BoardPoint{-50.0, 30.0}, 43 * kFrameS), -50.0, 30.0, 0.0, 0.0, true, false);
}

TEST(BallFilter, TheFrameOfTheLossDoesNotDependOnWhereTheClockStarts) {
  // 1/30 s is not exact in binary: the age of the detection in frame 6 is 200 ms only up to rounding.
  for (const double start_s : {0.0, 1.76e9}) {
    BallFilter filter(kFilterNoise, 200.0);
    double t_s = start_s;
    filter.update(BoardPoint{0.0, 0.0}, t_s);
    std::vector<bool> is_visible;
    for (int frame = 0; frame < 7; ++frame) {
      t_s += 1.0 / 30.0;
      is_visible.push_back(filter.update(std::nullopt, t_s).is_visible);
    }
    EXPECT_EQ(is_visible, (std::vector<bool>{true, true, true, true, true, false, false})) << "clock start " << start_s;
  }
}

TEST(BallFilter, TheBallIsLostWhenTheLastDetectionIsAsOldAsTheTimeout) {
  BallFilter filter = new_filter();
  track_along_x(filter, kTrackedFrames);
  const BallEstimate held = miss_frames(filter, 40, kLostFrame - 1);
  EXPECT_TRUE(held.is_visible);
  EXPECT_TRUE(held.is_predicted);
  // A lost ball rests where it was held, also in the frames after the loss.
  expect_estimate(miss_frames(filter, kLostFrame, kLostFrame), held.x_mm, held.y_mm, 0.0, 0.0, false, false);
  expect_estimate(miss_frames(filter, kLostFrame + 1, kLostFrame + 1), held.x_mm, held.y_mm, 0.0, 0.0, false, false);
}

TEST(BallFilter, TheTimeoutCountsFromTheLastDetectionAndNotFromTheLastFrame) {
  BallFilter filter = new_filter();
  track_along_x(filter, kTrackedFrames);
  int visible_frames = 0;
  for (int step = 1; step <= 16; ++step) {
    visible_frames += filter.update(std::nullopt, 39 * kFrameS + step * kFrameS / 2).is_visible ? 1 : 0;
  }
  EXPECT_EQ(visible_frames, 15);
}

TEST(BallFilter, ABallLostBeforeThePredictionTimeRestsAtTheLastPredictedPosition) {
  BallFilter filter(kFilterNoise, 62.5);  // 2 frames, shorter than the prediction time
  track_along_x(filter, kTrackedFrames);
  const BallEstimate predicted = miss_frames(filter, 40, 40);
  expect_estimate(miss_frames(filter, 41, 41), predicted.x_mm, predicted.y_mm, 0.0, 0.0, false, false);
}

TEST(BallFilter, ALostBallStaysLostWhenTheTimeoutIsRaised) {
  BallFilter filter = new_filter();
  track_along_x(filter, kTrackedFrames);
  miss_frames(filter, 40, kLostFrame);
  filter.set_lost_timeout_ms(1000.0);
  const BallEstimate after_the_change = miss_frames(filter, kLostFrame + 1, kLostFrame + 1);
  EXPECT_FALSE(after_the_change.is_visible);
  EXPECT_FALSE(after_the_change.is_predicted);
}

TEST(BallFilter, TheFirstDetectionAfterALossOrAStallStartsANewTrack) {
  BallFilter lost = new_filter();
  track_along_x(lost, kTrackedFrames);
  miss_frames(lost, 40, kLostFrame);
  expect_estimate(lost.update(BoardPoint{-50.0, 30.0}, (kLostFrame + 1) * kFrameS), -50.0, 30.0, 0.0, 0.0, true, false);

  BallFilter stalled = new_filter();  // no frame at all for 1 s, e.g. a camera stall
  track_along_x(stalled, kTrackedFrames);
  expect_estimate(stalled.update(BoardPoint{-50.0, 30.0}, 39 * kFrameS + 1.0), -50.0, 30.0, 0.0, 0.0, true, false);
}

TEST(BallFilter, ASecondDetectionWithTheSameTimestampDoesNotMoveTheBallAhead) {
  BallFilter filter = new_filter();
  const BallEstimate detected = track_along_x(filter, kTrackedFrames);
  const BallEstimate again = filter.update(BoardPoint{detected.x_mm, detected.y_mm}, 39 * kFrameS);
  EXPECT_NEAR(again.x_mm, detected.x_mm, 1e-9);
  EXPECT_NEAR(again.vx_mm_s, detected.vx_mm_s, 1e-9);
}

TEST(BallFilter, AnEarlierTimestampEndsTheTrack) {
  BallFilter with_detection = new_filter();  // the clock went back, e.g. a restarted recording
  track_along_x(with_detection, kTrackedFrames);
  expect_estimate(with_detection.update(BoardPoint{-50.0, 30.0}, 0.0), -50.0, 30.0, 0.0, 0.0, true, false);

  BallFilter without_detection = new_filter();
  track_along_x(without_detection, kTrackedFrames);
  const BallEstimate estimate = without_detection.update(std::nullopt, 0.0);
  EXPECT_FALSE(estimate.is_visible);
  EXPECT_FALSE(estimate.is_predicted);
}

TEST(BallFilter, ASettingThatIsNotAPositiveNumberIsRefusedAndTheOldOneStays) {
  for (const double bad_value : {0.0, -1.0, kNan, kInf}) {
    EXPECT_THROW(BallFilter(bad_value, kLostTimeoutMs), std::invalid_argument) << bad_value;
    EXPECT_THROW(BallFilter(kFilterNoise, bad_value), std::invalid_argument) << bad_value;
    BallFilter filter = new_filter();
    EXPECT_THROW(filter.set_filter_noise(bad_value), std::invalid_argument) << bad_value;
    EXPECT_THROW(filter.set_lost_timeout_ms(bad_value), std::invalid_argument) << bad_value;
    EXPECT_EQ(filter.filter_noise(), kFilterNoise);
    EXPECT_EQ(filter.lost_timeout_ms(), kLostTimeoutMs);
  }
}

TEST(BallFilter, AChangedTimeoutIsUsedFromTheNextFrame) {
  BallFilter filter = new_filter();
  track_along_x(filter, kTrackedFrames);
  filter.set_lost_timeout_ms(62.5);  // 2 frames
  EXPECT_TRUE(miss_frames(filter, 40, 40).is_visible);
  EXPECT_FALSE(miss_frames(filter, 41, 41).is_visible);
}

TEST(BallFilter, ResetForgetsTheBall) {
  BallFilter filter = new_filter();
  track_along_x(filter, kTrackedFrames);
  filter.reset();
  expect_estimate(filter.update(std::nullopt, 40 * kFrameS), 0.0, 0.0, 0.0, 0.0, false, false);
  expect_estimate(filter.update(BoardPoint{-50.0, 30.0}, 41 * kFrameS), -50.0, 30.0, 0.0, 0.0, true, false);
}

TEST(BallFilter, ABadInputIsRefusedAndChangesNothing) {
  struct BadInput {
    std::optional<BoardPoint> measured;
    double t_s;
  };
  const std::vector<BadInput> bad_inputs = {{BoardPoint{kNan, 0.0}, 40 * kFrameS},
                                            {BoardPoint{0.0, kInf}, 40 * kFrameS},
                                            {BoardPoint{80.0, -20.0}, kNan},
                                            {std::nullopt, kInf}};
  for (const BadInput& bad_input : bad_inputs) {
    BallFilter filter = new_filter();
    BallFilter twin = new_filter();
    track_along_x(filter, kTrackedFrames);
    track_along_x(twin, kTrackedFrames);
    EXPECT_THROW(filter.update(bad_input.measured, bad_input.t_s), std::invalid_argument);
    const BoardPoint next{kSpeedMmS * 40 * kFrameS, -20.0};
    const BallEstimate after_the_bad_input = filter.update(next, 40 * kFrameS);
    const BallEstimate expected = twin.update(next, 40 * kFrameS);
    expect_estimate(after_the_bad_input, expected.x_mm, expected.y_mm, expected.vx_mm_s, expected.vy_mm_s, true, false);
  }
}

}  // namespace
}  // namespace ondos
