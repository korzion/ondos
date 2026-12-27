// Unit tests of EditStateFlow (#305): the rules of vision/edit_state (section 5.5, IF-04), as
// vision/tests/test_edit_state_flow.py.
#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <utility>

#include "edit_test_frames.h"
#include "ondos/vision/edit_detector.h"
#include "ondos/vision/edit_state_flow.h"

namespace ondos::vision {
namespace {

using msg::EditReason;
using msg::EditState;

const EditObservation kHand{EditState::kHandPresent, EditReason::kHand, false};
const EditObservation kOccluded{EditState::kOccluded, EditReason::kMarkersHidden, false};
const EditObservation kClearSettling{EditState::kClear, std::nullopt, false};
const EditObservation kClearDue{EditState::kClear, std::nullopt, true};
const std::string kMazeId = "maze-1";
constexpr double kStartTimeS = 50.0;

using Values = std::pair<EditState, std::optional<EditReason>>;

class EditStateFlowTest : public ::testing::Test {
 protected:
  Values values() const { return {flow.state(), flow.reason()}; }

  void rescan_after_a_hand() {
    flow.update(kHand);
    flow.update(kClearSettling);
    ASSERT_TRUE(flow.update(kClearDue).start_scan);
  }

  double now_s = kStartTimeS;
  EditStateFlow flow{[this] { return now_s; }};
};

TEST_F(EditStateFlowTest, BeforeAnythingIsSeenTheStateIsOccludedAndNotClear) {
  EXPECT_EQ(values(), Values(EditState::kOccluded, EditReason::kMarkersHidden));
  EXPECT_FALSE(flow.maze_id());
}

TEST_F(EditStateFlowTest, AHandAndAnOcclusionArePassedOnWithTheirReason) {
  flow.update(kHand);
  EXPECT_EQ(values(), Values(EditState::kHandPresent, EditReason::kHand));
  flow.update(kOccluded);
  EXPECT_EQ(values(), Values(EditState::kOccluded, EditReason::kMarkersHidden));
}

TEST_F(EditStateFlowTest, TheHandLeavingDoesNotMakeItClear) {
  flow.update(kHand);
  const EditStateStep step = flow.update(kClearSettling);
  EXPECT_EQ(values(), Values(EditState::kHandPresent, EditReason::kHand));
  EXPECT_FALSE(step.start_scan);
}

TEST_F(EditStateFlowTest, ADueRescanStartsAScanOnceAndShowsRescanning) {
  flow.update(kHand);
  EXPECT_TRUE(flow.update(kClearDue).start_scan);
  EXPECT_EQ(values(), Values(EditState::kRescanning, std::nullopt));
  EXPECT_FALSE(flow.update(kClearDue).start_scan);
}

TEST_F(EditStateFlowTest, AValidScanMakesItClearWithTheMazeId) {
  rescan_after_a_hand();
  flow.scan_succeeded(kMazeId, true);
  EXPECT_EQ(values(), Values(EditState::kClear, std::nullopt));
  const msg::VisionEditState fields = flow.fields();
  EXPECT_EQ(fields.state, EditState::kClear);
  EXPECT_EQ(fields.maze_id, kMazeId);
  EXPECT_FALSE(fields.reason);
  EXPECT_FALSE(fields.game_id);  // VisionNode adds it
}

TEST_F(EditStateFlowTest, AValidMazeWithoutAPathIsClearWithNoPath) {
  rescan_after_a_hand();
  flow.scan_succeeded(kMazeId, false);
  EXPECT_EQ(values(), Values(EditState::kClear, EditReason::kNoPath));
}

TEST_F(EditStateFlowTest, AnotherTargetChangesNoPathWhileItIsClear) {
  rescan_after_a_hand();
  flow.scan_succeeded(kMazeId, true);
  EXPECT_TRUE(flow.target_changed(false).is_publish_due);
  EXPECT_EQ(values(), Values(EditState::kClear, EditReason::kNoPath));
  EXPECT_TRUE(flow.target_changed(true).is_publish_due);
  EXPECT_EQ(values(), Values(EditState::kClear, std::nullopt));
}

TEST_F(EditStateFlowTest, AnotherTargetDoesNotEndAnEdit) {
  flow.update(kHand);
  EXPECT_FALSE(flow.target_changed(true).is_publish_due);
  EXPECT_EQ(values(), Values(EditState::kHandPresent, EditReason::kHand));
}

TEST_F(EditStateFlowTest, AFailedScanIsNotClearAndShowsItsReason) {
  for (const EditReason reason : {EditReason::kScanInvalid, EditReason::kScanDiffers, EditReason::kExitHidden,
                                  EditReason::kPlateNotLevel, EditReason::kMarkersHidden}) {
    EditStateFlow fresh([this] { return now_s; });
    fresh.update(kHand);
    fresh.update(kClearDue);
    fresh.scan_failed(reason);
    EXPECT_EQ(Values(fresh.state(), fresh.reason()), Values(EditState::kOccluded, reason));
    EXPECT_FALSE(fresh.maze_id());
  }
}

TEST_F(EditStateFlowTest, AFailedScanWithoutAReasonShowsScanInvalid) {
  rescan_after_a_hand();
  flow.scan_failed(std::nullopt);
  EXPECT_EQ(values(), Values(EditState::kOccluded, EditReason::kScanInvalid));
}

TEST_F(EditStateFlowTest, AfterAFailedScanThereIsNoAutomaticRetry) {
  rescan_after_a_hand();
  flow.scan_failed(EditReason::kScanInvalid);
  EXPECT_FALSE(flow.update(kClearDue).start_scan);
  EXPECT_FALSE(flow.update(kClearSettling).start_scan);
  EXPECT_EQ(values(), Values(EditState::kOccluded, EditReason::kScanInvalid));
}

TEST_F(EditStateFlowTest, ANewHandAfterAFailedScanOpensANewEdit) {
  rescan_after_a_hand();
  flow.scan_failed(EditReason::kScanInvalid);
  flow.update(kHand);
  EXPECT_EQ(values(), Values(EditState::kHandPresent, EditReason::kHand));
  EXPECT_TRUE(flow.update(kClearDue).start_scan);
}

TEST_F(EditStateFlowTest, AHandDuringARescanCancelsItAndItsLateEndIsIgnored) {
  rescan_after_a_hand();
  EXPECT_TRUE(flow.update(kHand).cancel_scan);
  EXPECT_EQ(values(), Values(EditState::kHandPresent, EditReason::kHand));
  flow.scan_succeeded(kMazeId, true);
  EXPECT_EQ(values(), Values(EditState::kHandPresent, EditReason::kHand));
  EXPECT_FALSE(flow.maze_id());
}

TEST_F(EditStateFlowTest, AnOcclusionLeavesClearAndTheLastValidMazeStaysKnown) {
  rescan_after_a_hand();
  flow.scan_succeeded(kMazeId, true);
  flow.update(kOccluded);
  EXPECT_EQ(values(), Values(EditState::kOccluded, EditReason::kMarkersHidden));
  EXPECT_EQ(flow.maze_id(), kMazeId);
}

TEST_F(EditStateFlowTest, ClearStaysClearWhileNothingHappens) {
  rescan_after_a_hand();
  flow.scan_succeeded(kMazeId, true);
  for (int i = 0; i < 5; ++i) {
    flow.update(kClearSettling);
  }
  EXPECT_EQ(values(), Values(EditState::kClear, std::nullopt));
}

TEST_F(EditStateFlowTest, ReadMazeScansAtOnceAndAHandDoesNotCancelIt) {
  flow.update(kHand);
  EXPECT_TRUE(flow.begin_manual_scan().start_scan);
  EXPECT_EQ(values(), Values(EditState::kRescanning, std::nullopt));
  EXPECT_FALSE(flow.update(kHand).cancel_scan);
  EXPECT_EQ(flow.state(), EditState::kRescanning);
  flow.scan_succeeded(kMazeId, true);
  EXPECT_EQ(values(), Values(EditState::kClear, std::nullopt));
}

TEST_F(EditStateFlowTest, ReadMazeAfterAFailedScanCanSucceed) {
  rescan_after_a_hand();
  flow.scan_failed(EditReason::kScanDiffers);
  flow.begin_manual_scan();
  flow.scan_succeeded(kMazeId, true);
  EXPECT_EQ(values(), Values(EditState::kClear, std::nullopt));
}

TEST_F(EditStateFlowTest, PublishOnTheFirstCheckOnEveryChangeAndEverySecond) {
  EXPECT_TRUE(flow.update(kClearSettling).is_publish_due);
  EXPECT_FALSE(flow.update(kClearSettling).is_publish_due);
  EXPECT_TRUE(flow.update(kHand).is_publish_due);
  EXPECT_FALSE(flow.update(kHand).is_publish_due);
  now_s += 0.99;  // IF-04: on change + 1 Hz
  EXPECT_FALSE(flow.tick().is_publish_due);
  now_s += 0.02;
  EXPECT_TRUE(flow.tick().is_publish_due);
  EXPECT_FALSE(flow.tick().is_publish_due);
}

TEST_F(EditStateFlowTest, ANewMazeAfterARescanIsPublishedWithItsId) {
  rescan_after_a_hand();
  flow.scan_succeeded(kMazeId, true);
  flow.update(kHand);
  flow.update(kClearDue);
  EXPECT_TRUE(flow.scan_succeeded("scan-other", true).is_publish_due);
  EXPECT_EQ(flow.maze_id(), "scan-other");
}

// ---- routes stop (C.8, #221)

TEST_F(EditStateFlowTest, AHandAfterAValidScanStopsTheRoutesOnce) {
  rescan_after_a_hand();
  flow.scan_succeeded(kMazeId, true);
  EXPECT_TRUE(flow.update(kHand).stop_routes);
  EXPECT_FALSE(flow.update(kHand).stop_routes);  // the edit is open: the routes are stopped already
  EXPECT_FALSE(flow.update(kOccluded).stop_routes);
  EXPECT_FALSE(flow.update(kClearSettling).stop_routes);
}

TEST_F(EditStateFlowTest, AnOcclusionAfterAValidScanStopsTheRoutes) {
  rescan_after_a_hand();
  flow.scan_succeeded(kMazeId, true);
  EXPECT_TRUE(flow.update(kOccluded).stop_routes);
}

TEST_F(EditStateFlowTest, AHandDuringAnAutomaticScanCancelsItAndStopsTheRoutes) {
  rescan_after_a_hand();
  const EditStateStep step = flow.update(kHand);
  EXPECT_TRUE(step.cancel_scan && step.stop_routes);
}

TEST_F(EditStateFlowTest, AHandDuringReadMazeDoesNotStopTheRoutes) {
  flow.begin_manual_scan();
  EXPECT_FALSE(flow.update(kHand).stop_routes);
}

TEST_F(EditStateFlowTest, AHandAfterAFailedScanOpensAnEditThatStopsTheRoutes) {
  rescan_after_a_hand();
  flow.scan_failed(EditReason::kScanDiffers);
  EXPECT_TRUE(flow.update(kHand).stop_routes);
}

TEST_F(EditStateFlowTest, NoOtherStepStopsTheRoutes) {
  EXPECT_FALSE(flow.update(kHand).stop_routes);  // at start-up an edit is open already: there is no route yet
  EXPECT_FALSE(flow.update(kClearSettling).stop_routes);
  EXPECT_FALSE(flow.update(kClearDue).stop_routes);
  EXPECT_FALSE(flow.scan_succeeded(kMazeId, true).stop_routes);
  EXPECT_FALSE(flow.update(kClearSettling).stop_routes);
  EXPECT_FALSE(flow.begin_manual_scan().stop_routes);
  EXPECT_FALSE(flow.tick().stop_routes);
}

// ---- the real detector and flow, wired the way EditMonitor does it

class DetectorWithFlowTest : public ::testing::Test {
 protected:
  void check(const cv::Mat& frame, int times = 1) {
    for (int i = 0; i < times; ++i) {
      const EditStateStep step = flow.update(detector.update(frame, kMarkerCount));
      if (step.start_scan) {
        ++scans_started;
        detector.mark_scanned();
      }
    }
  }

