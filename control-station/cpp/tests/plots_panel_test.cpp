// PlotsPanel on the fake bus: the rate of E-R1, its subscriptions, and that all charts are drawn at once. What the
// charts show is in plots_panel_comparison_test.cpp.
#include "app/plots_panel.h"

#include <gtest/gtest.h>
#include <implot.h>
#include <implot_internal.h>  // the place of a legend in its plot

#include <algorithm>
#include <chrono>
#include <map>
#include <string>
#include <vector>

#include "app/theme.h"
#include "cs_app_test_support.h"
#include "headless_imgui.h"

namespace ondos::control_station {
namespace {

using std::chrono::milliseconds;

constexpr milliseconds kFramePeriod{16};  // as the app draws
constexpr int kDefaultPlotCount = 6;
constexpr ImVec2 kSmallestPanel{520.0F, 400.0F};  // about the Plots panel of the smallest window, 1024x700

class PlotsPanelTest : public CsAppTest {
 protected:
  void draw(ImVec2 window_size = {760.0F, 460.0F}) {
    imgui_.draw_frame([this, window_size] {
      ImGui::SetNextWindowSize(window_size);
      ImGui::Begin("Plots");
      panel_.draw();
      scroll_max_y_ = ImGui::GetScrollMaxY();
      ImGui::End();
    });
  }

  void publish_ball(Bus& bus) {
    msg::VisionBall ball;
    ball.is_visible = true;
    ball.x_mm = 1.0;
    ball.y_mm = 2.0;
    ball.vx_mm_s = 3.0;
    ball.vy_mm_s = 4.0;
    ball.meas_x_mm = 1.0;
    ball.meas_y_mm = 2.0;
    bus.publish(ball);
  }

  void publish_every_plotted_topic() {
    publish_ball(vision_);
    bridge_.publish(msg::PlatformState());
    bridge_.publish(msg::GloveState());
    auto_controller_.publish(msg::ControlTargetTilt());
    vision_.publish(msg::VisionStatus());
    run_for(loop_, kSettle);
  }

  const Plot& plot(const std::string& title) const {
    const std::vector<const Plot*> plots = panel_.plots();
    const auto found =
        std::find_if(plots.begin(), plots.end(), [&title](const Plot* p) { return p->title() == title; });
    if (found == plots.end()) {
      throw std::out_of_range("no chart " + title);
    }
    return **found;
  }

