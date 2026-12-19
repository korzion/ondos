// Unit tests of EditMonitor (#305): the detector and the state flow behind one lock, with fakes for publishing and
// for the scan requests, as vision/tests/test_edit_monitor.py.
#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "edit_test_frames.h"
#include "ondos/vision/edit_monitor.h"

namespace ondos::vision::test_frames {
namespace {

using msg::EditReason;
using msg::EditState;
using Values = std::pair<EditState, std::optional<EditReason>>;

const std::string kMazeId = "maze-1";
constexpr auto kThreadWait = std::chrono::seconds(3);
constexpr auto kFramePause = std::chrono::milliseconds(30);

// What the monitor asked for. The thread tests read it while the monitor thread writes it.
struct Recorder {
  std::vector<msg::VisionEditState> published;
  int scan_requests = 0;
  int cancels = 0;
  int route_stops = 0;
  mutable std::mutex mutex;

  EditMonitorActions actions() {
    return {[this](const msg::VisionEditState& fields) {
              const std::lock_guard<std::mutex> lock(mutex);
              published.push_back(fields);
            },
            [this] { ++scan_requests; }, [this] { ++cancels; }, [this] { ++route_stops; }};
  }

  std::vector<Values> states() const {
    const std::lock_guard<std::mutex> lock(mutex);
    std::vector<Values> values;
    for (const auto& fields : published) {
      values.emplace_back(fields.state, fields.reason);
    }
    return values;
  }

  bool has(const Values& value) const {
    const auto all = states();
    return std::find(all.begin(), all.end(), value) != all.end();
  }
};

class EditMonitorTest : public ::testing::Test {
 protected:
  // One frame handed over and one round of the thread, as the frame loop and the thread would do it.
  void check(const cv::Mat& frame, int times = 1, int markers_found = kMarkerCount) {
    for (int i = 0; i < times; ++i) {
      monitor.submit(frame, markers_found, std::nullopt, settings, now_s);
      monitor.process_pending();
    }
  }

  void wait_for_the_clear_time() { now_s += settings.edit_clear_time_s * 2; }

  void rescan_after_a_hand() {
    check(maze_frame(), 5);
    check(with_hand(maze_frame()), 3);
    check(maze_frame(), 3);
    wait_for_the_clear_time();
    check(maze_frame());
  }

