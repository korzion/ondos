// Comparison test of the BallFilter port (CONTRIBUTING, C++ port).
//
// The old Python filter (shared.ball_filter.BallFilter) was given the sequences of
// golden/ball_filter/python_ball_filter_golden.json: detections, frames without a detection, setting changes and
// resets, each with its timestamp. Its estimate for every frame is saved there (see golden/ball_filter/README.md).
// The C++ filter gets the same sequences and must give the same estimates.
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <optional>
#include <string>

#include "ondos/ball_filter.h"
#include "ondos/json.h"

namespace ondos {
namespace {

// Positions in mm and velocities in mm/s. The two languages compute dt^2 and dt^3 in a different way (pow against
// products), so the last bits of an estimate may differ: with a tolerance of 0 the 23 hand-written sequences match
// bit for bit and the two random ones differ by at most 3.6e-12.
constexpr double kTolerance = 1e-9;

const Json& python_golden() {
  static const Json golden = [] {
    std::ifstream input(std::filesystem::path(ONDOS_BALL_FILTER_GOLDEN_DIR) / "python_ball_filter_golden.json",
                        std::ios::binary);
    return Json::parse(input);
  }();
  return golden;
}

void expect_same_estimate(const BallEstimate& estimate, const Json& python) {
  EXPECT_NEAR(estimate.x_mm, python.at(0).get<double>(), kTolerance);
  EXPECT_NEAR(estimate.y_mm, python.at(1).get<double>(), kTolerance);
  EXPECT_NEAR(estimate.vx_mm_s, python.at(2).get<double>(), kTolerance);
  EXPECT_NEAR(estimate.vy_mm_s, python.at(3).get<double>(), kTolerance);
  EXPECT_EQ(estimate.is_visible, python.at(4).get<bool>());
  EXPECT_EQ(estimate.is_predicted, python.at(5).get<bool>());
}

TEST(BallFilterComparison, EverySequenceGivesTheEstimatesOfThePythonFilter) {
  const Json& sequences = python_golden().at("sequences");
  int compared_frames = 0;
  for (const Json& sequence : sequences) {
    BallFilter filter(sequence.at("filter_noise").get<double>(), sequence.at("lost_timeout_ms").get<double>());
    int step_number = 0;
    for (const Json& step : sequence.at("steps")) {
      SCOPED_TRACE(sequence.at("name").get<std::string>() + ", step " + std::to_string(step_number++));
      const std::string op = step.at("op").get<std::string>();
      if (op == "reset") {
        filter.reset();
      } else if (op == "set_filter_noise") {
        filter.set_filter_noise(step.at("value").get<double>());
      } else if (op == "set_lost_timeout_ms") {
        filter.set_lost_timeout_ms(step.at("value").get<double>());
      } else {
        ASSERT_EQ(op, "update");
        const Json& point = step.at("measured_mm");
        const std::optional<BoardPoint> measured =
            point.is_null() ? std::nullopt
                            : std::optional<BoardPoint>(BoardPoint{point.at(0).get<double>(), point.at(1).get<double>()});
        expect_same_estimate(filter.update(measured, step.at("t_s").get<double>()), step.at("estimate"));
        ++compared_frames;
      }
    }
  }
  // The numbers of the golden file, so that a file that was cut short cannot pass.
  EXPECT_EQ(sequences.size(), 25U);
  EXPECT_EQ(compared_frames, 961);
}

}  // namespace
}  // namespace ondos
