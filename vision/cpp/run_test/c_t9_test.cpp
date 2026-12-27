// Tests of C-T9 (#305) on the fakes, whose virtual clock plays the clip without waiting; EditMonitor runs in the loop
// (c_t9_with), as threads do not follow the virtual clock.
//
// golden/c_t9/ was made by vision/run_test.py (see the README there): frames of the synthetic clip, its arrival times
// and the output of `run_test.py C-T9 --input <case>` for each case. An input that cannot be used gives the same output
// as Python, line for line. A played clip gives the same checks with the same results; its details and printed lines
// carry times of the real-time Python run, so they are not compared.
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <opencv2/core/utils/logger.hpp>
#include <opencv2/imgcodecs.hpp>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "c_t9_clip.h"
#include "c_tests.h"
#include "clip_helpers.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"
#include "ondos/test_suite.h"
#include "ondos/vision/vision_config.h"
#include "python_random.h"

namespace ondos::vision::requirement_tests {
namespace {

namespace fs = std::filesystem;

const fs::path kGoldenDir = fs::u8path(ONDOS_VISION_GOLDEN_DIR) / "c_t9";
const fs::path kFixtureDir = fs::u8path(ONDOS_MODULE_DIR) / "fixtures" / "C-T9";
const fs::path kRepoDir = fs::u8path(ONDOS_MODULE_DIR).parent_path();
// The frames of camera_frames.cpp and camera_frames.py (#298) differ by at most 1 level in at most this share of the
// values; the shadow only scales them down.
constexpr int kMaxLevelDifference = 1;
constexpr double kMaxDifferentShare = 0.001;

const Json& golden() {
  static const Json data = [] {
    std::ifstream input(kGoldenDir / "python_c_t9_golden.json");
    return Json::parse(input);
  }();
  return data;
}

Json fixture_params() {
  std::ifstream input(kFixtureDir / "params.json");
  return Json::parse(input);
}

struct RunResult {
  int exit_code = -1;
  std::string out;
};

RunResult run_c_t9(const fs::path& input_dir) {
  TestSuite suite(ONDOS_MODULE_DIR);
  suite.add("C-T9", "False pauses", "C-R9", [](TestContext& t) { c_t9_with(t, false); });
  std::vector<std::string> arguments{"run_test", "C-T9", "--input", input_dir.u8string()};
  std::vector<char*> argv;
  for (std::string& argument : arguments) {
    argv.push_back(argument.data());
  }
  cv::utils::logging::setLogLevel(cv::utils::logging::LOG_LEVEL_WARNING);
  ::testing::internal::CaptureStdout();
  RunResult run;
  run.exit_code = suite.main(static_cast<int>(argv.size()), argv.data());
  std::cout.flush();
  run.out = ::testing::internal::GetCapturedStdout();
  return run;
}

void replace_all(std::string& text, const std::string& from, const std::string& to) {
  for (auto at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size())) {
    text.replace(at, from.size(), to);
  }
}

// The header, the PASS / FAIL lines without their details and the result: what a played clip must match.
std::vector<std::string> checks_of(const std::string& out) {
  std::vector<std::string> checks;
  std::istringstream lines(out);
  for (std::string line; std::getline(lines, line);) {
    const bool is_check = line.rfind("  PASS  ", 0) == 0 || line.rfind("  FAIL  ", 0) == 0;
    if (is_check) {
      checks.push_back(line.substr(0, line.rfind("  (")));
    } else if (line.rfind("C-T9", 0) == 0) {
      checks.push_back(line);
    }
  }
  return checks;
}

// A folder of its own for one case, removed afterwards.
class CaseFolder {
 public:
  CaseFolder() : path_(fs::temp_directory_path() / ("ondos_c_t9_test_" + std::to_string(std::random_device{}()))) {
    fs::create_directories(path_);
  }
  ~CaseFolder() {
    std::error_code ignored;
    fs::remove_all(path_, ignored);
  }
  CaseFolder(const CaseFolder&) = delete;
  CaseFolder& operator=(const CaseFolder&) = delete;
  CaseFolder(CaseFolder&&) = delete;
  CaseFolder& operator=(CaseFolder&&) = delete;

