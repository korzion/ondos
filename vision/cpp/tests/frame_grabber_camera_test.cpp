// FrameGrabber with a camera (#299): the helper thread, the hand-over of the newest frame to the loop, exposure and
// closing. A stand-in Camera replaces the USB camera (there is none in CI). Threads need the real EventLoop and clock
// (shared/cpp fakes.h), so this test links ondos::shared_runtime and runs in real time, a fraction of a second.
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "ondos/clock.h"
#include "ondos/event_loop.h"
#include "ondos/vision/camera.h"
#include "ondos/vision/clip_reader.h"
#include "ondos/vision/frame_grabber.h"

namespace ondos::vision {
namespace {

namespace fs = std::filesystem;

constexpr int kFrameSidePx = 8;
constexpr auto kFramePeriod = std::chrono::milliseconds(2);  // the stand-in camera's rate
constexpr auto kCheckPeriod = std::chrono::milliseconds(5);
constexpr auto kTestLimit = std::chrono::seconds(5);  // a test that hangs fails instead
constexpr auto kQuietTime = std::chrono::milliseconds(100);
constexpr int kWantedFrames = 5;
constexpr double kFpsHz = 30.0;
const CameraSettings kSettings{kFrameSidePx, kFrameSidePx, kFpsHz};

// What a stand-in camera saw, readable from the test thread.
struct CameraLog {
  std::mutex mutex;
  std::vector<std::pair<double, double>> exposures;
  std::thread::id exposure_thread;
  bool is_closed = false;

  bool was_closed() {
    const std::lock_guard<std::mutex> lock(mutex);
    return is_closed;
  }
  bool has_exposure() {
    const std::lock_guard<std::mutex> lock(mutex);
    return !exposures.empty();
  }
};

// Gives a frame every kFramePeriod.
class StandInCamera final : public Camera {
 public:
  explicit StandInCamera(std::shared_ptr<CameraLog> log) : log_(std::move(log)) {}
  ~StandInCamera() override {
    const std::lock_guard<std::mutex> lock(log_->mutex);
    log_->is_closed = true;
  }
  StandInCamera(const StandInCamera&) = delete;
  StandInCamera& operator=(const StandInCamera&) = delete;
  StandInCamera(StandInCamera&&) = delete;
  StandInCamera& operator=(StandInCamera&&) = delete;

  bool grab() override {
    std::this_thread::sleep_for(kFramePeriod);
    return true;
  }
  bool retrieve(cv::Mat& frame) override {
    frame = cv::Mat(kFrameSidePx, kFrameSidePx, CV_8UC1, cv::Scalar::all(0));
    return true;
  }
  void set_exposure(double exposure, double gain) override {
    const std::lock_guard<std::mutex> lock(log_->mutex);
    log_->exposures.emplace_back(exposure, gain);
    log_->exposure_thread = std::this_thread::get_id();
  }

