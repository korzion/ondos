// Record mode and clip playback with generated frames, no camera needed (vision/tests/test_clip_playback.py, #299).
// The loop is the fakes' EventLoop: its virtual clock jumps to each clip frame, so playback takes no real time and
// gives the same times on every run.
#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#include "clip_helpers.h"
#include "ondos/clock.h"
#include "ondos/event_loop.h"
#include "ondos/fakes/fakes.h"
#include "ondos/vision/clip_reader.h"
#include "ondos/vision/clip_writer.h"
#include "ondos/vision/frame_grabber.h"

namespace ondos::vision {
namespace {

namespace fs = std::filesystem;

constexpr int kWidthPx = 64;
constexpr int kHeightPx = 48;
constexpr double kFpsHz = 30.0;
constexpr int kFrameCount = 6;
constexpr double kRecordedStartS = 1700000000.0;
const std::vector<double> kRecordedGapsS = {0.010, 0.020, 0.010, 0.030, 0.010};  // uneven on purpose
constexpr double kGapToleranceS = 1e-5;  // the arrival times are Unix times: their sums keep about 1e-7 s
constexpr auto kPlaybackLimit = std::chrono::seconds(60);  // virtual time: every clip here ends long before

const CameraSettings kSettings{kWidthPx, kHeightPx, kFpsHz};

cv::Mat make_frame(int index) {
  return cv::Mat(kHeightPx, kWidthPx, CV_8UC3, cv::Scalar::all(index * 30));
}

std::vector<double> recorded_times_s() {
  std::vector<double> times_s{kRecordedStartS};
  for (const double gap_s : kRecordedGapsS) {
    times_s.push_back(times_s.back() + gap_s);
  }
  return times_s;
}

void write_test_clip(const fs::path& clip_dir) {
  ClipWriter writer(clip_dir, kFpsHz);
  const std::vector<double> times_s = recorded_times_s();
  for (int index = 0; index < kFrameCount; ++index) {
    writer.write(make_frame(index), times_s[static_cast<std::size_t>(index)]);
  }
}

struct Sample {
  cv::Mat frame;
  double t_arrival_s = 0.0;
  double given_at_s = 0.0;
  bool was_clip_finished = false;
};

// Every test gets its own empty folder and a fresh fake broker and clock.
class ClipFiles : public ::testing::Test {
 protected:
  void SetUp() override {
    fakes::reset();
    const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
    folder_ = fs::temp_directory_path() / (std::string("ondos_clip_") + std::to_string(std::random_device{}()) +
                                           "_" + info->name());
    fs::remove_all(folder_);
    fs::create_directories(folder_);
  }
  void TearDown() override {
    std::error_code ignored;
    fs::remove_all(folder_, ignored);
  }

  // Plays the clip through a FrameGrabber until the loop's limit; what the handler was given.
  std::vector<Sample> play(const fs::path& clip_dir, const fs::path& record_dir = {}) {
    std::vector<Sample> samples;
    FrameGrabber grabber(loop_, kSettings, [&](const cv::Mat& frame, double t_arrival_s) {
      samples.push_back({frame.clone(), t_arrival_s, now_s(), grabber.is_clip_finished()});
    });
    if (!record_dir.empty()) {
      grabber.start_recording(record_dir);
    }
    EXPECT_TRUE(grabber.open_clip(clip_dir));
    run_loop();
    EXPECT_TRUE(grabber.is_clip_finished());
    return samples;
  }

  void run_loop() {
    loop_.call_after(kPlaybackLimit, [this] { loop_.stop(); });
    loop_.run();
  }

