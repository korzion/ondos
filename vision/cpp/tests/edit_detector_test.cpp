// Unit tests of EditDetector (#305) on synthetic rectified frames (160 x 120): black floor, white walls, a grey hand,
// as vision/tests/test_edit_detector.py. The comparison test checks the same steps against the Python detector.
#include <gtest/gtest.h>

#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#include <string>

#include "edit_test_frames.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"
#include "ondos/vision/edit_detector.h"
#include "ondos/vision/vision_variables.h"

namespace ondos::vision::test_frames {
namespace {

using msg::EditReason;
using msg::EditState;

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

TEST(EditSettingsFrom, EachSettingIsReadFromItsVariable) {
  VisionVariables variables;
  const VariablesUpdate update = variables.apply(Json{{"edit_detection_enabled", false},
                                                       {"occluded_frames", 7},
                                                       {"edit_min_area_mm2", 400.0},
                                                       {"edit_enter_frames", 3},
                                                       {"edit_clear_time_s", 2.5},
                                                       {"ball_diameter_mm", 15.0}});
  ASSERT_FALSE(update.is_rejected()) << update.rejection;
  const EditSettings settings = edit_settings_from(variables);
  EXPECT_FALSE(settings.edit_detection_enabled);
  EXPECT_EQ(settings.occluded_frames, 7);
  EXPECT_DOUBLE_EQ(settings.edit_min_area_mm2, 400.0);
  EXPECT_EQ(settings.edit_enter_frames, 3);
  EXPECT_DOUBLE_EQ(settings.edit_clear_time_s, 2.5);
  EXPECT_DOUBLE_EQ(settings.ball_diameter_mm, 15.0);
}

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
}  // namespace ondos::vision::test_frames
