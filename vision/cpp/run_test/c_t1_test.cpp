// Unit tests of C-T1 (#303): what the comparison test with Python leaves out. The measured rate, which the virtual
// clock of the fakes makes exact, and recorded clips, which are written here.
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <limits>
#include <opencv2/core.hpp>
#include <string>
#include <utility>
#include <vector>

#include "c_t1_runs.h"
#include "c_t1_sheet.h"
#include "c_t1_simulation.h"
#include "ondos/json.h"
#include "ondos/vision/clip_format.h"
#include "ondos/vision/clip_writer.h"
#include "temp_folder.h"

namespace ondos::vision::requirement_tests {
namespace {

namespace fs = std::filesystem;

constexpr double kBallDiameterMm = 12.7;
constexpr double kFpsHz = 20.0;

Json fixture(const std::string& name) {
  std::ifstream input(std::string(ONDOS_MODULE_DIR) + "/fixtures/C-T1/" + name);
  return Json::parse(input);
}

// The flat plate of the fixture in a short clip: 11 frames for every position after 1 frame without the ball.
Json flat_simulation() {
  Json simulation = fixture("params.json").at("runs").at(0).at("simulation");
  simulation["fps_hz"] = kFpsHz;
  simulation["seconds_per_position"] = 0.55;
  simulation["seconds_between_positions"] = 0.05;
  simulation["noise_sigma"] = 0.0;
  return simulation;
}

Json params_with(const Json& runs) {
  return {{"max_error_mm", 3.0},
          {"min_rate_hz", 15.0},
          {"ball_diameter_mm", kBallDiameterMm},
          {"variables", Json::object()},
          {"runs", runs}};
}

class CT1 : public ::testing::Test {
 protected:
  // The output of C-T1 with these runs and the sheet of the fixture.
  RunResult run(const Json& runs) {
    write_inputs(folder_.path(), params_with(runs), fixture("sheet.json"));
    return run_c_t1(folder_.path());
  }

  [[nodiscard]] fs::path clip_dir() const { return folder_.path() / "clip"; }

  // Writes the first max_frames frames of the flat clip as `--record` would have, with the arrival times time_scale
  // times as far apart.
  static std::vector<tests::Placement> write_flat_clip(const fs::path& dir, double time_scale, int max_frames) {
    ClipWriter writer(dir, kFpsHz);
    int frame_count = 0;
    auto placements = tests::simulate_clip(
        tests::load_sheet(std::string(ONDOS_MODULE_DIR) + "/fixtures/C-T1/sheet.json"), flat_simulation(),
        kBallDiameterMm, [&](const cv::Mat& frame, double t_s) {
          if (frame_count++ < max_frames) {
            writer.write(frame, t_s * time_scale);
          }
        });
    writer.close();
    return placements;
  }

  // The run that names a whole flat clip in clip_dir().
  Json recorded_run(double time_scale = 1.0) {
    Json list = Json::array();
    for (const tests::Placement& placement :
         write_flat_clip(clip_dir(), time_scale, std::numeric_limits<int>::max())) {
      list.push_back({{"position", placement.position},
                      {"first_frame", placement.first_frame},
                      {"last_frame", placement.last_frame}});
    }
    return {{"name", "recorded"}, {"clip", "clip"}, {"placements", list}};
  }