  [[nodiscard]] const fs::path& path() const { return path_; }

 private:
  fs::path path_;
};

TEST(CT9Clip, TheFramesAreThoseOfPython) {
  const Json params = fixture_params();
  const VisionConfig config = load_vision_config(kRepoDir / fs::u8path(params.at("vision_config").get<std::string>()));
  const MazeGrid maze = MazeGrid::load(kRepoDir / fs::u8path(params.at("maze_file").get<std::string>()));
  SyntheticClip synthetic = synthetic_clip(params.at("synthetic"));
  synthetic.noise_sigma = 0.0;  // the noise of camera_frames.cpp is C++'s
  ASSERT_FALSE(golden().at("frames").empty());
  for (const Json& expected : golden().at("frames")) {
    const std::string file = expected.at("file");
    const cv::Mat python = cv::imread((kGoldenDir / "frames" / fs::u8path(file)).string(), cv::IMREAD_COLOR);
    ASSERT_FALSE(python.empty()) << file;
    const cv::Mat frame = c_t9_synthetic_frame(expected.at("t_s").get<double>(), maze, config, synthetic,
                                               expected.at("frame_index").get<int>());
    ASSERT_EQ(frame.size(), python.size()) << file;
    cv::Mat difference;
    cv::absdiff(frame, python, difference);
    double largest = 0.0;
    cv::minMaxLoc(difference.reshape(1), nullptr, &largest);
    const double different_share =
        static_cast<double>(cv::countNonZero(difference.reshape(1))) / static_cast<double>(difference.total() * 3);
    EXPECT_LE(largest, kMaxLevelDifference) << file;
    EXPECT_LE(different_share, kMaxDifferentShare) << file;
  }
}

TEST(CT9Clip, TheArrivalTimesAreThoseOfPython) {
  const SyntheticClip synthetic = synthetic_clip(fixture_params().at("synthetic"));
  const Json& expected = golden().at("arrival_times_s");
  tests::PythonRandom random(synthetic.seed);
  const std::vector<double> times_s = tests::jittered_arrival_times_s(
      static_cast<int>(expected.size()), synthetic.fps_hz, synthetic.jitter_ms, random);
  ASSERT_EQ(times_s.size(), expected.size());
  for (std::size_t index = 0; index < times_s.size(); ++index) {
    EXPECT_DOUBLE_EQ(times_s[index], expected[index].get<double>()) << "frame " << index;
  }
}

// The cases of one kind: whole_output for inputs that cannot be used, else played clips.
void compare_cases(bool is_whole_output) {
  int count = 0;
  for (const Json& expected : golden().at("cases")) {
    if (expected.at("whole_output").get<bool>() != is_whole_output) {
      continue;
    }
    ++count;
    const std::string name = expected.at("name");
    const CaseFolder folder;
    std::ofstream(folder.path() / "params.json") << expected.at("params");
    const RunResult run = run_c_t9(folder.path());
    std::string out = run.out;
    // The runner prints the input folder as it resolves it: on Windows the temp folder can come in its short 8.3 form
    // (RUNNER~1), which the resolved path spells out.
    replace_all(out, fs::weakly_canonical(fs::absolute(folder.path())).u8string(), "<INPUT>");
    const std::string python = expected.at("stdout");
    if (expected.at("whole_output").get<bool>()) {
      EXPECT_EQ(out, python) << name;
    } else {
      EXPECT_EQ(checks_of(out), checks_of(python)) << name << '\n' << out;
    }
    EXPECT_EQ(run.exit_code, expected.at("exit_code").get<int>()) << name;
  }
  EXPECT_GT(count, 0);
}

TEST(CT9Comparison, AnInputThatCannotBeUsedGivesPythonsOutput) { compare_cases(true); }

TEST(CT9Comparison, APlayedClipGivesPythonsChecksAndResults) { compare_cases(false); }

}  // namespace
}  // namespace ondos::vision::requirement_tests
