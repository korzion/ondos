// Panels open and close (E.5 "every panel can be shown or hidden"): the hooks run once per change, a panel closed by
// default runs none at start, and Reset layout opens the default panels again. CameraPanel subscribes to
// vision/image only while it is open (PORTING.md section 9).
#include "app/closable_panel.h"

#include <gtest/gtest.h>

#include <vector>

#include "app/camera_panel.h"
#include "cs_app_test_support.h"

namespace ondos::control_station {
namespace {

struct HookCount {
  int opened = 0;
  int closed = 0;
};

ClosablePanel counted_panel(HookCount& count, bool is_open_by_default) {
  ClosablePanel panel;
  panel.title = "Panel";
  panel.is_open_by_default = is_open_by_default;
  panel.on_open = [&count] { ++count.opened; };
  panel.on_close = [&count] { ++count.closed; };
  return panel;
}

TEST(ClosablePanel, HooksRunOncePerChange) {
  HookCount count;
  std::vector<ClosablePanel> panels{counted_panel(count, true)};
  open_default_panels(panels);
  report_open_changes(panels);
  report_open_changes(panels);
  EXPECT_EQ(count.opened, 1);

  panels[0].is_open = false;  // the window's close button
  report_open_changes(panels);
  report_open_changes(panels);
  EXPECT_EQ(count.closed, 1);
}

TEST(ClosablePanel, APanelClosedByDefaultRunsNoHookAtStart) {
  HookCount count;
  std::vector<ClosablePanel> panels{counted_panel(count, false)};
  open_default_panels(panels);
  report_open_changes(panels);
  EXPECT_EQ(count.opened, 0);
  EXPECT_EQ(count.closed, 0);
}

TEST(ClosablePanel, ResetLayoutOpensAndClosesThePanelsAsAtStart) {
  HookCount open_count;
  HookCount closed_count;
  std::vector<ClosablePanel> panels{counted_panel(open_count, true), counted_panel(closed_count, false)};
  open_default_panels(panels);
  report_open_changes(panels);
  panels[0].is_open = false;  // View menu
  panels[1].is_open = true;
  report_open_changes(panels);

  open_default_panels(panels);
  report_open_changes(panels);
  EXPECT_EQ(open_count.opened, 2);
  EXPECT_EQ(closed_count.closed, 1);
  EXPECT_TRUE(panels[0].is_open);
  EXPECT_FALSE(panels[1].is_open);
}

TEST(ClosablePanel, PanelsWithoutHooksAreFine) {
  std::vector<ClosablePanel> panels(1);
  panels[0].is_open = true;
  report_open_changes(panels);
  EXPECT_TRUE(panels[0].was_open);
}

class CameraPanelTest : public CsAppTest {
 protected:
  void publish_image() {
    vision_.publish_jpeg(topics::kVisionImage, std::vector<std::uint8_t>(kImageBytes, 0));
    run_for(loop_, kSettle);
  }

  static constexpr std::size_t kImageBytes = 100;
  CameraPanel camera_{app_bus_};
};

TEST_F(CameraPanelTest, ReceivesImagesOnlyWhileOpen) {
  EXPECT_FALSE(camera_.is_subscribed());
  camera_.on_open();
  EXPECT_TRUE(camera_.is_subscribed());
  camera_.on_close();
  EXPECT_FALSE(camera_.is_subscribed());
  camera_.on_close();  // closing twice does nothing
  EXPECT_FALSE(camera_.is_subscribed());
}

TEST_F(CameraPanelTest, OnlyAnOpenPanelReceivesImages) {
  camera_.on_open();
  publish_image();
  camera_.on_close();
  publish_image();  // not received: the subscription is gone
  EXPECT_EQ(camera_.image_count(), 1U);
}

}  // namespace
}  // namespace ondos::control_station
