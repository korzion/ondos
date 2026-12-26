// Plot: its data, when it renews its picture, and the draw log of E-T1.
#include "app/plot.h"

#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <vector>

#include "cs_app_test_support.h"
#include "headless_imgui.h"

namespace ondos::control_station {
namespace {

constexpr double kWindowS = 30.0;
constexpr double kStartS = 1000.0;
constexpr ImVec2 kPlotSize{400.0F, 200.0F};
constexpr char kTitle[] = "vision/ball (mm)";

class PlotTest : public ::testing::Test {
 protected:
  void draw(float scroll_y = 0.0F) {
    imgui_.draw_frame([this, scroll_y] {
      ImGui::SetNextWindowSize({600.0F, 400.0F});
      ImGui::SetNextWindowContentSize({500.0F, 2000.0F});
      ImGui::SetNextWindowScroll({0.0F, scroll_y});
      ImGui::Begin("Plots");
      ImGui::Button("first");  // ImGui never clips the first item: the keyboard starts there
      plot_.draw(kPlotSize);
      ImGui::End();
    });
  }

  HeadlessImGui imgui_;
  TemporaryFile log_file_{"draw_log.jsonl"};
  DrawLog draw_log_{TestLog(log_file_.path())};
  Plot plot_{kTitle, kWindowS, draw_log_};
};

TEST_F(PlotTest, ShowsNewDataOnlyAfterARenewal) {
  plot_.add_field("x_mm");
  plot_.add_message({{"x_mm", 1.5}}, kStartS);
  EXPECT_TRUE(plot_.shown().times_s.empty());
  plot_.renew();
  EXPECT_EQ(plot_.shown().times_s, std::vector<double>{kStartS});
  EXPECT_EQ(plot_.shown().series.at(0).values, std::vector<double>{1.5});
}

TEST_F(PlotTest, KeepsTheSamplesOfTheWindowOnly) {
  plot_.add_field("x_mm");
  for (const double t_s : {0.0, 0.5, 1.0, 31.0}) {
    plot_.add_message({{"x_mm", t_s}}, kStartS + t_s);
  }
  plot_.renew();
  EXPECT_EQ(plot_.shown().times_s, (std::vector<double>{kStartS + 1.0, kStartS + 31.0}));  // exactly 30 s old stays
  EXPECT_EQ(plot_.shown().series.at(0).values, (std::vector<double>{1.0, 31.0}));
}

TEST_F(PlotTest, WhatIsNotANumberIsAGap) {
  plot_.add_field("x_mm");
  plot_.add_message({{"x_mm", nullptr}}, kStartS);
  plot_.add_message({{"x_mm", "3"}}, kStartS + 1.0);
  plot_.add_message({{"x_mm", true}}, kStartS + 2.0);
  plot_.add_message(Json::object(), kStartS + 3.0);
  plot_.add_message({{"x_mm", 4}}, kStartS + 4.0);
  plot_.renew();
  const std::vector<double> values = plot_.shown().series.at(0).values;
  ASSERT_EQ(values.size(), 5U);
  for (std::size_t i = 0; i < 4; ++i) {
    EXPECT_TRUE(std::isnan(values[i])) << i;
  }
  EXPECT_EQ(values[4], 4.0);
}

TEST_F(PlotTest, TheLegendShowsTheNewestValueOfEachLine) {
  plot_.add_field("x_mm");
  plot_.add_field("vx_mm_s");
  plot_.add_message({{"x_mm", 1.0}, {"vx_mm_s", 2.0}}, kStartS);
  plot_.add_message({{"x_mm", -12.34}, {"vx_mm_s", nullptr}}, kStartS + 1.0);
  EXPECT_EQ(plot_.legend(), (std::vector<std::string>{}));  // nothing shown before a renewal
  plot_.renew();
  EXPECT_EQ(plot_.legend(), (std::vector<std::string>{"x_mm      -12.3", "vx_mm_s       -"}));
  plot_.add_message({{"x_mm", -0.04}, {"vx_mm_s", 140.0}}, kStartS + 2.0);
  plot_.renew();
  EXPECT_EQ(plot_.legend(), (std::vector<std::string>{"x_mm        0.0", "vx_mm_s   140.0"}));
}

TEST_F(PlotTest, RemovingTheLastFieldDropsTheData) {
  plot_.add_field("x_mm");
  plot_.add_message({{"x_mm", 1.0}}, kStartS);
  plot_.remove_field("x_mm");
  EXPECT_FALSE(plot_.has_fields());
  plot_.add_field("y_mm");
  plot_.renew();
  EXPECT_TRUE(plot_.shown().times_s.empty());
}

TEST_F(PlotTest, LogsEveryRenewalOnceWithTheAxisItShows) {
  plot_.add_field("x_mm");
  draw();  // empty: nothing to log
  plot_.add_message({{"x_mm", 1.0}}, kStartS);
  plot_.add_message({{"x_mm", 2.0}}, kStartS + 10.0);
  plot_.renew();
  draw();
  draw();
  plot_.renew();  // no new data
  draw();

  const std::vector<Json> lines = log_file_.json_lines();
  ASSERT_EQ(lines.size(), 1U);
  EXPECT_EQ(lines[0].at("plot"), kTitle);
  EXPECT_NEAR(lines[0].at("x_min_s").get<double>(), kStartS + 10.0 - kWindowS, 1e-6);
  EXPECT_NEAR(lines[0].at("x_max_s").get<double>(), kStartS + 10.0, 1e-6);
  EXPECT_EQ(lines[0].at("oldest_s"), kStartS);
  EXPECT_EQ(lines[0].at("points"), 2);
  EXPECT_TRUE(lines[0].contains("t_s"));
}

TEST_F(PlotTest, AChartScrolledOutOfViewIsNotLogged) {
  plot_.add_field("x_mm");
  plot_.add_message({{"x_mm", 1.0}}, kStartS);
  draw(1000.0F);
  plot_.renew();
  draw(1000.0F);
  EXPECT_TRUE(log_file_.json_lines().empty());
  draw(0.0F);
  EXPECT_EQ(log_file_.json_lines().size(), 1U);
}

}  // namespace
}  // namespace ondos::control_station
