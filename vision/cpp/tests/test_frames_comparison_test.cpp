// Comparison test of the maze layouts and synthetic camera frames (#298, CONTRIBUTING, C++ port).
//
// vision/tests/maze_layouts.py and camera_frames.py drew the scenes, frames and masks of
// golden/test_frames/python_frames_golden.json (the PNG files next to it) and gave the mazes and numbers saved there
// (see golden/test_frames/README.md). The C++ helpers get the same inputs and must give the same mazes and numbers,
// and the same images within the tolerance below.
#include <gtest/gtest.h>

#include <fstream>
#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include <string>
#include <vector>

#include "camera_frames.h"
#include "maze_layouts.h"
#include "ondos/json.h"
#include "plate_config.h"

namespace ondos::vision::tests {
namespace {

// Images: OpenCV is the same (4.14.0) on both sides, so the drawing is the same; sin and cos of the hand outline and
// the linear interpolation of warpPerspective may still differ in the last bit between builds. Each channel may
// differ by at most 1 level, and at most this share of the values (pixels × channels) may differ at all. A mask has
// only 0 and 1, so a pixel at a polygon edge that flips differs completely: masks allow the same share of differing
// pixels, without a level limit.
constexpr int kMaxLevelDifference = 1;
constexpr double kMaxDifferentShare = 0.001;
constexpr double kNumberTolerance = 1e-9;

std::string golden_path(const std::string& name) {
  return std::string(ONDOS_VISION_GOLDEN_DIR) + "/test_frames/" + name;
}

const Json& golden() {
  static const Json data = [] {
    std::ifstream input(golden_path("python_frames_golden.json"));
    return Json::parse(input);
  }();
  return data;
}

MazeGrid maze_named(const std::string& maze_id) {
  for (const auto& [id, text] : layouts()) {
    if (id == maze_id) {
      return maze_from_text(id, text);
    }
  }
  throw std::invalid_argument("no layout " + maze_id);
}

std::optional<BoardPoint> point_of(const Json& item, const char* key) {
  if (!item.contains(key)) {
    return std::nullopt;
  }
  return BoardPoint{item.at(key)[0].get<double>(), item.at(key)[1].get<double>()};
}

CameraPose pose_of(const Json& item) {
  CameraPose pose;
  if (item.contains("pose")) {
    const Json& p = item.at("pose");
    pose = {p.at("shift_x_px"), p.at("shift_y_px"), p.at("rotation_deg"), p.at("perspective_per_mm"),
            p.at("px_per_mm")};
  }
  return pose;
}

Lighting lighting_of(const Json& fields) {
  Lighting lighting;
  lighting.gain = fields.value("gain", 1.0);
  lighting.offset = fields.value("offset", 0.0);
  lighting.blur_sigma_px = fields.value("blur_sigma_px", 0.0);
  return lighting;
}

void expect_same_image(const cv::Mat& actual, const std::string& file) {
  const cv::Mat expected = cv::imread(golden_path(file), cv::IMREAD_UNCHANGED);
  ASSERT_FALSE(expected.empty()) << file;
  ASSERT_EQ(actual.size(), expected.size()) << file;
  ASSERT_EQ(actual.type(), expected.type()) << file;
  cv::Mat difference;
  cv::absdiff(actual, expected, difference);
  const cv::Mat values = difference.reshape(1);
  double largest = 0.0;
  cv::minMaxLoc(values, nullptr, &largest);
  const double different_share =
      static_cast<double>(cv::countNonZero(values)) / static_cast<double>(values.total());
  EXPECT_LE(largest, kMaxLevelDifference) << file;
  EXPECT_LE(different_share, kMaxDifferentShare) << file;
}

// The PNG holds the mask × 255 (one channel).
void expect_same_mask(const cv::Mat& actual, const std::string& file) {
  const cv::Mat expected = cv::imread(golden_path(file), cv::IMREAD_UNCHANGED);
  ASSERT_FALSE(expected.empty()) << file;
  ASSERT_EQ(actual.size(), expected.size()) << file;
  ASSERT_EQ(actual.type(), CV_8UC1) << file;
  ASSERT_EQ(expected.type(), CV_8UC1) << file;
  const cv::Mat different = (actual * 255) != expected;
  const double different_share =
      static_cast<double>(cv::countNonZero(different)) / static_cast<double>(different.total());
  EXPECT_LE(different_share, kMaxDifferentShare) << file;
}

TEST(TestFramesComparison, MazesFromTheTextLayouts) {
  const auto& expected = golden().at("mazes");
  const auto mazes = all_mazes();
  ASSERT_EQ(mazes.size(), expected.size());
  for (std::size_t i = 0; i < mazes.size(); ++i) {
    const Json json = mazes[i].to_json();
    const Json& e = expected[i];
    EXPECT_EQ(json.at("maze_id"), e.at("maze_id"));
    EXPECT_EQ(json.at("walls"), e.at("walls")) << e.at("maze_id");
    EXPECT_EQ(json.at("start_cell"), (Json{{"row", e.at("start_cell")[0]}, {"col", e.at("start_cell")[1]}}));
    EXPECT_EQ(json.at("exit_cell"), (Json{{"row", e.at("exit_cell")[0]}, {"col", e.at("exit_cell")[1]}}));
    EXPECT_DOUBLE_EQ(json.at("exit_x_mm").get<double>(), e.at("exit_x_mm").get<double>());
    EXPECT_DOUBLE_EQ(json.at("exit_y_mm").get<double>(), e.at("exit_y_mm").get<double>());
    EXPECT_DOUBLE_EQ(json.at("exit_radius_mm").get<double>(), e.at("exit_radius_mm").get<double>());
    EXPECT_DOUBLE_EQ(json.at("ball_diameter_mm").get<double>(), e.at("ball_diameter_mm").get<double>());
  }
}

TEST(TestFramesComparison, NumbersOfTheHelpers) {
  const auto segments = inner_wall_segments(maze_named("maze-1"));
  const auto& expected_segments = golden().at("inner_wall_segments_maze_1");
  ASSERT_EQ(segments.size(), expected_segments.size());
  for (std::size_t i = 0; i < segments.size(); ++i) {
    EXPECT_DOUBLE_EQ(segments[i].start_mm.x_mm, expected_segments[i][0][0].get<double>());
    EXPECT_DOUBLE_EQ(segments[i].start_mm.y_mm, expected_segments[i][0][1].get<double>());
    EXPECT_DOUBLE_EQ(segments[i].end_mm.x_mm, expected_segments[i][1][0].get<double>());
    EXPECT_DOUBLE_EQ(segments[i].end_mm.y_mm, expected_segments[i][1][1].get<double>());
  }
  EXPECT_EQ(image_size_px(), cv::Size(golden().at("image_size_px")[0], golden().at("image_size_px")[1]));
  for (const auto& item : golden().at("to_px")) {
    const cv::Point2d px = to_px(item.at("mm")[0], item.at("mm")[1]);
    EXPECT_DOUBLE_EQ(px.x, item.at("px")[0].get<double>());
    EXPECT_DOUBLE_EQ(px.y, item.at("px")[1].get<double>());
  }
  for (const auto& item : golden().at("bgr_of")) {
    const cv::Scalar bgr = bgr_of({item.at("hsv")[0], item.at("hsv")[1], item.at("hsv")[2]});
    for (int c = 0; c < 3; ++c) {
      EXPECT_EQ(bgr[c], item.at("bgr")[static_cast<std::size_t>(c)].get<double>());
    }
  }
  const auto& matrix = golden().at("board_to_pixel");
  const cv::Matx33d actual = board_to_pixel_matrix(synthetic_plate_config(), pose_of(matrix));
  for (int r = 0; r < 3; ++r) {
    for (int c = 0; c < 3; ++c) {
      const double expected = matrix.at("matrix")[static_cast<std::size_t>(r)][static_cast<std::size_t>(c)];
      EXPECT_NEAR(actual(r, c), expected, kNumberTolerance);
    }
  }
  const auto hand = hand_polygons_mm({30.0, -20.0});
  const auto& expected_hand = golden().at("hand_polygons_mm");
  ASSERT_EQ(hand.size(), expected_hand.size());
  for (std::size_t p = 0; p < hand.size(); ++p) {
    ASSERT_EQ(hand[p].size(), expected_hand[p].size());
    for (std::size_t i = 0; i < hand[p].size(); ++i) {
      EXPECT_NEAR(hand[p][i].x_mm, expected_hand[p][i][0].get<double>(), kNumberTolerance);
      EXPECT_NEAR(hand[p][i].y_mm, expected_hand[p][i][1].get<double>(), kNumberTolerance);
    }
  }
}

TEST(TestFramesComparison, Scenes) {
  for (const auto& item : golden().at("scenes")) {
    SceneOptions options;
    if (item.contains("camera_height_mm")) {
      options.camera_height_mm = item.at("camera_height_mm").get<double>();
    }
    options.ball_mm = point_of(item, "ball_mm");
    options.exit_mm = point_of(item, "exit_mm");
    if (item.contains("exit_side_mm")) {
      options.exit_side_mm = item.at("exit_side_mm").get<double>();
    }
    if (item.contains("ball_hsv")) {
      options.ball_hsv = {item.at("ball_hsv")[0], item.at("ball_hsv")[1], item.at("ball_hsv")[2]};
    }
    expect_same_image(scene(maze_named(item.at("maze")), options), item.at("name").get<std::string>() + ".png");
  }
}

TEST(TestFramesComparison, CameraFrames) {
  for (const auto& item : golden().at("frames")) {
    cv::Mat frame = camera_frame(maze_named(item.at("maze")), synthetic_plate_config(), pose_of(item),
                                 lighting_of(item.value("lighting", Json::object())), point_of(item, "ball_mm"));
    if (item.contains("relight")) {
      frame = apply_lighting(frame, lighting_of(item.at("relight")));
    }
    expect_same_image(frame, item.at("name").get<std::string>() + ".png");
  }
}

TEST(TestFramesComparison, PolygonMasks) {
  for (const auto& item : golden().at("masks")) {
    std::vector<PolygonMm> polygons;
    if (item.contains("hand_mm")) {
      polygons = hand_polygons_mm(*point_of(item, "hand_mm"));
    } else {
      const double radius_mm = item.at("radius_mm");
      polygons = {outline_mm(*point_of(item, "disc_mm"), radius_mm, radius_mm)};
    }
    const cv::Mat mask = polygon_mask(polygons, synthetic_plate_config(), pose_of(item));
    expect_same_mask(mask, item.at("name").get<std::string>() + ".png");
  }
}

}  // namespace
}  // namespace ondos::vision::tests
