// Comparison test of BoardCalibrator (#301, CONTRIBUTING, C++ port).
//
// The Python BoardCalibrator ran the steps of golden/board_calibrator/python_calibrator_golden.json (update or
// calibrate, each on a saved frame) and saved what it returned and its state after each step (see the README next to
// it). The C++ calibrator runs the same steps on the same frames, with the frozen copies of the configurations that
// Python used, and must give the same results.
#include <gtest/gtest.h>

#include <fstream>
#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include <optional>
#include <string>

#include "ondos/json.h"
#include "ondos/vision/board_calibrator.h"
#include "plate_config.h"

namespace ondos::vision::tests {
namespace {

// Both sides run OpenCV 4.14.0 on the same frames, but builds differ in the last bits of the single-precision marker
// corners (pip's opencv-python against OpenCV built from source: about 2e-5 px), and so the positions, the error, the
// height and the tilt differ by up to about 3e-5 (mm, px, degrees). The tolerance (mm, px, degrees) leaves room for
// other builds and is far below what the tests measure (C-R1: 3 mm).
constexpr double kNumberTolerance = 1e-3;
// The rectified image: warpPerspective samples in 1/32 pixel steps, so a homography that differs in the last bits can
// move a sample to the next step, which changes a pixel at a sharp edge by a few levels. At most this share of the
// values (pixels x channels) may differ; a wrong layout or mapping changes far more.
constexpr double kMaxDifferentShare = 0.001;

std::string golden_path(const std::string& name) {
  return std::string(ONDOS_VISION_GOLDEN_DIR) + "/board_calibrator/" + name;
}

const Json& golden() {
  static const Json data = [] {
    std::ifstream input(golden_path("python_calibrator_golden.json"));
    return Json::parse(input);
  }();
  return data;
}

cv::Mat frame_named(const std::string& name) {
  const cv::Mat frame = cv::imread(golden_path(name + ".png"), cv::IMREAD_UNCHANGED);
  EXPECT_FALSE(frame.empty()) << name;
  return frame;
}

void expect_optional_near(const std::optional<double>& actual, const Json& expected, const std::string& what) {
  if (expected.is_null()) {
    EXPECT_FALSE(actual) << what;
    return;
  }
  ASSERT_TRUE(actual) << what;
  EXPECT_NEAR(*actual, expected.get<double>(), kNumberTolerance) << what;
}

void expect_same_state(const BoardCalibrator& calibrator, const Json& expected, const std::string& where) {
  EXPECT_EQ(calibrator.is_calibrated(), expected.at("is_calibrated").get<bool>()) << where;
  EXPECT_EQ(calibrator.markers_found(), expected.at("markers_found").get<int>()) << where;
  EXPECT_NEAR(calibrator.reprojection_error_mm(), expected.at("reprojection_error_mm").get<double>(), kNumberTolerance)
      << where;
  expect_optional_near(calibrator.camera_height_mm(), expected.at("camera_height_mm"), where + " camera_height_mm");
  expect_optional_near(calibrator.plate_tilt_deg(), expected.at("plate_tilt_deg"), where + " plate_tilt_deg");
  EXPECT_EQ(calibrator.is_plate_level(), expected.at("is_plate_level").get<bool>()) << where;
  if (!expected.contains("to_board_mm")) {
    return;
  }
  const Json& pixels = golden().at("pixels");
  for (std::size_t i = 0; i < pixels.size(); ++i) {
    const BoardPoint point = calibrator.to_board_mm(pixels[i][0], pixels[i][1]);
    EXPECT_NEAR(point.x_mm, expected.at("to_board_mm")[i][0].get<double>(), kNumberTolerance) << where;
    EXPECT_NEAR(point.y_mm, expected.at("to_board_mm")[i][1].get<double>(), kNumberTolerance) << where;
  }
  const Json& board = golden().at("board_mm");
  for (std::size_t i = 0; i < board.size(); ++i) {
    const cv::Point2d pixel = calibrator.to_image_px({board[i][0], board[i][1]});
    EXPECT_NEAR(pixel.x, expected.at("to_image_px")[i][0].get<double>(), kNumberTolerance) << where;
    EXPECT_NEAR(pixel.y, expected.at("to_image_px")[i][1].get<double>(), kNumberTolerance) << where;
  }
}

void expect_same_image(const cv::Mat& actual, const std::string& name) {
  const cv::Mat expected = frame_named(name);
  ASSERT_EQ(actual.size(), expected.size()) << name;
  ASSERT_EQ(actual.type(), expected.type()) << name;
  cv::Mat difference;
  cv::absdiff(actual, expected, difference);
  const cv::Mat values = difference.reshape(1);
  EXPECT_LE(static_cast<double>(cv::countNonZero(values)) / static_cast<double>(values.total()), kMaxDifferentShare)
      << name;
}

TEST(BoardCalibratorComparison, SameResultsAsPythonStepByStep) {
  const cv::Size rectify_size(golden().at("rectify_size_px")[0], golden().at("rectify_size_px")[1]);
  for (const auto& scenario : golden().at("scenarios")) {
    const PlateConfig config = read_plate_config(golden_path(scenario.at("config").get<std::string>()));
    BoardCalibrator calibrator(config);
    int step_number = 0;
    for (const auto& step : scenario.at("steps")) {
      const std::string where = scenario.at("name").get<std::string>() + ", step " + std::to_string(step_number++) +
                                " (" + step.at("op").get<std::string>() + " " + step.at("frame").get<std::string>() +
                                ")";
      const cv::Mat frame = frame_named(step.at("frame"));
      if (step.at("op") == "update") {
        EXPECT_EQ(calibrator.update(frame), step.at("returned").get<bool>()) << where;
      } else if (step.contains("error")) {
        try {
          calibrator.calibrate(frame);
          ADD_FAILURE() << where << ": no NotCalibratedError";
        } catch (const NotCalibratedError& error) {
          EXPECT_EQ(std::string(error.what()), step.at("error").get<std::string>()) << where;
        }
      } else {
        const Calibration calibration = calibrator.calibrate(frame);
        EXPECT_NEAR(calibration.reprojection_error_mm, step.at("returned")[0].get<double>(), kNumberTolerance) << where;
        EXPECT_NEAR(calibration.camera_height_mm, step.at("returned")[1].get<double>(), kNumberTolerance) << where;
      }
      expect_same_state(calibrator, step.at("state"), where);
      if (step.contains("rectified")) {
        expect_same_image(calibrator.rectify(frame, rectify_size), step.at("rectified"));
      }
    }
  }
}

}  // namespace
}  // namespace ondos::vision::tests