 private:
  std::shared_ptr<CameraLog> log_;
};

CameraOpener opener_for(const std::shared_ptr<CameraLog>& log) {
  return [log](int, const CameraSettings&) -> std::unique_ptr<Camera> { return std::make_unique<StandInCamera>(log); };
}

struct Given {
  double t_arrival_s = 0.0;
  double given_at_s = 0.0;
  std::thread::id thread;
};

// Runs the loop until the condition holds (checked every kCheckPeriod) or kTestLimit has passed.
void run_until(EventLoop& loop, const std::function<bool()>& is_done) {
  const auto checks = loop.call_every(kCheckPeriod, [&] {
    if (is_done()) {
      loop.stop();
    }
  });
  const auto limit = loop.call_after(kTestLimit, [&] { loop.stop(); });
  loop.run();
  loop.cancel(checks);
  loop.cancel(limit);
}

void run_for(EventLoop& loop, std::chrono::milliseconds duration) {
  loop.call_after(duration, [&] { loop.stop(); });
  loop.run();
}

// Opens the camera and runs the loop until the result is there.
bool is_opened(EventLoop& loop, FrameGrabber& grabber, int camera_index) {
  std::optional<bool> result;
  grabber.open(camera_index, [&](bool is_open) { result = is_open; });
  run_until(loop, [&] { return result.has_value(); });
  return result.value_or(false);
}

TEST(FrameGrabberCamera, FramesComeInTheLoopThreadInArrivalOrder) {
  EventLoop loop;
  auto log = std::make_shared<CameraLog>();
  std::vector<Given> given;
  FrameGrabber grabber(
      loop, kSettings,
      [&](const cv::Mat&, double t_arrival_s) {
        given.push_back({t_arrival_s, now_s(), std::this_thread::get_id()});
      },
      opener_for(log));
  ASSERT_TRUE(is_opened(loop, grabber, 0));
  run_until(loop, [&] { return given.size() >= static_cast<std::size_t>(kWantedFrames); });
  grabber.close();

  ASSERT_GE(given.size(), static_cast<std::size_t>(kWantedFrames));
  for (std::size_t index = 0; index < given.size(); ++index) {
    EXPECT_EQ(given[index].thread, std::this_thread::get_id());
    EXPECT_LE(given[index].t_arrival_s, given[index].given_at_s);
    if (index > 0) {
      EXPECT_GT(given[index].t_arrival_s, given[index - 1].t_arrival_s);
    }
  }
}

TEST(FrameGrabberCamera, TheHelperThreadSetsTheExposure) {
  EventLoop loop;
  auto log = std::make_shared<CameraLog>();
  FrameGrabber grabber(loop, kSettings, [](const cv::Mat&, double) {}, opener_for(log));
  ASSERT_TRUE(is_opened(loop, grabber, 0));
  grabber.set_exposure(-6.0, 4.0);
  run_until(loop, [&] { return log->has_exposure(); });
  grabber.close();

  const std::lock_guard<std::mutex> lock(log->mutex);
  ASSERT_EQ(log->exposures.size(), 1U);
  EXPECT_EQ(log->exposures[0], std::make_pair(-6.0, 4.0));
  EXPECT_NE(log->exposure_thread, std::this_thread::get_id());
}

TEST(FrameGrabberCamera, ACameraThatCannotBeOpenedGivesNoFrames) {
  EventLoop loop;
  int given = 0;
  FrameGrabber grabber(
      loop, kSettings, [&](const cv::Mat&, double) { ++given; },
      [](int, const CameraSettings&) -> std::unique_ptr<Camera> { return nullptr; });
  EXPECT_FALSE(is_opened(loop, grabber, 0));
  grabber.set_exposure(-6.0, 4.0);  // no camera: nothing to do
  run_for(loop, kQuietTime);
  EXPECT_EQ(given, 0);
}

// Opening takes about 5 s with DirectShow: the loop goes on meanwhile, so that Vision still answers commands (#444).
TEST(FrameGrabberCamera, ASlowOpeningDoesNotStopTheLoop) {
  EventLoop loop;
  auto log = std::make_shared<CameraLog>();
  std::atomic<bool> may_open{false};
  std::thread::id opening_thread;
  FrameGrabber grabber(loop, kSettings, [](const cv::Mat&, double) {},
                       [&](int camera_index, const CameraSettings& settings) {
                         opening_thread = std::this_thread::get_id();
                         while (!may_open) {
                           std::this_thread::sleep_for(kFramePeriod);
                         }
                         return opener_for(log)(camera_index, settings);
                       });
  bool is_open = false;
  grabber.open(0, [&](bool result) { is_open = result; });
  int ticks = 0;
  const auto ticking = loop.call_every(kCheckPeriod, [&] { ++ticks; });
  run_for(loop, kQuietTime);
  EXPECT_GT(ticks, 0);
  EXPECT_FALSE(is_open);
  may_open = true;
  run_until(loop, [&] { return is_open; });
  loop.cancel(ticking);
  grabber.close();
  EXPECT_TRUE(is_open);
  EXPECT_NE(opening_thread, std::this_thread::get_id());
}

TEST(FrameGrabberCamera, AClosedCameraGivesNoOpeningResult) {
  EventLoop loop;
  FrameGrabber grabber(loop, kSettings, [](const cv::Mat&, double) {}, opener_for(std::make_shared<CameraLog>()));
  int results = 0;
  grabber.open(0, [&](bool) { ++results; });
  grabber.close();
  run_for(loop, kQuietTime);
  EXPECT_EQ(results, 0);
}

TEST(FrameGrabberCamera, NoFrameIsGivenAfterClose) {
  EventLoop loop;
  auto log = std::make_shared<CameraLog>();
  int given = 0;
  FrameGrabber grabber(loop, kSettings, [&](const cv::Mat&, double) { ++given; }, opener_for(log));
  ASSERT_TRUE(is_opened(loop, grabber, 0));
  run_until(loop, [&] { return given >= kWantedFrames; });
  grabber.close();
  const int given_at_close = given;
  run_for(loop, kQuietTime);
  EXPECT_EQ(given, given_at_close);
  EXPECT_TRUE(log->was_closed());
}

TEST(FrameGrabberCamera, OpeningAnotherCameraClosesTheFirst) {
  EventLoop loop;
  auto first = std::make_shared<CameraLog>();
  auto second = std::make_shared<CameraLog>();
  int given = 0;
  int opened = 0;
  FrameGrabber grabber(
      loop, kSettings, [&](const cv::Mat&, double) { ++given; },
      [&](int camera_index, const CameraSettings& settings) {
        ++opened;
        return opener_for(camera_index == 0 ? first : second)(camera_index, settings);
      });
  ASSERT_TRUE(is_opened(loop, grabber, 0));
  ASSERT_TRUE(is_opened(loop, grabber, 1));
  EXPECT_TRUE(first->was_closed());
  run_until(loop, [&] { return given >= kWantedFrames; });
  grabber.close();
  EXPECT_EQ(opened, 2);
  EXPECT_GE(given, kWantedFrames);
}

TEST(FrameGrabberCamera, RecordingSavesEveryGivenFrameUnlessItIsPaused) {
  const fs::path clip_dir = fs::temp_directory_path() /
                            (std::string("ondos_camera_recording_") + std::to_string(std::random_device{}()));
  EventLoop loop;
  auto log = std::make_shared<CameraLog>();
  int given = 0;
  int given_while_paused = 0;
  {
    FrameGrabber grabber(loop, kSettings, [&](const cv::Mat&, double) { ++given; }, opener_for(log));
    grabber.start_recording(clip_dir);
    grabber.set_recording_paused(true);
    ASSERT_TRUE(is_opened(loop, grabber, 0));
    run_until(loop, [&] { return given >= kWantedFrames; });
    given_while_paused = given;
    grabber.set_recording_paused(false);
    run_until(loop, [&] { return given >= given_while_paused + kWantedFrames; });
    grabber.close();
  }
  ClipReader reader(clip_dir);
  int recorded = 0;
  while (reader.read_frame()) {
    ++recorded;
  }
  EXPECT_EQ(recorded, given - given_while_paused);
  std::error_code ignored;
  fs::remove_all(clip_dir, ignored);
}

}  // namespace
}  // namespace ondos::vision
