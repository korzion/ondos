// Comparison test of the C-T1 generators (#307, CONTRIBUTING, C++ port).
//
// make_sheet.py and simulate_clips.py ran on fixed inputs and saved what they drew and computed in
// golden/c_t1/python_c_t1_golden.json and its PNG files (see the README next to it); the printed sheet itself is
// vision/fixtures/C-T1/sheet_a4.png, which make_sheet.py wrote. The C++ generators get the same inputs and must give
// the same.
#include <gtest/gtest.h>

#include <fstream>
#include <iterator>
#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#include "c_t1_sheet.h"
#include "c_t1_simulation.h"
#include "input_fields.h"
#include "ondos/json.h"

namespace ondos::vision::tests {
namespace {

// Both sides draw with the same OpenCV functions on the same numbers. numpy and OpenCV multiply the 3 x 3 matrices
// with their own summation order, so the numbers may differ in the last bits, and an anti-aliased edge may then end
// one level apart: images allow 1 level in at most 0.1 % of the values.
constexpr double kNumberTolerance = 1e-9;
constexpr int kMaxLevelDifference = 1;
constexpr double kMaxDifferentShare = 0.001;

std::string golden_path(const std::string& name) { return std::string(ONDOS_VISION_GOLDEN_DIR) + "/c_t1/" + name; }

const Json& golden() {
  static const Json data = [] {
    std::ifstream input(golden_path("python_c_t1_golden.json"));
    return Json::parse(input);
  }();
  return data;
}

const Sheet& fixture_sheet() {
  static const Sheet sheet = load_sheet(ONDOS_C_T1_SHEET_FILE);
  return sheet;
}

void expect_same_image(const cv::Mat& actual, const std::string& file) {
  const cv::Mat expected = cv::imread(file, cv::IMREAD_UNCHANGED);
  ASSERT_FALSE(expected.empty()) << file;
  ASSERT_EQ(actual.size(), expected.size()) << file;
  ASSERT_EQ(actual.type(), expected.type()) << file;
  cv::Mat difference;
  cv::absdiff(actual, expected, difference);
  const cv::Mat values = difference.reshape(1);
  double largest = 0.0;
  cv::minMaxLoc(values, nullptr, &largest);
  EXPECT_LE(largest, kMaxLevelDifference) << file;
  EXPECT_LE(static_cast<double>(cv::countNonZero(values)) / static_cast<double>(values.total()), kMaxDifferentShare)
      << file;
}

std::vector<unsigned char> bytes_of(const Json& list) { return list.get<std::vector<unsigned char>>(); }

TEST(CT1GeneratorsComparison, ThePrintedSheetIsTheOneOfTheFixture) {
  const auto png_file = std::string(ONDOS_C_T1_SHEET_PNG);
  expect_same_image(sheet_image(fixture_sheet(), kSheetDefaultDpi / kMmPerInch), png_file);
  // The pHYs chunk that make_sheet.py put after IHDR (300 dpi) is the one C++ writes.
  std::ifstream input(png_file, std::ios::binary);
  const std::vector<unsigned char> fixture((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
  constexpr std::size_t kChunkStart = 33;
  constexpr std::size_t kChunkBytes = 21;
  const std::vector<unsigned char> written = with_resolution(bytes_of(golden().at("tiny_png")), kSheetDefaultDpi);
  ASSERT_GE(fixture.size(), kChunkStart + kChunkBytes);
  EXPECT_EQ(std::vector<unsigned char>(written.begin() + kChunkStart, written.begin() + kChunkStart + kChunkBytes),
            std::vector<unsigned char>(fixture.begin() + kChunkStart, fixture.begin() + kChunkStart + kChunkBytes));
}

TEST(CT1GeneratorsComparison, SameSheetsAsPython) {
  const Sheet edited = load_sheet(golden_path("edited_sheet.json"));
  for (const auto& expected : golden().at("sheets")) {
    const Sheet& sheet = expected.at("sheet") == "fixture" ? fixture_sheet() : edited;
    const double px_per_mm = expected.at("px_per_mm");
    const std::string name = expected.at("name");
    expect_same_image(sheet_image(sheet, px_per_mm), golden_path(name + ".png"));
    const std::vector<std::pair<double, double>> points{{0.0, 0.0}, {-37.5, 12.25}, {80.0, -120.0}};
    for (std::size_t i = 0; i < points.size(); ++i) {
      const cv::Point2d pixel = sheet_board_to_pixel(sheet, px_per_mm, points[i].first, points[i].second);
      EXPECT_DOUBLE_EQ(pixel.x, expected.at("board_to_pixel")[i][0].get<double>()) << name;
      EXPECT_DOUBLE_EQ(pixel.y, expected.at("board_to_pixel")[i][1].get<double>()) << name;
    }
  }
}

TEST(CT1GeneratorsComparison, SamePhysChunkAsPython) {
  for (const auto& expected : golden().at("phys")) {
    EXPECT_EQ(with_resolution(bytes_of(golden().at("tiny_png")), expected.at("dpi")), bytes_of(expected.at("png")))
        << expected.at("dpi");
  }
}

TEST(CT1GeneratorsComparison, SameSimulationAsPython) {
  const auto colour = ball_colour_bgr();
  EXPECT_EQ(cv::Vec3i(colour[0], colour[1], colour[2]),
            cv::Vec3i(golden().at("ball_colour_bgr")[0], golden().at("ball_colour_bgr")[1],
                      golden().at("ball_colour_bgr")[2]));
  for (const auto& expected : golden().at("simulations")) {
    const std::string name = expected.at("name");
    Json fields = expected.at("simulation");
    fields["noise_sigma"] = 0.0;  // the noise differs from Python's on purpose
    const Simulation simulation = check_simulation(fields);
    const cv::Matx33d rotation = tilt_matrix(simulation.tilt_x_deg, simulation.tilt_y_deg);
    for (int row = 0; row < 3; ++row) {
      for (int column = 0; column < 3; ++column) {
        EXPECT_NEAR(rotation(row, column), expected.at("tilt_matrix")[row][column].get<double>(), kNumberTolerance)
            << name;
      }
    }
    EXPECT_NEAR(focal_length_px(simulation), expected.at("focal_length_px").get<double>(), kNumberTolerance) << name;
    const std::vector<cv::Vec3d> points{{0.0, 0.0, 0.0}, {-50.0, 50.0, 6.35}, {105.0, -148.5, 0.0}};
    for (std::size_t i = 0; i < points.size(); ++i) {
      const Projection projection = project_point(simulation, rotation, points[i]);
      EXPECT_NEAR(projection.column, expected.at("projections")[i][0].get<double>(), kNumberTolerance) << name;
      EXPECT_NEAR(projection.row, expected.at("projections")[i][1].get<double>(), kNumberTolerance) << name;
      EXPECT_NEAR(projection.depth_mm, expected.at("projections")[i][2].get<double>(), kNumberTolerance) << name;
    }
    const std::vector<Placement> plan = placements(fixture_sheet(), simulation);
    ASSERT_EQ(plan.size(), expected.at("placements").size()) << name;
    for (std::size_t i = 0; i < plan.size(); ++i) {
      EXPECT_EQ(plan[i].position, expected.at("placements")[i].at("position").get<std::string>()) << name;
      EXPECT_EQ(plan[i].first_frame, expected.at("placements")[i].at("first_frame").get<int>()) << name;
      EXPECT_EQ(plan[i].last_frame, expected.at("placements")[i].at("last_frame").get<int>()) << name;
    }
    expect_same_image(background_frame(fixture_sheet(), simulation, rotation),
                      golden_path(expected.at("background").get<std::string>() + ".png"));
    // The whole clip, drawn into a sink, with the frames of the golden set that show the ball.
    const double ball_diameter_mm = expected.at("ball_diameter_mm");
    int frame_count = 0;
    simulate_clip(fixture_sheet(), fields, ball_diameter_mm, [&](const cv::Mat& frame, double t_s) {
      EXPECT_DOUBLE_EQ(t_s, frame_count / simulation.fps_hz) << name;
      const std::string index = std::to_string(frame_count);
      if (expected.at("ball_frames").contains(index)) {
        expect_same_image(frame, golden_path(expected.at("ball_frames").at(index).get<std::string>() + ".png"));
      }
      ++frame_count;
    });
    EXPECT_EQ(frame_count, plan.back().last_frame + 1) << name;
  }
}

TEST(CT1GeneratorsComparison, SameInputErrorsAsPython) {
  for (const auto& expected : golden().at("simulation_errors")) {
    const Json& error = expected.at("error");
    if (error.is_null()) {
      EXPECT_NO_THROW(check_simulation(expected.at("simulation")));
      continue;
    }
    try {
      check_simulation(expected.at("simulation"));
      ADD_FAILURE() << "no error for " << expected.at("simulation");
    } catch (const MissingFieldError& caught) {
      EXPECT_EQ(error.at("type"), "KeyError");
      EXPECT_EQ(std::string(caught.what()), error.at("text").get<std::string>());  // the repr of the message
    } catch (const std::invalid_argument& caught) {
      EXPECT_EQ(error.at("type"), "ValueError");
      EXPECT_EQ(std::string(caught.what()), error.at("text").get<std::string>());
    }
  }
  for (const auto& expected : golden().at("sheet_errors")) {
    const std::string path = golden_path(expected.at("file").get<std::string>());
    try {
      (void)load_sheet(path);
      ADD_FAILURE() << "no error for " << path;
    } catch (const std::invalid_argument& caught) {
      std::string text = caught.what();
      text.replace(text.find(path), path.size(), "<PATH>");
      EXPECT_EQ(text, expected.at("error").get<std::string>());
    }
  }
}

}  // namespace
}  // namespace ondos::vision::tests