  fs::path folder_;
  EventLoop loop_;
};

TEST_F(ClipFiles, ClipPlaysBackEveryFrameWithTheRecordedGaps) {
  write_test_clip(folder_ / "clip");
  const std::vector<Sample> samples = play(folder_ / "clip");
  ASSERT_EQ(samples.size(), static_cast<std::size_t>(kFrameCount));
  for (std::size_t index = 0; index < samples.size(); ++index) {
    EXPECT_EQ(samples[index].frame.size(), cv::Size(kWidthPx, kHeightPx));
    EXPECT_EQ(samples[index].frame.channels(), 3);
    if (index > 0) {
      EXPECT_NEAR(samples[index].t_arrival_s - samples[index - 1].t_arrival_s, kRecordedGapsS[index - 1],
                  kGapToleranceS);
    }
  }
}

TEST_F(ClipFiles, AFrameIsNeverGivenBeforeItsArrivalTime) {
  write_test_clip(folder_ / "clip");
  for (const Sample& sample : play(folder_ / "clip")) {
    EXPECT_GE(sample.given_at_s, sample.t_arrival_s);
  }
}

TEST_F(ClipFiles, TheClipIsFinishedInTheHandlerOfItsLastFrame) {
  write_test_clip(folder_ / "clip");
  const std::vector<Sample> samples = play(folder_ / "clip");
  ASSERT_EQ(samples.size(), static_cast<std::size_t>(kFrameCount));
  for (std::size_t index = 0; index + 1 < samples.size(); ++index) {
    EXPECT_FALSE(samples[index].was_clip_finished) << index;
  }
  EXPECT_TRUE(samples.back().was_clip_finished);
}

TEST_F(ClipFiles, RecordingAPlayedClipGivesTheSameFramesAndTimes) {
  write_test_clip(folder_ / "clip");
  const std::vector<Sample> played = play(folder_ / "clip", folder_ / "copy");
  const std::vector<Sample> replayed = play(folder_ / "copy");
  ASSERT_EQ(replayed.size(), static_cast<std::size_t>(kFrameCount));
  for (std::size_t index = 1; index < replayed.size(); ++index) {
    EXPECT_NEAR(replayed[index].t_arrival_s - replayed[index - 1].t_arrival_s,
                played[index].t_arrival_s - played[index - 1].t_arrival_s, kGapToleranceS);
  }
}

TEST_F(ClipFiles, RecordingNeverOverwritesAClip) {
  write_test_clip(folder_ / "clip");
  EXPECT_THROW(ClipWriter(folder_ / "clip", kFpsHz), ClipExistsError);
  FrameGrabber grabber(loop_, kSettings, [](const cv::Mat&, double) {});
  EXPECT_THROW(grabber.start_recording(folder_ / "clip"), ClipExistsError);
}

TEST_F(ClipFiles, AMissingClipCannotBeOpened) {
  FrameGrabber grabber(loop_, kSettings, [](const cv::Mat&, double) {});
  EXPECT_FALSE(grabber.open_clip(folder_ / "nothing"));
  EXPECT_FALSE(grabber.is_clip_finished());
}

TEST_F(ClipFiles, AClipWithoutItsVideoCannotBeOpened) {
  write_test_clip(folder_ / "clip");
  fs::remove(folder_ / "clip" / "video.avi");
  EXPECT_THROW(ClipReader{folder_ / "clip"}, ClipReadError);
}

TEST_F(ClipFiles, ArrivalTimesThatAreNotNumbersCannotBeRead) {
  write_test_clip(folder_ / "clip");
  std::ofstream(folder_ / "clip" / "arrival_times.csv", std::ios::binary)
      << "frame_index,t_arrival_s\r\n0,1700000000.0\r\n1,soon\r\n";
  EXPECT_THROW(ClipReader{folder_ / "clip"}, ClipReadError);
}

TEST_F(ClipFiles, ArrivalTimesWithoutTheirColumnCannotBeRead) {
  write_test_clip(folder_ / "clip");
  std::ofstream(folder_ / "clip" / "arrival_times.csv", std::ios::binary) << "frame_index,t_s\r\n0,1700000000.0\r\n";
  EXPECT_THROW(ClipReader{folder_ / "clip"}, ClipReadError);
}

TEST_F(ClipFiles, BlankLinesAndLfLineEndsAreRead) {
  write_test_clip(folder_ / "clip");
  std::ofstream(folder_ / "clip" / "arrival_times.csv", std::ios::binary)
      << "frame_index,t_arrival_s\n\n0,10.0\n1,10.5\n\n";
  ClipReader reader(folder_ / "clip");
  EXPECT_DOUBLE_EQ(reader.next_offset_s(), 0.0);
  ASSERT_TRUE(reader.read_frame());
  EXPECT_DOUBLE_EQ(reader.next_offset_s(), 0.5);
  ASSERT_TRUE(reader.read_frame());
  EXPECT_TRUE(reader.is_finished());
  EXPECT_FALSE(reader.read_frame());
}

TEST_F(ClipFiles, AVideoShorterThanItsArrivalTimesEndsTheClipThere) {
  write_test_clip(folder_ / "clip");
  std::ofstream(folder_ / "clip" / "arrival_times.csv", std::ios::binary | std::ios::app)
      << "6,1700000000.090000\r\n7,1700000000.100000\r\n";
  EXPECT_EQ(play(folder_ / "clip").size(), static_cast<std::size_t>(kFrameCount));
}

TEST_F(ClipFiles, ClosingInTheHandlerStopsThePlayback) {
  write_test_clip(folder_ / "clip");
  int given = 0;
  FrameGrabber grabber(loop_, kSettings, [&](const cv::Mat&, double) {
    ++given;
    grabber.close();
  });
  ASSERT_TRUE(grabber.open_clip(folder_ / "clip"));
  run_loop();
  EXPECT_EQ(given, 1);
}

TEST_F(ClipFiles, WriteClipWithoutTimesGivesAFrameEveryPeriod) {
  std::vector<cv::Mat> frames;
  for (int index = 0; index < kFrameCount; ++index) {
    frames.push_back(make_frame(index));
  }
  tests::write_clip(folder_ / "clip", frames, kFpsHz);
  const std::vector<Sample> samples = play(folder_ / "clip");
  ASSERT_EQ(samples.size(), frames.size());
  for (std::size_t index = 1; index < samples.size(); ++index) {
    EXPECT_NEAR(samples[index].t_arrival_s - samples[index - 1].t_arrival_s, 1.0 / kFpsHz, kGapToleranceS);
  }
}

TEST_F(ClipFiles, JitteredTimesStartAtThePlaybackStartAndNeverGoBack) {
  constexpr int kJitterFrameCount = 200;
  constexpr double kLargeJitterMs = 40.0;  // more than a period, so the order must be kept by the function
  tests::PythonRandom rng(1);
  const std::vector<double> times_s = tests::jittered_arrival_times_s(kJitterFrameCount, kFpsHz, kLargeJitterMs, rng);
  ASSERT_EQ(times_s.size(), static_cast<std::size_t>(kJitterFrameCount));
  EXPECT_EQ(times_s.front(), tests::kClipPlaybackStartS);
  for (std::size_t index = 1; index < times_s.size(); ++index) {
    EXPECT_GE(times_s[index], times_s[index - 1]);
    const double planned_s = static_cast<double>(index) / kFpsHz;
    EXPECT_LE(times_s[index], planned_s + kLargeJitterMs / 1000.0 + 1e-12);
  }
}

TEST_F(ClipFiles, JitteredTimesNeedAtLeastOneFrame) {
  tests::PythonRandom rng(1);
  EXPECT_THROW(tests::jittered_arrival_times_s(0, kFpsHz, 2.0, rng), std::invalid_argument);
}

TEST_F(ClipFiles, WriteClipRefusesTimesThatDoNotMatchTheFrames) {
  const std::vector<cv::Mat> frames{make_frame(0), make_frame(1)};
  EXPECT_THROW(tests::write_clip(folder_ / "clip", frames, kFpsHz, std::vector<double>{0.0}), std::invalid_argument);
}

}  // namespace
}  // namespace ondos::vision