  EditSettings settings = default_settings();
  double now_s = kStartTimeS;
  Recorder recorder;
  EditMonitor monitor{settings, kPlateSizeMm, recorder.actions(), [this] { return now_s; }};
};

TEST_F(EditMonitorTest, TheFirstStateIsPublishedAtStart) {
  monitor.start();
  monitor.stop();
  ASSERT_FALSE(recorder.published.empty());
  const msg::VisionEditState& first = recorder.published.front();
  EXPECT_EQ(first.state, EditState::kOccluded);
  EXPECT_EQ(first.reason, EditReason::kMarkersHidden);
  EXPECT_FALSE(first.maze_id);
}

TEST_F(EditMonitorTest, StartingTwiceThrowsAndAStoppedMonitorCanStartAgain) {
  monitor.start();
  EXPECT_THROW(monitor.start(), std::logic_error);
  monitor.stop();
  EXPECT_NO_THROW(monitor.start());
  monitor.stop();
}

TEST_F(EditMonitorTest, TheHandedOverPixelsAreCopiedSoTheCallerMayReuseItsImage) {
  check(maze_frame(), 5);
  const cv::Mat still = maze_frame();
  for (int i = 0; i < settings.edit_enter_frames + 1; ++i) {
    cv::Mat image = with_hand(maze_frame());
    monitor.submit(image, kMarkerCount, std::nullopt, settings, now_s);
    still.copyTo(image);  // the frame loop draws on or reuses its image before the thread checks it
    monitor.process_pending();
  }
  EXPECT_TRUE(recorder.has(Values(EditState::kHandPresent, EditReason::kHand)));
}

TEST_F(EditMonitorTest, TheDetectorRunsAtEditRateHz) {
  constexpr double kEditRateHz = 5.0;
  const double period_s = 1.0 / kEditRateHz;
  EXPECT_TRUE(monitor.is_frame_due(100.0, kEditRateHz));
  monitor.submit(maze_frame(), kMarkerCount, std::nullopt, settings, 100.0);
  EXPECT_FALSE(monitor.is_frame_due(100.0 + period_s * 0.9, kEditRateHz));
  EXPECT_TRUE(monitor.is_frame_due(100.0 + period_s + 0.001, kEditRateHz));
}

TEST_F(EditMonitorTest, AHandIsPublishedAndARescanIsRequestedOnceThePlayfieldIsStill) {
  rescan_after_a_hand();
  const auto states = recorder.states();
  ASSERT_GE(states.size(), 2U);
  EXPECT_EQ(states[states.size() - 2], Values(EditState::kHandPresent, EditReason::kHand));
  EXPECT_EQ(states.back(), Values(EditState::kRescanning, std::nullopt));
  EXPECT_EQ(recorder.scan_requests, 1);
  check(maze_frame(), 5);
  EXPECT_EQ(recorder.scan_requests, 1);
}

TEST_F(EditMonitorTest, AValidScanMakesItClearWithTheMazeIdAndNoRescanFollowsUntilTheNextEdit) {
  rescan_after_a_hand();
  monitor.scan_succeeded(kMazeId, true);
  EXPECT_EQ(recorder.published.back().state, EditState::kClear);
  EXPECT_EQ(recorder.published.back().maze_id, kMazeId);
  EXPECT_FALSE(recorder.published.back().reason);
  wait_for_the_clear_time();
  check(maze_frame(), 5);
  EXPECT_EQ(recorder.scan_requests, 1);
  EXPECT_EQ(recorder.states().back(), Values(EditState::kClear, std::nullopt));
}

TEST_F(EditMonitorTest, AFailedScanIsNotClearAndIsNotTriedAgain) {
  rescan_after_a_hand();
  monitor.scan_failed(EditReason::kScanDiffers);
  EXPECT_EQ(recorder.states().back(), Values(EditState::kOccluded, EditReason::kScanDiffers));
  wait_for_the_clear_time();
  check(maze_frame(), 5);
  EXPECT_EQ(recorder.scan_requests, 1);
  EXPECT_EQ(recorder.states().back(), Values(EditState::kOccluded, EditReason::kScanDiffers));
}

TEST_F(EditMonitorTest, AHandDuringTheScanCancelsItAndANewRescanFollows) {
  rescan_after_a_hand();
  check(with_hand(maze_frame()), 3);
  EXPECT_EQ(recorder.cancels, 1);
  EXPECT_EQ(recorder.states().back(), Values(EditState::kHandPresent, EditReason::kHand));
  monitor.scan_succeeded(kMazeId, true);  // the late end of the cancelled scan
  EXPECT_EQ(recorder.states().back(), Values(EditState::kHandPresent, EditReason::kHand));
  check(maze_frame(), 3);
  wait_for_the_clear_time();
  check(maze_frame());
  EXPECT_EQ(recorder.scan_requests, 2);
}

TEST_F(EditMonitorTest, ReadMazeShowsRescanningWithoutAScanRequestOfTheFlow) {
  monitor.begin_manual_scan();
  EXPECT_EQ(recorder.states(), std::vector<Values>{Values(EditState::kRescanning, std::nullopt)});
  EXPECT_EQ(recorder.scan_requests, 0);
  monitor.scan_succeeded(kMazeId, false);
  EXPECT_EQ(recorder.published.back().state, EditState::kClear);
  EXPECT_EQ(recorder.published.back().maze_id, kMazeId);
  EXPECT_EQ(recorder.published.back().reason, EditReason::kNoPath);
}

TEST_F(EditMonitorTest, TheStateIsRepeatedEverySecondAlsoWithoutFrames) {
  monitor.process_pending();
  const auto count = recorder.published.size();
  now_s += kEditStateRepeatS - 0.01;
  monitor.process_pending();
  EXPECT_EQ(recorder.published.size(), count);
  now_s += 0.02;
  monitor.process_pending();
  EXPECT_EQ(recorder.published.size(), count + 1);
}

TEST_F(EditMonitorTest, WithoutEditDetectionThereIsNoRescan) {
  settings.edit_detection_enabled = false;
  check(maze_frame(), 5);
  wait_for_the_clear_time();
  check(maze_frame(), 5);
  EXPECT_EQ(recorder.scan_requests, 0);
  EXPECT_EQ(recorder.states().back(), Values(EditState::kOccluded, EditReason::kMarkersHidden));
}

TEST_F(EditMonitorTest, WithoutMarkersTheFrameIsNotUsedAndTheStateIsOccluded) {
  check(maze_frame(), 5);
  check(cv::Mat(), settings.occluded_frames + 1, 0);
  EXPECT_EQ(recorder.states().back(), Values(EditState::kOccluded, EditReason::kMarkersHidden));
}

TEST_F(EditMonitorTest, TheVariablesComeWithEachFrame) {
  check(maze_frame());
  settings.edit_min_area_mm2 = 5000.0;  // the hand is smaller
  check(with_hand(maze_frame()), 5);
  EXPECT_FALSE(recorder.has({EditState::kHandPresent, EditReason::kHand}));
  settings.edit_min_area_mm2 = default_settings().edit_min_area_mm2;
  check(with_hand(maze_frame()), 5);
  EXPECT_EQ(recorder.states().back(), Values(EditState::kHandPresent, EditReason::kHand));
}

TEST_F(EditMonitorTest, TheExitOfTheLastValidMazeIsNotTakenForAHand) {
  const MazeGrid maze = example_maze({{"exit_x_mm", 20.0}, {"exit_y_mm", -20.0}, {"exit_radius_mm", 20.0}});
  monitor.set_maze(maze);
  check(maze_frame(), 3);
  check(with_blob(maze_frame(), maze.exit_mm(), 7), 5);
  EXPECT_FALSE(recorder.has({EditState::kHandPresent, EditReason::kHand}));
}

TEST_F(EditMonitorTest, AHandAfterAValidScanStopsTheRoutesOnce) {
  // C.8: the routes stop when the edit starts, once for the edit, not for every check that sees the hand.
  rescan_after_a_hand();
  monitor.scan_succeeded(kMazeId, true);
  const int before = recorder.route_stops;
  check(maze_frame(), 3);
  EXPECT_EQ(recorder.route_stops, before);  // clear: the routes go on
  check(with_hand(maze_frame()), settings.edit_enter_frames + 3);
  EXPECT_EQ(recorder.states().back(), Values(EditState::kHandPresent, EditReason::kHand));
  EXPECT_EQ(recorder.route_stops, before + 1);
}

// ---- the thread, with the real clock

double steady_now_s() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

TEST(EditMonitorThread, PublishesAHandAndStops) {
  Recorder recorder;
  const EditSettings settings = default_settings();
  EditMonitor monitor(settings, kPlateSizeMm, recorder.actions(), steady_now_s);
  monitor.start();
  for (int i = 0; i < settings.edit_enter_frames + 4; ++i) {
    monitor.submit(maze_frame(), kMarkerCount, std::nullopt, settings, steady_now_s());
    std::this_thread::sleep_for(kFramePause);
  }
  const auto deadline = std::chrono::steady_clock::now() + kThreadWait;
  while (!recorder.has({EditState::kHandPresent, EditReason::kHand}) && std::chrono::steady_clock::now() < deadline) {
    monitor.submit(with_hand(maze_frame()), kMarkerCount, std::nullopt, settings, steady_now_s());
    std::this_thread::sleep_for(kFramePause);
  }
  monitor.stop();
  EXPECT_TRUE(recorder.has({EditState::kHandPresent, EditReason::kHand}));
}

TEST(EditMonitorThread, AnErrorInOneRoundDoesNotEndTheThread) {
  std::atomic<int> calls{0};
  EditMonitorActions actions;
  actions.publish = [&calls](const msg::VisionEditState&) {
    if (++calls == 2) {
      throw std::runtime_error("the bus is gone for a moment");
    }
  };
  actions.request_scan = [] {};
  actions.cancel_scan = [] {};
  actions.stop_routes = [] {};
  const EditSettings settings = default_settings();
  EditMonitor monitor(settings, kPlateSizeMm, std::move(actions), steady_now_s);
  monitor.start();  // the first publish
  for (int i = 0; i < settings.edit_enter_frames + 6; ++i) {  // the second publish fails inside the thread
    monitor.submit(with_hand(maze_frame()), kMarkerCount, std::nullopt, settings, steady_now_s());
    std::this_thread::sleep_for(kFramePause);
  }
  monitor.submit(maze_frame(), kMarkerCount, std::nullopt, settings, steady_now_s());
  const auto deadline = std::chrono::steady_clock::now() + kThreadWait;
  while (calls < 3 && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(kFramePause);
  }
  monitor.stop();
  EXPECT_GE(calls, 3);
}

TEST(EditMonitorThread, TheDestructorStopsTheThread) {
  Recorder recorder;
  {
    EditMonitor monitor(default_settings(), kPlateSizeMm, recorder.actions(), steady_now_s);
    monitor.start();
  }
  EXPECT_FALSE(recorder.published.empty());
}

}  // namespace
}  // namespace ondos::vision::test_frames
