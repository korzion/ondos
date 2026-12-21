// Unit tests of the C-T1 generators (#307): the printed sheet and the simulated clips. Python has no unit tests for
// them (run_test.py uses them); these check the drawings against the numbers they are drawn from.
#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/objdetect/aruco_detector.hpp>
#include <utility>
#include <string>
#include <vector>

#include "c_t1_sheet.h"
#include "c_t1_simulation.h"
#include "input_fields.h"
#include "ondos/json.h"
#include "ondos/vision/aruco_dictionary.h"

namespace ondos::vision::tests {
namespace {

constexpr double kPxPerMm = kSheetDefaultDpi / kMmPerInch;
constexpr double kCornerTolerancePx = 1.0;  // ArucoDetector on the sharp printed markers
constexpr double kBallDiameterMm = 12.7;

const Sheet& sheet() {
  static const Sheet data = load_sheet(ONDOS_C_T1_SHEET_FILE);
  return data;
}

Json fixture_run(std::size_t index) {
  std::ifstream input(ONDOS_C_T1_PARAMS_FILE);
  return Json::parse(input).at("runs").at(index).at("simulation");
}

TEST(CT1Sheet, ReadsTheFixture) {
  EXPECT_EQ(sheet().page_width_mm, 210.0);
  EXPECT_EQ(sheet().page_height_mm, 297.0);
  ASSERT_EQ(sheet().markers.size(), static_cast<std::size_t>(kMarkerCount));
  EXPECT_EQ(sheet().positions.size(), 9U);
  EXPECT_EQ(sheet().positions[4].name, "centre");
}

TEST(CT1Sheet, IsA4AtTheRequestedResolution) {
  const cv::Mat image = sheet_image(sheet(), kPxPerMm);
  EXPECT_EQ(image.size(), cv::Size(2480, 3508));
  EXPECT_EQ(image.type(), CV_8UC3);
}

TEST(CT1Sheet, TheMarkersAreFoundWhereTheSheetPutsThem) {
  const cv::Mat image = sheet_image(sheet(), kPxPerMm);
  cv::aruco::ArucoDetector detector(aruco_dictionary(sheet().marker_dictionary));
  std::vector<std::vector<cv::Point2f>> corners;
  std::vector<int> ids;
  detector.detectMarkers(image, corners, ids);
  ASSERT_EQ(ids.size(), static_cast<std::size_t>(kMarkerCount));
  for (std::size_t i = 0; i < ids.size(); ++i) {
    const MarkerConfig* marker = nullptr;
    for (const auto& candidate : sheet().markers) {
      marker = candidate.marker_id == ids[i] ? &candidate : marker;
    }
    ASSERT_NE(marker, nullptr) << ids[i];
    // The top-left corner of the printed marker (towards -x, +y); pixel coordinates count pixel centres.
    const double half_mm = sheet().marker_size_mm / 2;
    const cv::Point2d expected =
        sheet_board_to_pixel(sheet(), kPxPerMm, marker->centre_x_mm - half_mm, marker->centre_y_mm + half_mm);
    EXPECT_NEAR(corners[i][0].x, expected.x - 0.5, kCornerTolerancePx) << ids[i];
    EXPECT_NEAR(corners[i][0].y, expected.y - 0.5, kCornerTolerancePx) << ids[i];
  }
}

TEST(CT1Sheet, EachCrosshairCentreIsBlack) {
  const cv::Mat image = sheet_image(sheet(), kPxPerMm);
  for (const auto& position : sheet().positions) {
    const cv::Point2d pixel = sheet_board_to_pixel(sheet(), kPxPerMm, position.x_mm, position.y_mm);
    const cv::Vec3b colour =
        image.at<cv::Vec3b>(static_cast<int>(std::nearbyint(pixel.y)), static_cast<int>(std::nearbyint(pixel.x)));
    EXPECT_LT(colour[0], 128) << position.name;
  }
}

TEST(CT1Sheet, TheScaleLineIsExactly100MmLong) {
  const cv::Mat image = sheet_image(sheet(), kPxPerMm);
  const cv::Point2d start = sheet_board_to_pixel(sheet(), kPxPerMm, -50.0, -120.0);
  const int row = static_cast<int>(std::nearbyint(start.y));
  int black = 0;
  for (int column = 0; column < image.cols; ++column) {
    black += image.at<cv::Vec3b>(row, column)[0] == 0 ? 1 : 0;
  }
  EXPECT_EQ(black, static_cast<int>(std::nearbyint(100.0 * kPxPerMm)));
}

TEST(CT1Sheet, WriteSheetWritesAPngThatKnowsItsResolution) {
  const auto path = std::filesystem::temp_directory_path() / "ondos_c_t1_sheet_test.png";
  constexpr double kDpi = 100.0;
  const cv::Size size = write_sheet(sheet(), path, kDpi);
  const cv::Mat read = cv::imread(path.string(), cv::IMREAD_UNCHANGED);
  EXPECT_EQ(read.size(), size);
  std::ifstream input(path, std::ios::binary);
  std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
  input.close();
  std::filesystem::remove(path);
  ASSERT_GT(bytes.size(), 50U);
  EXPECT_EQ(std::string(bytes.begin() + 37, bytes.begin() + 41), "pHYs");
  const std::uint32_t pixels_per_metre = (bytes[41] << 24U) | (bytes[42] << 16U) | (bytes[43] << 8U) | bytes[44];
  EXPECT_EQ(pixels_per_metre, 3937U);  // 100 dpi
}

TEST(CT1Sheet, BrokenFilesAreRefusedWithTheirProblem) {
  EXPECT_THROW((void)load_sheet("does-not-exist.json"), std::runtime_error);
  const auto path = std::filesystem::temp_directory_path() / "ondos_c_t1_bad_sheet.json";
  std::ofstream(path) << R"({"page_width_mm": 210})";
  try {
    (void)load_sheet(path);
    ADD_FAILURE() << "no error";
  } catch (const std::invalid_argument& error) {
    EXPECT_NE(std::string(error.what()).find("missing field 'page_height_mm'"), std::string::npos);
  }
  std::filesystem::remove(path);
}

// A field of the wrong type and a file that is not JSON are one unusable input (std::invalid_argument with the path),
// not nlohmann's exceptions.
TEST(CT1Sheet, AFieldOfTheWrongTypeAndBrokenJsonAreRefusedWithThePath) {
  Json data = Json::parse(std::ifstream(ONDOS_C_T1_SHEET_FILE));
  data["positions"][0]["x_mm"] = "10";
  const auto path = std::filesystem::temp_directory_path() / "ondos_c_t1_text_x_sheet.json";
  for (const std::string& text : {data.dump(), std::string(R"({"page_width_mm": )")}) {
    std::ofstream(path) << text;
    try {
      (void)load_sheet(path);
      ADD_FAILURE() << "no error for " << text.substr(0, 40);
    } catch (const std::invalid_argument& error) {
      EXPECT_EQ(std::string(error.what()).rfind(path.u8string() + ": ", 0), 0U) << error.what();
    }
  }
  std::filesystem::remove(path);
}

TEST(CT1Simulation, TheFixtureRunsAreValidAndBadValuesAreRefused) {
  EXPECT_NO_THROW(check_simulation(fixture_run(0)));
  EXPECT_NO_THROW(check_simulation(fixture_run(1)));
  Json run = fixture_run(0);
  run["fps_hz"] = 0;
  EXPECT_THROW(check_simulation(run), std::invalid_argument);
  run.erase("fps_hz");
  EXPECT_THROW(check_simulation(run), MissingFieldError);
}

TEST(CT1Simulation, TheSeedIsAWholeNumberFrom0To2To32Minus1) {
  Json run = fixture_run(0);
  for (const Json& seed : {Json(0), Json(4294967295U)}) {
    run["seed"] = seed;
    EXPECT_EQ(check_simulation(run).seed, seed.get<std::uint32_t>());
  }
  const std::vector<std::pair<Json, std::string>> refused{
      {Json(-1), "simulation field 'seed' must be >= 0, got -1"},
      {Json(4294967296LL), "simulation field 'seed' must be < 4294967296, got 4294967296"},
      {Json(1.5), "simulation field 'seed' must be an integer, got 1.5"}};
  for (const auto& [seed, text] : refused) {
    run["seed"] = seed;
    try {
      (void)check_simulation(run);
      ADD_FAILURE() << "no error for " << seed;
    } catch (const std::invalid_argument& error) {
      EXPECT_EQ(std::string(error.what()), text);
    }
  }
}

TEST(CT1Simulation, ASheetWithoutPositionsIsRefused) {
  Sheet empty = sheet();
  empty.positions.clear();
  EXPECT_THROW(simulate_clip(empty, fixture_run(0), kBallDiameterMm, [](const cv::Mat&, double) {}),
               std::invalid_argument);
}

TEST(CT1Simulation, PositiveTiltXLiftsTheFarEdgeAndTiltYTheLeftEdge) {
  EXPECT_GT((tilt_matrix(10.0, 0.0) * cv::Vec3d(0.0, 100.0, 0.0))[2], 0.0);
  EXPECT_GT((tilt_matrix(0.0, 10.0) * cv::Vec3d(-100.0, 0.0, 0.0))[2], 0.0);
  const cv::Matx33d rotation = tilt_matrix(7.0, -4.0);
  EXPECT_LT(cv::norm(rotation * rotation.t() - cv::Matx33d::eye(), cv::NORM_INF), 1e-12);
}

TEST(CT1Simulation, ThePlateCentreUnderTheCameraIsTheFrameCentre) {
  const Simulation simulation = check_simulation(fixture_run(0));
  const Projection centre = project_point(simulation, tilt_matrix(0.0, 0.0), {0.0, 0.0, 0.0});
  EXPECT_DOUBLE_EQ(centre.column, simulation.frame_width_px / 2.0);
  EXPECT_DOUBLE_EQ(centre.row, simulation.frame_height_px / 2.0);
  EXPECT_DOUBLE_EQ(centre.depth_mm, simulation.camera_height_mm);
}

TEST(CT1Simulation, PlacementsLeaveAGapBeforeEachPosition) {
  const Simulation simulation = check_simulation(fixture_run(0));  // 30 fps, 1 s per position, 0.3 s between
  const std::vector<Placement> plan = placements(sheet(), simulation);
  ASSERT_EQ(plan.size(), sheet().positions.size());
  EXPECT_EQ(plan[0].first_frame, 9);
  EXPECT_EQ(plan[0].last_frame, 38);
  EXPECT_EQ(plan[1].first_frame, 48);
  EXPECT_EQ(plan.back().last_frame, 350);
}

TEST(CT1Simulation, TheBallIsRedWhereItRestsAndAbsentBetweenPositions) {
  Json run = fixture_run(1);  // the 10 degree wedge, with its noise; a short clip: one frame per position and gap
  run["fps_hz"] = 10.0;
  run["seconds_per_position"] = 0.1;
  run["seconds_between_positions"] = 0.1;
  const Simulation simulation = check_simulation(run);
  const cv::Matx33d rotation = tilt_matrix(simulation.tilt_x_deg, simulation.tilt_y_deg);
  const std::vector<Placement> plan = placements(sheet(), simulation);
  std::map<int, cv::Mat> frames;
  simulate_clip(sheet(), run, kBallDiameterMm, [&](const cv::Mat& frame, double) {
    const int index = static_cast<int>(frames.size());
    frames[index] = frame;
  });
  ASSERT_EQ(frames.size(), static_cast<std::size_t>(plan.back().last_frame + 1));
  const cv::Vec3b red = ball_colour_bgr();
  for (std::size_t i = 0; i < plan.size(); ++i) {
    const SheetPosition& position = sheet().positions[i];
    const Projection ball = project_point(simulation, rotation, {position.x_mm, position.y_mm, kBallDiameterMm / 2});
    const cv::Point pixel(static_cast<int>(std::nearbyint(ball.column)), static_cast<int>(std::nearbyint(ball.row)));
    const cv::Vec3b resting = frames[plan[i].first_frame].at<cv::Vec3b>(pixel);
    EXPECT_NEAR(resting[2], red[2], 15) << sheet().positions[i].name;  // with the noise of the fixture (sigma 3)
    EXPECT_NEAR(resting[1], red[1], 15) << sheet().positions[i].name;
    // Before the ball arrives the pixel is the grey sheet (the black crosshair, there): no red.
    const cv::Vec3b before = frames[plan[i].first_frame - 1].at<cv::Vec3b>(pixel);
    EXPECT_LT(std::abs(before[2] - before[1]), 30) << sheet().positions[i].name;
  }
}

// The numbers of random.Random(5).gauss(0, 1) and random.Random(4294967295).gauss(0, 1) in Python: the same on every
// standard library.
TEST(CT1Simulation, TheNoiseIsPythonsGauss) {
  GaussianNoise five(5);
  for (const double expected : {-1.1788417512306717, -1.1481606807908016, 0.6694689143859696, -2.293910094631911}) {
    EXPECT_DOUBLE_EQ(five.next(), expected);
  }
  GaussianNoise largest(4294967295U);
  EXPECT_DOUBLE_EQ(largest.next(), -0.44460081848024396);
}

TEST(CT1Simulation, TheNoiseFollowsTheSeedAndHasItsSigma) {
  const cv::Mat grey(200, 200, CV_8UC3, cv::Scalar::all(128));
  GaussianNoise first(5);
  GaussianNoise second(5);
  const cv::Mat a = add_noise(grey, 3.0, first);
  EXPECT_EQ(cv::norm(a, add_noise(grey, 3.0, second), cv::NORM_INF), 0.0);
  cv::Scalar mean;
  cv::Scalar deviation;
  cv::meanStdDev(a.reshape(1), mean, deviation);
  EXPECT_NEAR(mean[0], 128.0, 0.1);
  EXPECT_NEAR(deviation[0], 3.0, 0.1);
  GaussianNoise third(5);
  EXPECT_EQ(cv::norm(add_noise(grey, 0.0, third), grey, cv::NORM_INF), 0.0);
}

}  // namespace
}  // namespace ondos::vision::tests