  void wait_for_the_clear_time() { now_s += settings.edit_clear_time_s * 2; }

  EditSettings settings = test_frames::default_settings();
  double now_s = kStartTimeS;
  EditDetector detector{settings, test_frames::kPlateSizeMm, [this] { return now_s; }};
  EditStateFlow flow{[this] { return now_s; }};
  int scans_started = 0;
};

TEST_F(DetectorWithFlowTest, AHandDuringAnAutomaticScanStillGetsItsRescan) {
  // The late end of a cancelled scan must not clear the edit of the second hand (review of #178).
  check(test_frames::maze_frame(), 5);
  check(test_frames::with_hand(test_frames::maze_frame()), 3);
  check(test_frames::maze_frame(), 3);
  wait_for_the_clear_time();
  check(test_frames::maze_frame());
  EXPECT_EQ(scans_started, 1);
  EXPECT_EQ(flow.state(), EditState::kRescanning);
  check(test_frames::with_hand(test_frames::maze_frame()), 3);  // the hand comes back: the scan is cancelled
  EXPECT_EQ(flow.state(), EditState::kHandPresent);
  flow.scan_succeeded(kMazeId, true);  // the late end of the cancelled scan
  check(test_frames::maze_frame(), 3);
  wait_for_the_clear_time();
  check(test_frames::maze_frame());
  EXPECT_EQ(scans_started, 2);
  EXPECT_EQ(flow.state(), EditState::kRescanning);
  flow.scan_succeeded(kMazeId, true);
  EXPECT_EQ(flow.state(), EditState::kClear);
}

TEST_F(DetectorWithFlowTest, AfterAFailedScanTheDetectorDoesNotAskAgainUntilTheNextEdit) {
  check(test_frames::maze_frame(), 5);
  wait_for_the_clear_time();
  check(test_frames::maze_frame());
  flow.scan_failed(EditReason::kScanInvalid);
  wait_for_the_clear_time();
  check(test_frames::maze_frame(), 5);
  EXPECT_EQ(scans_started, 1);
  EXPECT_EQ(flow.reason(), EditReason::kScanInvalid);
}

}  // namespace
}  // namespace ondos::vision
