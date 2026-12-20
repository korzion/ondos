// Unit tests of EditDetector (#305) on synthetic rectified frames (160 x 120): black floor, white walls, a grey hand,
// as vision/tests/test_edit_detector.py. The comparison test checks the same steps against the Python detector.
#include <gtest/gtest.h>

#include <cmath>
#include <fstream>
#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#include <string>

#include "ondos/json.h"
#include "ondos/maze_grid.h"
#include "ondos/vision/edit_detector.h"

namespace ondos::vision {
namespace {

using msg::EditReason;
using msg::EditState;

constexpr int kWidthPx = 160;
constexpr int kHeightPx = 120;
const cv::Size2d kPlateSizeMm(200.0, 200.0);
constexpr unsigned char kFloorLevel = 30;
constexpr unsigned char kWallLevel = 240;
constexpr unsigned char kHandLevel = 190;     // skin: the hand of the demo video (median 185)
constexpr unsigned char kDimHandLevel = 150;  // a hand in shade, still above the floor level
constexpr unsigned char kDarkGreyFloorLevel = 90;  // the printed plate's floor under side light
const cv::Rect kHand(60, 40, 40, 30);  // about 2500 mm2 on this playfield, far above the 340 mm2 starting value
constexpr double kNoiseSigma = 2.0;
constexpr double kStartTimeS = 100.0;
const BoardPoint kMarkerCentreMm{80.0, -80.0};
constexpr double kMarkerSideMm = 18.0;
constexpr double kMarkerBorderMm = 2.5;  // the white border of the printed marker

// The C.7 defaults of shared/interfaces/variables.json.
EditSettings default_settings() {
  EditSettings settings;
  settings.edit_detection_enabled = true;
  settings.occluded_frames = 5;
  settings.edit_min_area_mm2 = 340.0;
  settings.edit_enter_frames = 2;
  settings.edit_clear_time_s = 1.5;
  settings.ball_diameter_mm = 12.7;
  return settings;
}

// Black floor with a few white wall lines (2 px wide); wall_offset_px moves one of them.
cv::Mat maze_frame(int wall_offset_px = 0) {
  cv::Mat frame(kHeightPx, kWidthPx, CV_8UC1, cv::Scalar(kFloorLevel));
  frame.colRange(20, 22).setTo(kWallLevel);
  frame.rowRange(40, 42).setTo(kWallLevel);
  frame(cv::Rect(30, 80 + wall_offset_px, 70, 2)).setTo(kWallLevel);
  return frame;
}

cv::Mat with_hand(const cv::Mat& frame, unsigned char level = kHandLevel) {
  cv::Mat result = frame.clone();
  result(kHand).setTo(level);
  return result;
}

// (column, row) of a board point in the rectified layout: column 0 = -x edge, row 0 = +y edge.
cv::Point pixel_of(BoardPoint point_mm) {
  return {static_cast<int>(std::nearbyint((point_mm.x_mm + kPlateSizeMm.width / 2) * kWidthPx / kPlateSizeMm.width)),
          static_cast<int>(
              std::nearbyint((kPlateSizeMm.height / 2 - point_mm.y_mm) * kHeightPx / kPlateSizeMm.height))};
}

cv::Mat with_blob(const cv::Mat& frame, BoardPoint centre_mm, int half_size_px) {
  cv::Mat result = frame.clone();
  const cv::Point centre = pixel_of(centre_mm);
  result(cv::Rect(centre.x - half_size_px, centre.y - half_size_px, 2 * half_size_px, 2 * half_size_px))
      .setTo(kHandLevel);
  return result;
}

MarkerCornersMm marker_corners(BoardPoint centre_mm, double side_mm) {
  const double half_mm = side_mm / 2;
  return {BoardPoint{centre_mm.x_mm - half_mm, centre_mm.y_mm + half_mm},
          BoardPoint{centre_mm.x_mm + half_mm, centre_mm.y_mm + half_mm},
          BoardPoint{centre_mm.x_mm + half_mm, centre_mm.y_mm - half_mm},
          BoardPoint{centre_mm.x_mm - half_mm, centre_mm.y_mm - half_mm}};
}

// The marker with its white border, shining like a hand.
cv::Mat with_bright_marker(const cv::Mat& frame) {
  cv::Mat result = frame.clone();
  const double half_mm = kMarkerSideMm / 2 + kMarkerBorderMm;
  const cv::Point top_left = pixel_of({kMarkerCentreMm.x_mm - half_mm, kMarkerCentreMm.y_mm + half_mm});
  const cv::Point bottom_right = pixel_of({kMarkerCentreMm.x_mm + half_mm, kMarkerCentreMm.y_mm - half_mm});
  result(cv::Rect(top_left, bottom_right)).setTo(kHandLevel);
  return result;
}

Json example_maze_json() {
  std::ifstream input(ONDOS_EXAMPLE_MAZE_FILE);
  return Json::parse(input);
}

MazeGrid example_maze(const Json& changes = Json::object()) {
  Json maze = example_maze_json();
  maze.update(changes);
  return MazeGrid::from_json(maze);
}

class EditDetectorTest : public ::testing::Test {
 protected:
  EditObservation feed(const cv::Mat& frame, int times = 1, int markers_found = kMarkerCount,
                       std::optional<BoardPoint> ball_mm = std::nullopt) {
    EditObservation observation;
    for (int i = 0; i < times; ++i) {
      observation = detector.update(frame, markers_found, ball_mm);
    }
    return observation;
  }