  tests::TempFolder folder_;
};

::testing::AssertionResult has_line(const RunResult& run, const std::string& text) {
  return run.out.find(text) != std::string::npos ? ::testing::AssertionSuccess()
                                                 : ::testing::AssertionFailure() << "no '" << text << "' in\n"
                                                                                 << run.out;
}

TEST_F(CT1, TheRateIsThatOfTheClip) {
  const RunResult result = run({{{"name", "flat"}, {"simulation", flat_simulation()}}});
  EXPECT_EQ(result.exit_code, 0) << result.out;
  EXPECT_TRUE(has_line(result, "PASS  flat: ball samples per second  (lowest 20.0 Hz at "));
}

TEST_F(CT1, ARecordedClipIsPlayedWithItsPlacements) {
  const RunResult result = run(Json::array({recorded_run()}));
  EXPECT_EQ(result.exit_code, 0) << result.out;
  EXPECT_TRUE(has_line(result, "PASS  recorded: calibrate_camera on the first frame"));
  EXPECT_TRUE(has_line(result, "(99 of 99 frames)"));
}

TEST_F(CT1, TheRateFollowsTheArrivalTimesOfTheClip) {
  const RunResult result = run(Json::array({recorded_run(2.0)}));
  EXPECT_EQ(result.exit_code, 1);
  EXPECT_TRUE(has_line(result, "FAIL  recorded: ball samples per second  (lowest 10.0 Hz at "));
}

// The placement of the first position also covers the frame before the ball and the frame after it: 11 seen samples
// in 12 frame periods, 16.7 Hz less the millisecond a timer may add.
TEST_F(CT1, FramesWithoutTheBallLowerTheRate) {
  Json recorded = recorded_run();
  recorded["placements"][0]["first_frame"] = 0;
  recorded["placements"][0]["last_frame"] = 12;
  const RunResult result = run(Json::array({recorded}));
  EXPECT_TRUE(has_line(result, "(lowest 16.6 Hz at back-left (at least 15 Hz))") ||
              has_line(result, "(lowest 16.7 Hz at back-left (at least 15 Hz))"))
      << result.out;
}

// Two positions are told the wrong way round: the ball is 50 mm from where each should be.
TEST_F(CT1, ABallAtAnotherPositionFails) {
  Json recorded = recorded_run();
  std::swap(recorded["placements"][0]["position"], recorded["placements"][1]["position"]);
  const RunResult result = run(Json::array({recorded}));
  EXPECT_EQ(result.exit_code, 1);
  EXPECT_TRUE(has_line(result, "FAIL  recorded: position error at the 9 positions  (worst 50."));
}

// The placement of the first position goes on until the ball rests at the second one, 50 mm further: the error is that
// of the worst sample, not of the first or the best one.
TEST_F(CT1, TheErrorIsThatOfTheWorstSample) {
  Json recorded = recorded_run();
  recorded["placements"][0]["last_frame"] = recorded["placements"][1]["last_frame"];
  const RunResult result = run(Json::array({recorded}));
  EXPECT_EQ(result.exit_code, 1);
  EXPECT_TRUE(has_line(result, "FAIL  recorded: position error at the 9 positions  (worst 50.")) << result.out;
  EXPECT_TRUE(has_line(result, " mm at back-left (at most 3 mm)"));
}

// The placement of the third position also covers the frame before the ball and the frame after it.
TEST_F(CT1, TheLowestRateIsNamedWithItsPosition) {
  Json recorded = recorded_run();
  Json& third = recorded["placements"][2];
  third["first_frame"] = third["first_frame"].get<int>() - 1;
  third["last_frame"] = third["last_frame"].get<int>() + 1;
  EXPECT_TRUE(has_line(run(Json::array({recorded})), " Hz at back-right (at least 15 Hz)"));
}

// The video ends while the ball rests at the second position (its frames are 13 to 23): 11 frames of the first one
// and 3 of the second one were played, and the other positions were never seen.
TEST_F(CT1, AVideoShorterThanItsArrivalTimesEnds) {
  const Json recorded = recorded_run();
  const fs::path short_dir = folder_.path() / "short";
  write_flat_clip(short_dir, 1.0, 16);
  fs::copy_file(short_dir / kClipVideoFileName, clip_dir() / kClipVideoFileName, fs::copy_options::overwrite_existing);
  const RunResult result = run(Json::array({recorded}));
  EXPECT_EQ(result.exit_code, 1);
  EXPECT_TRUE(has_line(result, "(14 of 14 frames)"));
  EXPECT_TRUE(has_line(result, "FAIL  recorded: position error at the 9 positions  (not seen at back-right"));
  EXPECT_TRUE(has_line(result, "FAIL  recorded: ball samples per second  (lowest 0.0 Hz at back-right"));
}

TEST_F(CT1, AClipWithoutFramesFails) {
  const Json recorded = recorded_run();
  std::ofstream(clip_dir() / kClipArrivalTimesFileName) << "frame_index,t_arrival_s\n";
  const RunResult result = run(Json::array({recorded}));
  EXPECT_EQ(result.exit_code, 1);
  EXPECT_FALSE(has_line(result, "calibrate_camera"));
  EXPECT_TRUE(has_line(result, "FAIL  recorded: the 4 markers are seen while the ball rests  (0 of 0 frames)"));
}

TEST_F(CT1, AClipThatIsNotThereFails) {
  Json recorded = recorded_run();
  recorded["clip"] = "another";
  const RunResult result = run(Json::array({recorded}));
  EXPECT_EQ(result.exit_code, 1);
  EXPECT_TRUE(has_line(result, "FAIL  recorded: the clip can be opened  (cannot read the clip in "));
}

}  // namespace
}  // namespace ondos::vision::requirement_tests
