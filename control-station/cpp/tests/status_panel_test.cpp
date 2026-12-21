// StatusPanel on the fake broker: the texts of the TypeScript panel, missing lines, replayed messages marked, and the
// icon of every line (#327).
#include "app/status_panel.h"

#include <gtest/gtest.h>

#include "cs_app_test_support.h"

namespace ondos::control_station {
namespace {

class StatusPanelTest : public CsAppTest {
 protected:
  void publish_edit_state(const msg::VisionEditState& edit) {
    vision_.publish(edit);
    run_for(loop_, kSettle);
  }

  StatusPanel panel_{app_bus_};
};

TEST_F(StatusPanelTest, EveryLineStartsMissingAndAiIsHidden) {
  EXPECT_EQ(panel_.line(topics::kVisionStatus), "Vision: no status");
  EXPECT_EQ(panel_.line(topics::kGloveState), "Glove: not connected");
  EXPECT_EQ(panel_.line(topics::kVisionEditState), "Maze: not clear");
  EXPECT_EQ(panel_.line(topics::kAiStatus), "");
  EXPECT_TRUE(panel_.is_missing(topics::kVisionStatus));
  EXPECT_EQ(panel_.level(topics::kVisionStatus), StatusLevel::kFault);
}

TEST_F(StatusPanelTest, VisionStatusIsShownAndEndsTheMissingState) {
  msg::VisionStatus status;
  status.is_camera_ok = true;
  status.is_calibrated = false;
  status.markers_found = 3;
  status.fps_hz = 29.6;
  vision_.publish(status);
  run_for(loop_, kSettle);
  EXPECT_EQ(panel_.line(topics::kVisionStatus), "Vision: camera OK, not calibrated, markers 3/4, 30 fps");
  EXPECT_FALSE(panel_.is_missing(topics::kVisionStatus));
  EXPECT_EQ(panel_.level(topics::kVisionStatus), StatusLevel::kWarning);

  status.is_calibrated = true;
  status.markers_found = 4;
  vision_.publish(status);
  run_for(loop_, kSettle);
  EXPECT_EQ(panel_.level(topics::kVisionStatus), StatusLevel::kOk);

  status.is_camera_ok = false;
  vision_.publish(status);
  run_for(loop_, kSettle);
  EXPECT_EQ(panel_.level(topics::kVisionStatus), StatusLevel::kFault);

  panel_.set_missing(topics::kVisionStatus);  // TopicHealthMonitor (#330)
  EXPECT_EQ(panel_.line(topics::kVisionStatus), "Vision: no status");
}

TEST_F(StatusPanelTest, GloveDetailsOnlyWhileConnected) {
  msg::GloveState glove;
  glove.is_connected = true;
  glove.is_calibrated = true;
  glove.battery_pct = 80;
  bridge_.publish(glove);
  run_for(loop_, kSettle);
  EXPECT_EQ(panel_.line(topics::kGloveState), "Glove: connected, calibrated, battery 80%");
  EXPECT_EQ(panel_.level(topics::kGloveState), StatusLevel::kOk);

  glove.is_calibrated = false;
  bridge_.publish(glove);
  run_for(loop_, kSettle);
  EXPECT_EQ(panel_.level(topics::kGloveState), StatusLevel::kWarning);

  glove.is_connected = false;
  bridge_.publish(glove);
  run_for(loop_, kSettle);
  EXPECT_EQ(panel_.level(topics::kGloveState), StatusLevel::kFault);
}

TEST_F(StatusPanelTest, EditStateTexts) {
  msg::VisionEditState edit;
  edit.state = msg::EditState::kClear;
  publish_edit_state(edit);
  EXPECT_EQ(panel_.line(topics::kVisionEditState), "Maze OK");
  EXPECT_EQ(panel_.level(topics::kVisionEditState), StatusLevel::kOk);

  edit.reason = msg::EditReason::kNoPath;
  publish_edit_state(edit);
  EXPECT_EQ(panel_.line(topics::kVisionEditState), "No path to the exit");
  EXPECT_EQ(panel_.level(topics::kVisionEditState), StatusLevel::kFault);

  edit.state = msg::EditState::kHandPresent;
  edit.reason = msg::EditReason::kHand;
  publish_edit_state(edit);
  EXPECT_EQ(panel_.line(topics::kVisionEditState), "Maze: hand");
  EXPECT_EQ(panel_.level(topics::kVisionEditState), StatusLevel::kWarning);
}

TEST_F(StatusPanelTest, AiStatusWithItsPolicy) {
  Bus auto_controller(loop_, "auto_controller");
  auto_controller.connect();
  msg::AiStatusMessage ai;
  ai.active_controller = msg::ActiveController::kAi;
  ai.status = msg::AiStatus::kActive;
  ai.policy = msg::Policy::kRl;
  auto_controller.publish(ai);
  run_for(loop_, kSettle);
  EXPECT_EQ(panel_.line(topics::kAiStatus), "AI: ai controller, active (rl)");
  EXPECT_EQ(panel_.level(topics::kAiStatus), StatusLevel::kOk);

  ai.status = msg::AiStatus::kBallLost;
  auto_controller.publish(ai);
  run_for(loop_, kSettle);
  EXPECT_EQ(panel_.level(topics::kAiStatus), StatusLevel::kWarning);

  ai.status = msg::AiStatus::kFault;
  auto_controller.publish(ai);
  run_for(loop_, kSettle);
  EXPECT_EQ(panel_.level(topics::kAiStatus), StatusLevel::kFault);

  panel_.set_missing(topics::kAiStatus);
  EXPECT_EQ(panel_.line(topics::kAiStatus), "");
}

TEST_F(StatusPanelTest, ReplayedMessagesAreMarked) {
  msg::GloveState glove;
  replay_.publish(glove);
  run_for(loop_, kSettle);
  EXPECT_EQ(panel_.line(topics::kGloveState), "Glove: not connected (replay)");
}

TEST_F(StatusPanelTest, OtherTopicsAreIgnored) {
  panel_.on_status(topics::kGameState, Json::object());
  panel_.set_missing(topics::kGameState);
  EXPECT_EQ(panel_.line(topics::kGameState), "");
}

}  // namespace
}  // namespace ondos::control_station