  // The hand comes, leaves, and the playfield is still for twice edit_clear_time_s.
  void play_an_edit() {
    feed(with_hand(maze_frame()), 5);
    feed(maze_frame(), kHandExitChecks + 1);
  }

  EditSettings settings = default_settings();
  double now_s = kStartTimeS;
  EditDetector detector{settings, kPlateSizeMm, [this] { return now_s; }};
};

TEST_F(EditDetectorTest, BeforeTheFirstFrameTheStateIsOccludedWithMarkersHidden) {
  const EditObservation observation = detector.observation();
  EXPECT_EQ(observation.state, EditState::kOccluded);
  EXPECT_EQ(observation.reason, EditReason::kMarkersHidden);
  EXPECT_FALSE(detector.last_check());
}

TEST_F(EditDetectorTest, AStillEmptyPlayfieldIsClear) {
  const EditObservation observation = feed(maze_frame(), 10);
  EXPECT_EQ(observation.state, EditState::kClear);
  EXPECT_FALSE(observation.reason);
  EXPECT_FALSE(observation.is_rescan_due);
  ASSERT_TRUE(detector.last_check());
  EXPECT_EQ(detector.last_check()->motion_mm2, 0.0);
}

TEST_F(EditDetectorTest, AHandNeedsEditEnterFramesChecksInARow) {
  feed(maze_frame());
  for (int i = 0; i < settings.edit_enter_frames - 1; ++i) {
    EXPECT_EQ(feed(with_hand(maze_frame())).state, EditState::kClear);
  }
  const EditObservation observation = feed(with_hand(maze_frame()));
  EXPECT_EQ(observation.state, EditState::kHandPresent);
  EXPECT_EQ(observation.reason, EditReason::kHand);
  EXPECT_GT(detector.last_check()->bright_blob_mm2, settings.edit_min_area_mm2);
}

TEST_F(EditDetectorTest, AHandRestingWithoutMovingStaysHandPresent) {
  feed(maze_frame());
  EXPECT_EQ(feed(with_hand(maze_frame()), 30).state, EditState::kHandPresent);
}

TEST_F(EditDetectorTest, AHandInShadeIsStillSeen) {
  feed(maze_frame());
  EXPECT_EQ(feed(with_hand(maze_frame(), kDimHandLevel), 5).state, EditState::kHandPresent);
}

TEST_F(EditDetectorTest, NeitherABallSizedBlobNorAMovedWallNorADarkGreyFloorIsAHand) {
  cv::Mat ball_sized = maze_frame();
  ball_sized(cv::Rect(70, 50, 10, 10)).setTo(kHandLevel);  // about 200 mm2, below edit_min_area_mm2
  cv::Mat dark_grey_floor = maze_frame();
  dark_grey_floor.setTo(kDarkGreyFloorLevel, dark_grey_floor == kFloorLevel);
  feed(maze_frame());
  EXPECT_EQ(feed(ball_sized, 10).state, EditState::kClear);
  EXPECT_EQ(feed(maze_frame(12), 5).state, EditState::kClear);
  EXPECT_EQ(feed(dark_grey_floor, 5).state, EditState::kClear);
}

TEST_F(EditDetectorTest, CameraNoiseIsNotAHand) {
  cv::RNG random(1);
  for (int i = 0; i < 20; ++i) {
    cv::Mat noise(kHeightPx, kWidthPx, CV_32FC1);
    random.fill(noise, cv::RNG::NORMAL, 0.0, kNoiseSigma);
    cv::Mat noisy;
    maze_frame().convertTo(noisy, CV_32FC1);
    noisy += noise;
    noisy.convertTo(noisy, CV_8UC1);  // rounds and clips to 0 .. 255
    EXPECT_EQ(feed(noisy).state, EditState::kClear);
  }
}

TEST_F(EditDetectorTest, TheHandEndsAfterItLeaves) {
  feed(maze_frame());
  feed(with_hand(maze_frame()), 5);
  EXPECT_EQ(feed(maze_frame(), kHandExitChecks + 1).state, EditState::kClear);
}

TEST_F(EditDetectorTest, StartUpCountsAsAnEditSoAFirstRescanIsDue) {
  feed(maze_frame());
  EXPECT_FALSE(feed(maze_frame(), 5).is_rescan_due);  // not still long enough yet
  now_s += settings.edit_clear_time_s * 2;
  EXPECT_TRUE(feed(maze_frame()).is_rescan_due);
  detector.mark_scanned();
  now_s += 10;
  EXPECT_FALSE(feed(maze_frame()).is_rescan_due);  // no hand since: nothing more to rescan
}

TEST_F(EditDetectorTest, ARescanIsDueAfterAHandAndEditClearTimeSOfStillness) {
  feed(maze_frame());
  detector.mark_scanned();
  feed(with_hand(maze_frame()), 5);
  const cv::Mat changed = maze_frame(12);
  feed(changed, kHandExitChecks + 1);
  now_s += settings.edit_clear_time_s * 0.5;
  EXPECT_FALSE(feed(changed).is_rescan_due);
  now_s += settings.edit_clear_time_s;
  EXPECT_TRUE(feed(changed).is_rescan_due);
  detector.mark_scanned();
  EXPECT_FALSE(feed(changed).is_rescan_due);
}

TEST_F(EditDetectorTest, MovementRestartsTheStillnessTimer) {
  feed(maze_frame());
  detector.mark_scanned();
  play_an_edit();
  now_s += settings.edit_clear_time_s * 0.8;
  feed(maze_frame(12), 2);  // something moves again
  now_s += settings.edit_clear_time_s * 0.8;
  EXPECT_FALSE(feed(maze_frame(12)).is_rescan_due);
}

TEST_F(EditDetectorTest, HiddenMarkersGiveOccludedAfterOccludedFramesAndClearWhenTheyReturn) {
  feed(maze_frame());
  for (int i = 0; i < settings.occluded_frames - 1; ++i) {
    EXPECT_EQ(feed(maze_frame(), 1, kMarkerCount - 1).state, EditState::kClear);
  }
  const EditObservation observation = feed(maze_frame(), 1, kMarkerCount - 1);
  EXPECT_EQ(observation.state, EditState::kOccluded);
  EXPECT_EQ(observation.reason, EditReason::kMarkersHidden);
  EXPECT_EQ(feed(maze_frame(), 3).state, EditState::kClear);
}

TEST_F(EditDetectorTest, AnOcclusionIsAnEditSoARescanIsDueAfterIt) {
  feed(maze_frame());
  detector.mark_scanned();
  feed(maze_frame(), settings.occluded_frames, kMarkerCount - 1);
  feed(maze_frame(), 3);
  now_s += settings.edit_clear_time_s * 2;
  EXPECT_TRUE(feed(maze_frame()).is_rescan_due);
}

TEST_F(EditDetectorTest, AHandIsKeptWhileMarkersAreBrieflyMissing) {
  feed(maze_frame());
  feed(with_hand(maze_frame()), 5);
  EXPECT_EQ(feed(with_hand(maze_frame()), 1, kMarkerCount - 1).state, EditState::kHandPresent);
}

TEST_F(EditDetectorTest, DetectionSwitchedOffIsAlwaysClearAndOnAgainIsAnEdit) {
  settings.edit_detection_enabled = false;
  detector.set_settings(settings);
  feed(maze_frame());
  const EditObservation observation = feed(with_hand(maze_frame()), 10);
  EXPECT_EQ(observation.state, EditState::kClear);
  EXPECT_FALSE(observation.is_rescan_due);
  settings.edit_detection_enabled = true;
  detector.set_settings(settings);
  feed(maze_frame(), 2);
  now_s += settings.edit_clear_time_s * 2;
  EXPECT_TRUE(feed(maze_frame()).is_rescan_due);
}

TEST_F(EditDetectorTest, EditMinAreaMm2IsLive) {
  settings.edit_min_area_mm2 = 5000.0;
  detector.set_settings(settings);
  feed(maze_frame());
  EXPECT_EQ(feed(with_hand(maze_frame()), 10).state, EditState::kClear);
}

TEST_F(EditDetectorTest, ColourFramesAreAccepted) {
  cv::Mat maze_colour;
  cv::Mat hand_colour;
  cv::cvtColor(maze_frame(), maze_colour, cv::COLOR_GRAY2BGR);
  cv::cvtColor(with_hand(maze_frame()), hand_colour, cv::COLOR_GRAY2BGR);
  feed(maze_colour);
  EXPECT_EQ(feed(hand_colour, 5).state, EditState::kHandPresent);
}

TEST_F(EditDetectorTest, ABlobOnTheBallIsIgnoredWhenTheBallPositionIsGiven) {
  const cv::Mat blob = with_blob(maze_frame(), {0.0, 0.0}, 7);  // about 410 mm2: a hand without the ball mask
  feed(maze_frame());
  EXPECT_EQ(feed(blob, 5, kMarkerCount, BoardPoint{0.0, 0.0}).state, EditState::kClear);
  EXPECT_EQ(feed(blob, 5).state, EditState::kHandPresent);
}

TEST_F(EditDetectorTest, WithoutAMazeTheBallMaskUsesTheBallDiameterMmVariable) {
  const cv::Mat blob = with_blob(maze_frame(), {0.0, 0.0}, 20);  // about 3300 mm2: only a wide ball circle covers it
  settings.ball_diameter_mm = 40.0;
  detector.set_settings(settings);
  feed(maze_frame());
  EXPECT_EQ(feed(blob, 5, kMarkerCount, BoardPoint{0.0, 0.0}).state, EditState::kClear);
  settings.ball_diameter_mm = 12.0;
  detector.set_settings(settings);
  EXPECT_EQ(feed(blob, 5, kMarkerCount, BoardPoint{0.0, 0.0}).state, EditState::kHandPresent);
}

TEST_F(EditDetectorTest, ABrightExitMarkerIsIgnoredAfterSetMaze) {
  const MazeGrid maze = example_maze({{"exit_x_mm", 20.0}, {"exit_y_mm", -20.0}, {"exit_radius_mm", 20.0}});
  const cv::Mat blob = with_blob(maze_frame(), maze.exit_mm(), 7);
  feed(maze_frame());
  EXPECT_EQ(feed(blob, 5).state, EditState::kHandPresent);
  detector.set_maze(maze);  // the first maze also drops the hand seen before it
  EXPECT_EQ(detector.observation().state, EditState::kClear);
  EXPECT_EQ(feed(blob, 5).state, EditState::kClear);
}

TEST_F(EditDetectorTest, AThickBrightWallAndItsTiltedTopAreIgnoredAfterSetMaze) {
  // The south wall of cell (0, 0) lies at y = origin_y between x = origin_x and origin_x + the cell size.
  const MazeGrid maze = example_maze({{"wall_thickness_mm", 12.0}});
  const cv::Point centre =
      pixel_of({maze.origin_mm().x_mm + maze.cell_size_mm() / 2, maze.origin_mm().y_mm});
  const auto wall_top = [&centre](int shift_px) {
    cv::Mat frame = maze_frame();
    frame(cv::Rect(centre.x - 14, centre.y - 4 + shift_px, 28, 8)).setTo(kHandLevel);  // survives the opening
    return frame;
  };
  feed(maze_frame());
  EXPECT_EQ(feed(wall_top(0), 5).state, EditState::kHandPresent);
  detector.set_maze(maze);
  feed(wall_top(0));
  for (const int shift_px : {1, 1, 0, -1, 0, 1, 0}) {
    EXPECT_EQ(feed(wall_top(shift_px)).state, EditState::kClear) << shift_px;
  }
}

TEST_F(EditDetectorTest, AHandAwayFromTheWallsIsStillSeenAfterSetMaze) {
  detector.set_maze(example_maze());
  feed(maze_frame());
  EXPECT_EQ(feed(with_hand(maze_frame()), 5).state, EditState::kHandPresent);
}

TEST_F(EditDetectorTest, NoRescanIsDueForAnEditSeenBeforeTheFirstValidScan) {
  feed(maze_frame());
  play_an_edit();
  detector.set_maze(example_maze());
  now_s += settings.edit_clear_time_s * 2;
  EXPECT_FALSE(feed(maze_frame()).is_rescan_due);
}

TEST_F(EditDetectorTest, AnEditDuringAReadMazeScanStillAsksForARescan) {
  // A hand during a manual scan is ignored by the flow; the pending edit triggers the rescan after it.
  feed(maze_frame());
  detector.set_maze(example_maze());
  detector.mark_scanned();
  play_an_edit();
  detector.set_maze(example_maze());
  now_s += settings.edit_clear_time_s * 2;
  EXPECT_TRUE(feed(maze_frame()).is_rescan_due);
}

TEST(EditDetectorMarkers, AShiningMarkerSquareIsIgnoredWhenTheMarkerCornersAreGiven) {
  const auto never = [] { return kStartTimeS; };
  const cv::Mat bright = with_bright_marker(maze_frame());
  EditDetector without_corners(default_settings(), kPlateSizeMm, never);
  without_corners.update(maze_frame(), kMarkerCount);
  for (int i = 0; i < 4; ++i) {
    without_corners.update(bright, kMarkerCount);
  }
  EXPECT_EQ(without_corners.observation().state, EditState::kHandPresent);
  EditDetector with_corners(default_settings(), kPlateSizeMm, never,
                            {marker_corners(kMarkerCentreMm, kMarkerSideMm)});
  with_corners.update(maze_frame(), kMarkerCount);
  for (int i = 0; i < 4; ++i) {
    with_corners.update(bright, kMarkerCount);
  }
  EXPECT_EQ(with_corners.observation().state, EditState::kClear);
  for (int i = 0; i < 4; ++i) {
    with_corners.update(with_hand(maze_frame()), kMarkerCount);  // a hand next to the ignored marker
  }
  EXPECT_EQ(with_corners.observation().state, EditState::kHandPresent);
}

}  // namespace
}  // namespace ondos::vision