  HeadlessImGui imgui_;
  float scroll_max_y_ = 0.0F;  // of the last frame
  TemporaryFile log_file_{"draw_log.jsonl"};
  PlotsPanel panel_{app_bus_, DrawLog(TestLog(log_file_.path()))};
  Bus auto_controller_{loop_, "auto_controller"};
};

TEST_F(PlotsPanelTest, RedrawsTheChartsAt20HzWhileFramesComeFaster) {  // E-R1, plot_rate_hz
  constexpr int kFrames = 625;  // 10 s
  for (int frame = 0; frame < kFrames; ++frame) {
    publish_ball(vision_);
    run_for(loop_, kFramePeriod);
    draw();
  }
  std::map<std::string, int> draws;
  for (const Json& line : log_file_.json_lines()) {
    ++draws[line.at("plot")];
  }
  EXPECT_NEAR(draws["vision/ball (mm)"], 200, 2);
  EXPECT_NEAR(draws["vision/ball (mm/s)"], 200, 2);
  EXPECT_EQ(draws.size(), 2U);  // the charts without data are not redrawn
}

TEST_F(PlotsPanelTest, AllChartsAreDrawnInThePanelOfTheDefaultLayout) {
  auto_controller_.connect();
  run_for(loop_, kSettle);
  publish_every_plotted_topic();
  draw();
  EXPECT_EQ(scroll_max_y_, 0.0F);
  EXPECT_EQ(log_file_.json_lines().size(), static_cast<std::size_t>(kDefaultPlotCount));
}

TEST_F(PlotsPanelTest, ASmallPanelKeepsTheChartsReadableAndScrolls) {
  draw({300.0F, 200.0F});
  draw({300.0F, 200.0F});
  EXPECT_GT(scroll_max_y_, 0.0F);
}

// Review of #448: the newest values in the legends were cut off in a small window.
TEST_F(PlotsPanelTest, ALowPanelShowsTheWholeLegends) {
  theme::apply_style(1.0F);  // the app's padding and text sizes
  auto_controller_.connect();
  run_for(loop_, kSettle);
  publish_every_plotted_topic();
  draw(kSmallestPanel);
  draw(kSmallestPanel);  // the legends know their size after the first frame
  ImPool<ImPlotPlot>& plots = ImPlot::GetCurrentContext()->Plots;
  ASSERT_EQ(plots.GetBufSize(), kDefaultPlotCount);
  for (int i = 0; i < plots.GetBufSize(); ++i) {
    const ImPlotPlot& plot = *plots.GetByIndex(i);
    EXPECT_LE(plot.Items.Legend.Rect.Max.y, plot.PlotRect.Max.y) << "chart " << i;
  }
}

TEST_F(PlotsPanelTest, PlotsTheReplay) {
  publish_ball(replay_);
  run_for(loop_, kSettle);
  draw();
  EXPECT_EQ(plot("vision/ball (mm)").shown().times_s.size(), 1U);
}

TEST_F(PlotsPanelTest, ARetainedMessageIsPlottedOnceAfterAReconnect) {
  vision_.publish(msg::VisionStatus());
  run_for(loop_, kSettle);
  fakes::set_broker_up(false);
  run_for(loop_, kSettle);
  fakes::set_broker_up(true);  // the broker hands out the same vision/status again
  run_for(loop_, kSettle);
  draw();
  EXPECT_EQ(plot("vision/status (Hz)").shown().times_s.size(), 1U);
}

TEST_F(PlotsPanelTest, AChartAddedAgainStartsEmptyAndGetsMessagesAgain) {
  publish_ball(vision_);
  run_for(loop_, kSettle);
  for (const char* field : {"x_mm", "y_mm", "vx_mm_s", "vy_mm_s"}) {
    panel_.remove_field("vision/ball", field);
  }
  EXPECT_EQ(panel_.plots().size(), 4U);
  publish_ball(vision_);  // nobody listens
  run_for(loop_, kSettle);

  panel_.add_field("vision/ball", "x_mm");
  publish_ball(vision_);
  run_for(loop_, kSettle);
  draw();
  EXPECT_EQ(plot("vision/ball (mm)").shown().times_s.size(), 1U);
}

TEST_F(PlotsPanelTest, ClearEmptiesEveryChartAndNewMessagesAreDrawnAlone) {
  publish_every_plotted_topic();
  draw();
  ASSERT_EQ(plot("vision/ball (mm)").shown().times_s.size(), 1U);
  panel_.clear();
  run_for(loop_, milliseconds(100));
  draw();
  for (const Plot* chart : panel_.plots()) {
    EXPECT_TRUE(chart->shown().times_s.empty()) << chart->title();
    EXPECT_TRUE(chart->has_fields()) << chart->title();
  }
  publish_ball(vision_);
  run_for(loop_, milliseconds(100));
  draw();
  EXPECT_EQ(plot("vision/ball (mm)").shown().times_s.size(), 1U);
}

TEST_F(PlotsPanelTest, AFieldAddedTwiceIsOneLine) {
  panel_.add_field("vision/ball", "x_mm");
  publish_ball(vision_);
  run_for(loop_, kSettle);
  draw();
  EXPECT_EQ(plot("vision/ball (mm)").shown().series.size(), 2U);
  EXPECT_EQ(plot("vision/ball (mm)").shown().times_s.size(), 1U);
}

TEST_F(PlotsPanelTest, RemovingAnUnknownFieldChangesNothing) {
  panel_.remove_field("vision/ball", "z_mm");
  panel_.remove_field("vision/maze", "cell_size_mm");
  EXPECT_EQ(panel_.plots().size(), static_cast<std::size_t>(kDefaultPlotCount));
}

}  // namespace
}  // namespace ondos::control_station
