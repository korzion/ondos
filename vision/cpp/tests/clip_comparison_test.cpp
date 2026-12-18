// Comparison test of the clip files (#299, CONTRIBUTING, C++ port): golden/clip/ holds a clip and arrival-times files
// written by the Python ClipWriter and write_clip (see the README next to them). The C++ ClipReader must read the
// Python clip, and the C++ ClipWriter and write_clip must write the same arrival-times files byte for byte.
#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <opencv2/imgcodecs.hpp>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "clip_helpers.h"
#include "ondos/json.h"
#include "ondos/vision/clip_reader.h"
#include "ondos/vision/clip_writer.h"

namespace ondos::vision {
namespace {

namespace fs = std::filesystem;

const fs::path kGoldenDir = fs::path(ONDOS_VISION_GOLDEN_DIR) / "clip";

constexpr int kWidthPx = 64;
constexpr int kHeightPx = 48;
constexpr double kFpsHz = 30.0;
constexpr int kSmallSidePx = 8;
constexpr int kHelperFrameCount = 7;
constexpr double kRecordedStartS = 1700000000.0;
const std::vector<double> kRecordedGapsS = {0.010, 0.020, 0.010, 0.030, 0.010};
// The times that rounding_arrival_times.csv was written with (repr of the Python floats).
const std::vector<double> kRoundingTimesS = {
    0.0, 5e-07, 1.5e-06, 2.5e-07, 1.0000005, 0.1234565, 1797256800.1234565, 1797256800.999999, 1797256800.9999995,
    12345.6789};
// JPEG decoders of FFmpeg (Python) and libjpeg (C++ OpenCV) round differently; README.md, "Tolerance".
constexpr double kMaxPixelDifference = 8.0;
constexpr double kMaxMeanPixelDifference = 2.0;
constexpr std::size_t kNumberTextSize = 64;

// Frame n of the golden clip: smooth gradients that never wrap past 255 (README.md).
cv::Mat test_frame(int index) {
  cv::Mat frame(kHeightPx, kWidthPx, CV_8UC3);
  for (int y = 0; y < kHeightPx; ++y) {
    for (int x = 0; x < kWidthPx; ++x) {
      frame.at<cv::Vec3b>(y, x) = cv::Vec3b(static_cast<uchar>(x * 2 + index * 10),
                                            static_cast<uchar>(y * 3 + index * 10),
                                            static_cast<uchar>(x + y + index * 20));
    }
  }
  return frame;
}

cv::Mat small_frame() { return cv::Mat(kSmallSidePx, kSmallSidePx, CV_8UC3, cv::Scalar::all(0)); }

std::vector<double> recorded_times_s() {
  std::vector<double> times_s{kRecordedStartS};
  for (const double gap_s : kRecordedGapsS) {
    times_s.push_back(times_s.back() + gap_s);
  }
  return times_s;
}

// A time as the arrival-times file holds it: 6 decimals, read back as a double.
double as_written(double t_s) {
  char text[kNumberTextSize];
  std::snprintf(text, sizeof(text), "%.6f", t_s);
  return std::strtod(text, nullptr);
}

std::string file_bytes(const fs::path& path) {
  std::ifstream file(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

class ClipComparison : public ::testing::Test {
 protected:
  void SetUp() override {
    const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
    folder_ = fs::temp_directory_path() / (std::string("ondos_clip_comparison_") +
                                           std::to_string(std::random_device{}()) + "_" + info->name());
    fs::remove_all(folder_);
    fs::create_directories(folder_);
  }
  void TearDown() override {
    std::error_code ignored;
    fs::remove_all(folder_, ignored);
  }

  fs::path folder_;
};

TEST_F(ClipComparison, ThePythonClipIsReadWithItsTimesAndFrames) {
  ClipReader reader(kGoldenDir / "python_clip");
  const std::vector<double> times_s = recorded_times_s();
  for (std::size_t index = 0; index < times_s.size(); ++index) {
    SCOPED_TRACE("frame " + std::to_string(index));
    ASSERT_FALSE(reader.is_finished());
    EXPECT_EQ(reader.next_offset_s(), as_written(times_s[index]) - as_written(times_s[0]));
    const std::optional<cv::Mat> frame = reader.read_frame();
    ASSERT_TRUE(frame);
    const cv::Mat python_frame =
        cv::imread((kGoldenDir / ("python_frame_" + std::to_string(index) + ".png")).string(), cv::IMREAD_COLOR);
    ASSERT_FALSE(python_frame.empty());
    ASSERT_EQ(frame->size(), python_frame.size());
    ASSERT_EQ(frame->type(), python_frame.type());
    cv::Mat difference;
    cv::absdiff(*frame, python_frame, difference);
    double max_difference = 0.0;
    cv::minMaxLoc(difference.reshape(1), nullptr, &max_difference);
    const double mean_difference = cv::mean(difference.reshape(1))[0];
    EXPECT_LE(max_difference, kMaxPixelDifference);
    EXPECT_LE(mean_difference, kMaxMeanPixelDifference);
  }
  EXPECT_TRUE(reader.is_finished());
  EXPECT_FALSE(reader.read_frame());
}

TEST_F(ClipComparison, TheArrivalTimesAreWrittenAsPythonWritesThem) {
  {
    ClipWriter writer(folder_ / "clip", kFpsHz);
    const std::vector<double> times_s = recorded_times_s();
    for (std::size_t index = 0; index < times_s.size(); ++index) {
      writer.write(test_frame(static_cast<int>(index)), times_s[index]);
    }
  }
  EXPECT_EQ(file_bytes(folder_ / "clip" / "arrival_times.csv"),
            file_bytes(kGoldenDir / "python_clip" / "arrival_times.csv"));
}

TEST_F(ClipComparison, TimesAreRoundedToSixDecimalsAsPythonRoundsThem) {
  {
    ClipWriter writer(folder_ / "clip", kFpsHz);
    for (const double t_s : kRoundingTimesS) {
      writer.write(small_frame(), t_s);
    }
  }
  EXPECT_EQ(file_bytes(folder_ / "clip" / "arrival_times.csv"), file_bytes(kGoldenDir / "rounding_arrival_times.csv"));
}

TEST_F(ClipComparison, WriteClipWithoutTimesWritesWhatPythonWrites) {
  const std::vector<cv::Mat> frames(kHelperFrameCount, small_frame());
  const std::vector<std::pair<double, std::string>> cases = {{30.0, "write_clip_30hz_arrival_times.csv"},
                                                             {29.97, "write_clip_29.97hz_arrival_times.csv"}};
  for (const auto& [fps_hz, golden_name] : cases) {
    SCOPED_TRACE(golden_name);
    const fs::path clip_dir = folder_ / golden_name;
    tests::write_clip(clip_dir, frames, fps_hz);
    EXPECT_EQ(file_bytes(clip_dir / "arrival_times.csv"), file_bytes(kGoldenDir / golden_name));
  }
}

// The times are compared exactly: PythonRandom gives Python's numbers, and the sums are done in the same order.
TEST(ClipJitterComparison, JitteredTimesAreThoseOfPython) {
  constexpr std::size_t kJitterCaseCount = 7;  // as in the README: a golden file cut short must not pass
  std::ifstream input(kGoldenDir / "python_jittered_arrival_times.json");
  const Json cases = Json::parse(input).at("cases");
  ASSERT_EQ(cases.size(), kJitterCaseCount);
  for (const Json& golden_case : cases) {
    SCOPED_TRACE(golden_case.at("seed").dump());
    tests::PythonRandom rng(golden_case.at("seed").get<std::uint32_t>());
    const std::vector<double> times_s = tests::jittered_arrival_times_s(
        golden_case.at("frame_count").get<int>(), golden_case.at("fps_hz").get<double>(),
        golden_case.at("jitter_ms").get<double>(), rng);
    EXPECT_EQ(times_s, golden_case.at("times_s").get<std::vector<double>>());
  }
}

}  // namespace
}  // namespace ondos::vision
