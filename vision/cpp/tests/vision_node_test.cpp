// Unit tests of VisionNode (#300) on the fakes of shared/cpp, as vision/tests/test_vision_node.py, and of its
// sys/reply/vision replies (IF-07, the rules agreed in #300).
//
// The Python tests stood fake parts in for the calibrator, the scan path and the event detector. The C++ node owns the
// real parts, so these tests give it synthetic camera frames instead and check what it publishes (vision_node_rig.h).
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <opencv2/imgproc.hpp>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "camera_frames.h"
#include "clip_helpers.h"
#include "maze_layouts.h"
#include "ondos/clock.h"
#include "ondos/fakes/fakes.h"
#include "ondos/generated/messages.h"
#include "ondos/generated/topics.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"
#include "ondos/planning.h"
#include "ondos/vision/board_calibrator.h"
#include "ondos/vision/variables_file.h"
#include "ondos/vision/vision_node.h"
#include "ondos/vision/vision_variables.h"
#include "vision_node_rig.h"

namespace ondos::vision::tests {
namespace {

constexpr double kPositionToleranceMm = 2.0;
constexpr double kArrivalDelayMs = kArrivalDelayS * 1000.0;  // the frame age on the virtual clock
constexpr double kFrameAgeToleranceMs = 0.01;
constexpr double kAfterAScanS = 0.5;      // a read_maze at 0.1 s has scanned its two frames by then
constexpr int kDrawnWallBlueOverRed = 60;
const Cell kBallCell{3, 3};

const MazeGrid& maze_1() { return team_mazes()[0]; }

BoardPoint centre_of(const MazeGrid& maze, Cell cell) { return maze.cell_centre_mm(cell); }

std::vector<cv::Mat> repeated(const cv::Mat& frame, int count) {
  return std::vector<cv::Mat>(static_cast<std::size_t>(count), frame);
}

// maze_1 with the walls changed by the test.
MazeGrid with_walls(const MazeGrid& maze, const std::string& maze_id, const std::function<void(Json&)>& change) {
  Json fields = maze.to_json();
  fields["maze_id"] = maze_id;
  change(fields["walls"]);
  return MazeGrid::from_json(fields);
}

Json& flags_of(Json& walls, Cell cell) {
  return walls.at(static_cast<std::size_t>(cell.row)).at(static_cast<std::size_t>(cell.col));
}

void toggle(Json& walls, Cell cell, int flag) { flags_of(walls, cell) = flags_of(walls, cell).get<int>() ^ flag; }

bool is_open(Json& walls, Cell cell, int flag) { return (flags_of(walls, cell).get<int>() & flag) == 0; }

// The E wall of (3, 3) moved: a layout that is in no maze file.
MazeGrid moved_wall_maze() {
  return with_walls(maze_1(), "moved", [](Json& walls) {
    toggle(walls, Cell{3, 3}, kWallEast);
    toggle(walls, Cell{3, 4}, kWallWest);
  });
}

// The exit cell (front-right corner, so only its N and W sides can be open) closed on every side: a valid maze in which
// no other cell reaches the exit.
MazeGrid closed_exit_maze() {
  const Cell exit = maze_1().exit_cell();
  return with_walls(maze_1(), "closed-exit", [exit](Json& walls) {
    if (is_open(walls, exit, kWallNorth)) {
      toggle(walls, exit, kWallNorth);
      toggle(walls, Cell{exit.row + 1, exit.col}, kWallSouth);
    }
    if (is_open(walls, exit, kWallWest)) {
      toggle(walls, exit, kWallWest);
      toggle(walls, Cell{exit.row, exit.col - 1}, kWallEast);
    }
  });
}

cv::Mat ball_frame(const MazeGrid& maze = maze_1()) { return frame_of(maze, centre_of(maze, kBallCell)); }

std::vector<std::string> strings_of(const std::vector<Json>& messages, const std::string& field) {
  std::vector<std::string> values;
  for (const Json& message : messages) {
    values.push_back(message.at(field).is_null() ? "null" : message.at(field).get<std::string>());
  }
  return values;
}

std::vector<std::int64_t> seqs_of(const std::vector<Json>& messages, const std::string& field = "seq") {
  std::vector<std::int64_t> values;
  for (const Json& message : messages) {
    values.push_back(message.at(field).get<std::int64_t>());
  }
  return values;
}

using Reply = std::pair<std::string, std::optional<std::string>>;
const std::optional<std::string> kNull;

// (state, reason, maze_id) of every vision/edit_state, without the 1 Hz repeats.
std::vector<std::string> edit_states() {
  std::vector<std::string> states;
  for (const Json& message : NodeRig::messages(topics::kVisionEditState)) {
    const std::string state = message.at("state").get<std::string>() + "/" + message.at("reason").dump() + "/" +
                              message.at("maze_id").dump();
    if (states.empty() || states.back() != state) {
      states.push_back(state);
    }
  }
  return states;
}

const Json& spec_entry(const Json& spec, const std::string& name) {
  for (const Json& entry : spec.at("variables")) {
    if (entry.at("name") == name) {
      return entry;
    }
  }
  static const Json none = nullptr;
  return none;
}

// ------------------------------------------------------------ start, camera, status

TEST(VisionNode, TheSpecTheStatusAndTheFirstEditStateArePublishedAtStart) {
  NodeRig rig;
  rig.run_until(0.1);
  EXPECT_FALSE(NodeRig::messages(topics::variables_spec(kConfigKey)).empty());
  const std::vector<Json> status = NodeRig::messages(topics::kVisionStatus);
  ASSERT_FALSE(status.empty());
  EXPECT_FALSE(status.front().at("is_calibrated").get<bool>());
  EXPECT_FALSE(status.front().at("is_camera_ok").get<bool>());
  EXPECT_TRUE(status.front().at("maze_match") == "none");
  const std::vector<Json> edit = NodeRig::messages(topics::kVisionEditState);
  ASSERT_FALSE(edit.empty());
  EXPECT_TRUE(edit.front().at("state") == "occluded");
  EXPECT_TRUE(edit.front().at("reason") == "markers_hidden");
  EXPECT_TRUE(edit.front().at("maze_id").is_null());
  EXPECT_TRUE(edit.front().at("game_id").is_null());
}

TEST(VisionNode, TheCameraOfTheStartIsOpenedAndALostOneIsRetriedEverySecond) {
  VisionNodeOptions options;
  options.camera_index = 2;
  NodeRig rig(options);
  rig.run_until(2.5);
  EXPECT_GE(rig.opened_cameras.size(), 3U);  // at the start, after 1 s and after 2 s
  EXPECT_LE(rig.opened_cameras.size(), 4U);
  for (const int index : rig.opened_cameras) {
    EXPECT_EQ(index, 2);
  }
  for (const Json& status : NodeRig::messages(topics::kVisionStatus)) {
    EXPECT_FALSE(status.at("is_camera_ok").get<bool>());
  }
}

// Opening a camera takes about 5 s with DirectShow. Counted from its start, the next try came at once, so the camera was
// closed before its first frame, without end.
TEST(VisionNode, ACameraThatOpensSlowlyIsNotOpenedAgainBeforeTheRetryPeriod) {
  constexpr double kOpeningS = 5.0;
  std::vector<double> begun_s;
  std::vector<double> opened_s;
  NodeRig rig;
  rig.options().open_camera = [&](int, const CameraSettings&) -> std::unique_ptr<Camera> {
    begun_s.push_back(now_s());
    fakes::advance_s(kOpeningS);
    opened_s.push_back(now_s());
    return nullptr;
  };
  rig.run_until(3.0 * kOpeningS);
  ASSERT_GE(begun_s.size(), 2U);
  for (std::size_t i = 1; i < begun_s.size(); ++i) {
    EXPECT_GE(begun_s[i] - opened_s[i - 1], kCameraRetryPeriodS);
  }
}

// Review of #455: a camera that is open but slow to start keeps its time for the first frame, and is then tried again.
TEST(VisionNode, AnOpenCameraIsGivenTimeForItsFirstFrame) {
  class SilentCamera final : public Camera {
   public:
    bool grab() override { return false; }
    bool retrieve(cv::Mat&) override { return false; }
    void set_exposure(double, double) override {}
  };
  std::vector<double> opened_s;
  NodeRig rig;
  rig.options().open_camera = [&](int, const CameraSettings&) -> std::unique_ptr<Camera> {
    opened_s.push_back(now_s());
    return std::make_unique<SilentCamera>();
  };
  rig.run_until(2.5 * kFirstFrameTimeoutS);
  ASSERT_GE(opened_s.size(), 2U);
  for (std::size_t i = 1; i < opened_s.size(); ++i) {
    EXPECT_GE(opened_s[i] - opened_s[i - 1], kFirstFrameTimeoutS);
  }
}

TEST(VisionNode, TheStatusShowsAWorkingCameraTheCalibrationAndTheMarkers) {
  NodeRig rig;
  rig.frames_from(0.0, repeated(frame_of(maze_1()), 40));
  rig.run_until(1.05);
  const Json status = NodeRig::messages(topics::kVisionStatus).back();
  EXPECT_TRUE(status.at("is_camera_ok").get<bool>());
  EXPECT_NEAR(status.at("fps_hz").get<double>(), 30.0, 2.0);
  EXPECT_NEAR(status.at("frame_age_ms").get<double>(), kArrivalDelayMs, kFrameAgeToleranceMs);
  EXPECT_TRUE(status.at("is_calibrated").get<bool>());
  EXPECT_TRUE(status.at("markers_found") == kMarkerCount);
  // IF-04: "Vision also runs it once by itself at start-up": no command was sent.
  EXPECT_GT(status.at("reprojection_error_mm").get<double>(), 0.0);
}

TEST(VisionNode, NoStartUpCalibrationWhileTheMarkersAreMissing) {
  NodeRig rig;
  rig.frames_from(0.0, repeated(grey_frame(), 40));
  rig.run_until(1.05);
  const Json status = NodeRig::messages(topics::kVisionStatus).back();
  EXPECT_FALSE(status.at("is_calibrated").get<bool>());
  EXPECT_TRUE(status.at("reprojection_error_mm").get<double>() == 0.0);
}

TEST(VisionNode, TheNodeStopsAtTheEndOfAClip) {
  NodeRig rig;
  rig.options().clip_dir = rig.folder() / "clip";
  write_clip(*rig.options().clip_dir, repeated(ball_frame(), 3), 30.0);
  rig.run_until(60.0);  // stops long before by itself
  EXPECT_LT(now_s() - fakes::kStartTimeS, 1.0);
  EXPECT_EQ(NodeRig::messages(topics::kVisionBall).size(), 3U);
  EXPECT_TRUE(rig.opened_cameras.empty());
}

TEST(VisionNode, AClipThatCannotBeOpenedEndsTheStart) {
  VisionNodeOptions options;
  options.clip_dir = std::filesystem::path("no-such-clip");
  NodeRig rig(options);
  EXPECT_THROW(rig.start(), std::runtime_error);
}

// ------------------------------------------------------------ cs/variables/vision

TEST(VisionNode, AVariablesChangeIsRepublishedAndAnsweredDone) {
  NodeRig rig;
  rig.variables_at(0.1, Json{{"lost_timeout_ms", 300}, {"request_id", "v1"}});
  rig.run_until(0.2);
  const Json entry = spec_entry(NodeRig::messages(topics::variables_spec(kConfigKey)).back(), "lost_timeout_ms");
  EXPECT_TRUE(entry.at("value") == 300);
  EXPECT_EQ(NodeRig::replies("v1"), (std::vector<Reply>{{"done", kNull}}));
}

TEST(VisionNode, AValueOutsideItsRangeIsLimitedAndTheReplySaysSo) {
  NodeRig rig;
  rig.start();
  rig.node().on_variables(Json{{"lost_timeout_ms", 999999}, {"request_id", "v2"}});
  const Json entry = spec_entry(NodeRig::messages(topics::variables_spec(kConfigKey)).back(), "lost_timeout_ms");
  EXPECT_TRUE(entry.at("value") == entry.at("max"));
  const std::vector<Reply> replies = NodeRig::replies("v2");
  ASSERT_EQ(replies.size(), 1U);
  EXPECT_EQ(replies[0].first, "done");
  EXPECT_NE(replies[0].second.value_or("").find("lost_timeout_ms"), std::string::npos);
}

TEST(VisionNode, AValueOfTheWrongTypeRejectsTheWholeMessage) {
  NodeRig rig;
  rig.start();
  const std::size_t spec_count = NodeRig::messages(topics::variables_spec(kConfigKey)).size();
  rig.node().on_variables(Json{{"gain", 10}, {"lost_timeout_ms", "long"}, {"request_id", "v3"}});
  const std::vector<Reply> replies = NodeRig::replies("v3");
  ASSERT_EQ(replies.size(), 1U);
  EXPECT_EQ(replies[0].first, "rejected");
  EXPECT_TRUE(rig.variables.get("gain") == 0);
  EXPECT_EQ(NodeRig::messages(topics::variables_spec(kConfigKey)).size(), spec_count);
}

TEST(VisionNode, TheCameraIndexIsSetAtStartAndNeverChangedLive) {
  VisionNodeOptions options;
  options.camera_index = 2;
  NodeRig rig(options);
  rig.start();
  // The real bus already drops this message (the schema no longer has the name); the node must ignore it too.
  rig.node().on_variables(Json{{"camera_index", 1}});
  EXPECT_TRUE(spec_entry(NodeRig::messages(topics::variables_spec(kConfigKey)).back(), "camera_index").is_null());
  EXPECT_EQ(rig.opened_cameras, std::vector<int>{2});
}

TEST(VisionNode, AnAcceptedChangeIsSavedToTheVariablesFile) {
  NodeRig rig;
  const std::filesystem::path variables_file = rig.folder() / "variables.json";
  rig.options().variables_file = variables_file;
  rig.start();
  rig.node().on_variables(Json{{"gain", "high"}});
  EXPECT_FALSE(std::filesystem::exists(variables_file));  // nothing is saved for a rejected change
  rig.node().on_variables(Json{{"gain", 10}});
  VisionVariables saved;
  EXPECT_FALSE(load_variables_file(variables_file, saved));
  EXPECT_TRUE(saved.get("gain") == 10);
}

// ------------------------------------------------------------ commands and their replies

TEST(VisionNode, ReadMazeIsRejectedWhilePlaying) {
  NodeRig rig;
  rig.game_state_at(0.0, msg::State::kPlaying);
  rig.frames_from(0.0, repeated(ball_frame(), 15));
  rig.command_at(0.1, msg::Command::kReadMaze, "r1");
  rig.run_until(kAfterAScanS);
  EXPECT_EQ(NodeRig::replies("r1"), (std::vector<Reply>{{"rejected", "wrong_state"}}));
  EXPECT_TRUE(NodeRig::messages(topics::kVisionMaze).empty());
}

TEST(VisionNode, ACommandWithoutAFrameYetIsRejected) {
  NodeRig rig;
  rig.command_at(0.1, msg::Command::kReadMaze, "r1");
  rig.command_at(0.1, msg::Command::kCalibrateCamera, "c1");
  rig.run_until(0.2);
  EXPECT_EQ(NodeRig::replies("r1"), (std::vector<Reply>{{"rejected", "no_frame"}}));
  EXPECT_EQ(NodeRig::replies("c1"), (std::vector<Reply>{{"rejected", "no_frame"}}));
}

TEST(VisionNode, ReadMazeWithoutAGameStatePublishesTheMazeFileAndAnswersDone) {
  NodeRig rig;
  rig.frames_from(0.0, repeated(ball_frame(), 40));
  rig.command_at(0.1, msg::Command::kReadMaze, "r1");
  rig.run_until(1.05);
  EXPECT_EQ(NodeRig::replies("r1"), (std::vector<Reply>{{"accepted", kNull}, {"done", kNull}}));
  const std::vector<Json> mazes = NodeRig::messages(topics::kVisionMaze);
  ASSERT_EQ(mazes.size(), 1U);
  EXPECT_TRUE(mazes[0].at("maze_id") == maze_1().maze_id());
  EXPECT_TRUE(mazes[0].at("source") == "file_checked");
  EXPECT_TRUE(mazes[0].at("walls") == maze_1().to_json().at("walls"));
  EXPECT_TRUE(mazes[0].at("target_cell").is_null());
  const std::vector<Json> maps = NodeRig::messages(topics::kPlanDistanceMap);
  ASSERT_EQ(maps.size(), 1U);
  EXPECT_TRUE(maps[0].at("maze_id") == maze_1().maze_id());
  EXPECT_TRUE(maps[0].at("steps") == Json(build_distance_map(maze_1())));
  EXPECT_TRUE(NodeRig::messages(topics::kVisionStatus).back().at("maze_match") == maze_1().maze_id());
}

TEST(VisionNode, ASecondReadMazeRestartsTheScanAndBothAreAnsweredAtItsEnd) {
  NodeRig rig;
  rig.frames_from(0.0, repeated(ball_frame(), 15));
  rig.command_at(0.1, msg::Command::kReadMaze, "r1");
  rig.command_at(0.15, msg::Command::kReadMaze, "r2");  // after the first frame of the scan
  rig.run_until(kAfterAScanS);
  EXPECT_EQ(NodeRig::replies("r1"), (std::vector<Reply>{{"accepted", kNull}, {"done", kNull}}));
  EXPECT_EQ(NodeRig::replies("r2"), (std::vector<Reply>{{"accepted", kNull}, {"done", kNull}}));
  EXPECT_EQ(NodeRig::messages(topics::kVisionMaze).size(), 1U);
}

TEST(VisionNode, AFailedScanIsAnsweredWithItsReasonAndPublishesNoMaze) {
  NodeRig rig;
  rig.frames_from(0.0, repeated(frame_of(maze_1(), maze_1().exit_mm()), 15));
  rig.command_at(0.1, msg::Command::kReadMaze, "r1");
  rig.run_until(kAfterAScanS);
  EXPECT_EQ(NodeRig::replies("r1"), (std::vector<Reply>{{"accepted", kNull}, {"failed", "exit_hidden"}}));
  EXPECT_TRUE(NodeRig::messages(topics::kVisionMaze).empty());
  EXPECT_TRUE(NodeRig::messages(topics::kPlanDistanceMap).empty());
  EXPECT_EQ(edit_states().back(), "occluded/\"exit_hidden\"/null");
}

TEST(VisionNode, AScanDuringWhichTheCameraIsLostFailsWithCameraLost) {
  NodeRig rig;
  const double end_s = rig.frames_from(0.0, repeated(ball_frame(), 6));
  rig.command_at(end_s, msg::Command::kReadMaze, "r1");  // after the last frame: the scan never gets one
  rig.run_until(end_s + kCameraLostTimeoutS + 0.2);
  EXPECT_EQ(NodeRig::replies("r1"), (std::vector<Reply>{{"accepted", kNull}, {"failed", "camera_lost"}}));
  EXPECT_EQ(edit_states().back(), "occluded/\"markers_hidden\"/null");
}

TEST(VisionNode, CalibrateCameraIsAnsweredDoneOrFailedWithTheCalibratorsText) {
  NodeRig rig;
  rig.frames_from(0.0, repeated(frame_of(maze_1()), 3));
  rig.command_at(0.15, msg::Command::kCalibrateCamera, "c1");
  rig.frame_at(0.2, grey_frame());
  rig.command_at(0.25, msg::Command::kCalibrateCamera, "c2");
  rig.run_until(0.3);
  EXPECT_EQ(NodeRig::replies("c1"), (std::vector<Reply>{{"accepted", kNull}, {"done", kNull}}));
  const std::vector<Reply> failed = NodeRig::replies("c2");
  ASSERT_EQ(failed.size(), 2U);
  EXPECT_EQ(failed[1].first, "failed");
  EXPECT_FALSE(failed[1].second.value_or("").empty());
}

TEST(VisionNode, ACommandWithoutARequestIdIsCarriedOutWithoutAReply) {
  NodeRig rig;
  rig.frames_from(0.0, repeated(ball_frame(), 15));
  rig.command_at(0.1, msg::Command::kReadMaze, std::nullopt);
  rig.run_until(kAfterAScanS);
  EXPECT_TRUE(NodeRig::messages(topics::sys_reply(kProgramId)).empty());
  EXPECT_EQ(NodeRig::messages(topics::kVisionMaze).size(), 1U);
}

// ------------------------------------------------------------ vision/ball and plan/route

TEST(VisionNode, TheBallIsPublishedForEveryFrame) {
  NodeRig rig;
  rig.frames_from(0.0, repeated(ball_frame(), 3));
  rig.run_until(0.2);
  const std::vector<Json> balls = NodeRig::messages(topics::kVisionBall);
  EXPECT_EQ(seqs_of(balls), (std::vector<std::int64_t>{0, 1, 2}));
  const BoardPoint expected = centre_of(maze_1(), kBallCell);
  for (const Json& ball : balls) {  // also the first one: the markers and the ball are found in the same frame
    EXPECT_NEAR(ball.at("x_mm").get<double>(), expected.x_mm, kPositionToleranceMm);
    EXPECT_NEAR(ball.at("y_mm").get<double>(), expected.y_mm, kPositionToleranceMm);
    EXPECT_NEAR(ball.at("meas_x_mm").get<double>(), expected.x_mm, kPositionToleranceMm);
    EXPECT_TRUE(ball.at("is_visible").get<bool>());
    EXPECT_FALSE(ball.at("is_predicted").get<bool>());
    EXPECT_FALSE(ball.at("is_on_exit").get<bool>());
    EXPECT_NEAR(ball.at("frame_age_ms").get<double>(), kArrivalDelayMs, kFrameAgeToleranceMs);
  }
}

TEST(VisionNode, TheBallIsNotPublishedUntilTheMarkersHaveBeenSeenOnce) {
  // IF-04. After that it is published for every frame, also when the markers are hidden for a long time.
  NodeRig rig;
  std::vector<cv::Mat> frames{grey_frame(), grey_frame(), ball_frame()};
  const std::vector<cv::Mat> hidden_for_long = repeated(grey_frame(), kLastHomographyHoldFrames + 2);
  frames.insert(frames.end(), hidden_for_long.begin(), hidden_for_long.end());
  const double end_s = rig.frames_from(0.0, frames);
  rig.run_until(end_s);
  EXPECT_EQ(NodeRig::messages(topics::kVisionBall).size(), 1 + hidden_for_long.size());
}

TEST(VisionNode, NoRouteIsPublishedWithoutAMaze) {
  NodeRig rig;
  rig.frames_from(0.0, repeated(ball_frame(), 2));
  rig.run_until(0.2);
  EXPECT_EQ(NodeRig::messages(topics::kVisionBall).size(), 2U);
  EXPECT_TRUE(NodeRig::messages(topics::kPlanRoute).empty());
}

TEST(VisionNode, TheRouteAnswersEveryBallMessageFromTheFrameOfTheScanOn) {
  NodeRig rig;
  rig.frames_from(0.0, repeated(ball_frame(), 12));
  rig.command_at(0.1, msg::Command::kReadMaze, "r1");
  rig.run_until(kAfterAScanS);
  const std::vector<Json> balls = NodeRig::messages(topics::kVisionBall);
  const std::vector<Json> routes = NodeRig::messages(topics::kPlanRoute);
  ASSERT_FALSE(routes.empty());
  const std::vector<std::int64_t> ball_seqs = seqs_of(balls);
  // the scan needs two frames: the routes start with the second one and answer every ball message after it
  EXPECT_EQ(seqs_of(routes, "ball_seq"),
            std::vector<std::int64_t>(ball_seqs.end() - static_cast<std::ptrdiff_t>(routes.size()), ball_seqs.end()));
  for (const Json& route : routes) {
    EXPECT_TRUE(route.at("maze_id") == maze_1().maze_id());
    EXPECT_TRUE(route.at("status") == "valid");
    EXPECT_TRUE(route.at("ball_cell") == (Json{{"row", kBallCell.row}, {"col", kBallCell.col}}));
    EXPECT_TRUE(route.at("target_cell").is_null());
    EXPECT_FALSE(route.at("target_points_mm").empty());
  }
}

TEST(VisionNode, TheRouteIsInvalidWhileTheBallIsNotVisible) {
  NodeRig rig;
  rig.frames_from(0.0, repeated(frame_of(maze_1()), 12));
  rig.command_at(0.1, msg::Command::kReadMaze, "r1");
  rig.run_until(kAfterAScanS);
  const std::vector<Json> routes = NodeRig::messages(topics::kPlanRoute);
  ASSERT_FALSE(routes.empty());
  for (const Json& route : routes) {
    EXPECT_TRUE(route.at("status") == "invalid");
    EXPECT_TRUE(route.at("ball_cell").is_null());
    EXPECT_TRUE(route.at("target_points_mm").empty());
    EXPECT_TRUE(route.at("distance_to_exit_cells").is_null());
  }
}

TEST(VisionNode, AChangedLayoutGivesTheNewMazeIdOnBothTopicsAndTheRoutes) {
  NodeRig rig;
  const double first_end_s = rig.frames_from(0.0, repeated(ball_frame(), 10));
  rig.frames_from(first_end_s, repeated(ball_frame(moved_wall_maze()), 10));
  rig.command_at(0.1, msg::Command::kReadMaze, "r1");
  rig.command_at(first_end_s + 0.1, msg::Command::kReadMaze, "r2");
  rig.run_until(first_end_s + kAfterAScanS);
  const std::vector<std::string> maze_ids = strings_of(NodeRig::messages(topics::kVisionMaze), "maze_id");
  ASSERT_EQ(maze_ids.size(), 2U);
  EXPECT_EQ(maze_ids[0], maze_1().maze_id());
  EXPECT_EQ(maze_ids[1].rfind("scan-", 0), 0U);
  EXPECT_EQ(strings_of(NodeRig::messages(topics::kVisionMaze), "source"),
            (std::vector<std::string>{"file_checked", "scan"}));
  EXPECT_EQ(strings_of(NodeRig::messages(topics::kPlanDistanceMap), "maze_id"), maze_ids);
  const std::vector<std::string> route_ids = strings_of(NodeRig::messages(topics::kPlanRoute), "maze_id");
  EXPECT_EQ(route_ids.front(), maze_ids[0]);
  EXPECT_EQ(route_ids.back(), maze_ids[1]);
}

TEST(VisionNode, AFailedScanStopsTheRoutesOfTheOldMaze) {
  // C-R8: after a failed scan no route of the old maze_id is published.
  NodeRig rig;
  const double first_end_s = rig.frames_from(0.0, repeated(ball_frame(), 10));
  rig.frames_from(first_end_s, repeated(frame_of(maze_1(), maze_1().exit_mm()), 10));
  rig.command_at(0.1, msg::Command::kReadMaze, "r1");
  rig.command_at(first_end_s + 0.1, msg::Command::kReadMaze, "r2");
  rig.run_until(first_end_s + kAfterAScanS);
  EXPECT_EQ(NodeRig::replies("r2").back().first, "failed");
  const std::vector<Json> balls = NodeRig::messages(topics::kVisionBall);
  const std::vector<Json> routes = NodeRig::messages(topics::kPlanRoute);
  ASSERT_FALSE(routes.empty());
  EXPECT_LT(routes.back().at("ball_seq").get<std::int64_t>(), balls.back().at("seq").get<std::int64_t>() - 2);
  EXPECT_EQ(balls.size(), 20U);  // the ball goes on: only the routes stop
}

TEST(VisionNode, AMazeWithoutAPathIsPublishedClearWithNoPathAndItsRouteIsNoPath) {
  NodeRig rig;
  rig.frames_from(0.0, repeated(ball_frame(closed_exit_maze()), 12));
  rig.command_at(0.1, msg::Command::kReadMaze, "r1");
  rig.run_until(kAfterAScanS);
  EXPECT_EQ(NodeRig::replies("r1").back(), (Reply{"done", kNull}));  // published: the command took effect
  const std::vector<Json> mazes = NodeRig::messages(topics::kVisionMaze);
  ASSERT_EQ(mazes.size(), 1U);
  EXPECT_TRUE(mazes[0].at("source") == "scan");
  for (const Json& route : NodeRig::messages(topics::kPlanRoute)) {
    EXPECT_TRUE(route.at("status") == "no_path");
  }
  EXPECT_EQ(edit_states().back(), "clear/\"no_path\"/" + mazes[0].at("maze_id").dump());
}

TEST(VisionNode, TheBallOnTheExitMarkerIsOnExitOnlyWhileAValidMazeExists) {
  NodeRig rig;
  const double first_end_s = rig.frames_from(0.0, repeated(ball_frame(), 10));
  rig.frames_from(first_end_s, repeated(frame_of(maze_1(), maze_1().exit_mm()), 12));
  rig.command_at(0.1, msg::Command::kReadMaze, "r1");
  rig.command_at(first_end_s + 0.2, msg::Command::kReadMaze, "r2");  // fails: the ball hides the exit
  rig.run_until(first_end_s + kAfterAScanS);
  std::vector<bool> is_on_exit;
  for (const Json& ball : NodeRig::messages(topics::kVisionBall)) {
    is_on_exit.push_back(ball.at("is_on_exit").get<bool>());
  }
  ASSERT_EQ(is_on_exit.size(), 22U);
  EXPECT_FALSE(is_on_exit[9]);                             // not on the exit yet
  EXPECT_TRUE(is_on_exit[12]);                             // on the exit with the maze of the first scan
  EXPECT_FALSE(is_on_exit.back());                         // the failed scan ends it
}

TEST(VisionNode, WithoutAMazeTheBallIsNeverOnExitAndThereAreNoEvents) {
  NodeRig rig;
  rig.frames_from(0.0, repeated(frame_of(maze_1(), maze_1().exit_mm()), 3));
  rig.run_until(0.2);
  for (const Json& ball : NodeRig::messages(topics::kVisionBall)) {
    EXPECT_FALSE(ball.at("is_on_exit").get<bool>());
  }
  EXPECT_TRUE(NodeRig::messages(topics::kVisionEvent).empty());
}

// ------------------------------------------------------------ a lost camera (C.8)

TEST(VisionNode, ALostCameraKeepsPublishingTheBallAsNotVisible) {
  NodeRig rig;
  const double end_s = rig.frames_from(0.0, repeated(ball_frame(), 9));
  rig.command_at(0.1, msg::Command::kReadMaze, "r1");
  const double time_as_lost_s = 0.5;
  rig.run_until(end_s + kCameraLostTimeoutS + time_as_lost_s);
  const std::vector<Json> balls = NodeRig::messages(topics::kVisionBall);
  const std::vector<Json> lost(balls.begin() + 9, balls.end());
  const double expected_count = time_as_lost_s / kLostCameraBallPeriodS;
  EXPECT_GT(static_cast<double>(lost.size()), 0.8 * expected_count);
  EXPECT_LT(static_cast<double>(lost.size()), 1.2 * expected_count);
  const BoardPoint last_seen = centre_of(maze_1(), kBallCell);
  for (const Json& ball : lost) {  // at rest, where it was seen last
    EXPECT_NEAR(ball.at("x_mm").get<double>(), last_seen.x_mm, kPositionToleranceMm);
    EXPECT_NEAR(ball.at("y_mm").get<double>(), last_seen.y_mm, kPositionToleranceMm);
    EXPECT_TRUE(ball.at("vx_mm_s") == 0.0);
    EXPECT_TRUE(ball.at("vy_mm_s") == 0.0);
    EXPECT_TRUE(ball.at("meas_x_mm").is_null());
    EXPECT_FALSE(ball.at("is_visible").get<bool>());
    EXPECT_FALSE(ball.at("is_predicted").get<bool>());
    EXPECT_FALSE(ball.at("is_on_exit").get<bool>());
    EXPECT_TRUE(ball.at("frame_age_ms") == kNoFrameAgeMs);
  }
  const std::vector<Json> routes = NodeRig::messages(topics::kPlanRoute);
  ASSERT_GE(routes.size(), lost.size());
  EXPECT_EQ(seqs_of(routes, "ball_seq").back(), seqs_of(balls).back());
  EXPECT_TRUE(routes.back().at("status") == "invalid");
}

TEST(VisionNode, ALostCameraPublishesNoBallBeforeTheMarkersWereSeen) {
  for (const int frame_count : {0, 2}) {
    NodeRig rig;
    rig.frames_from(0.0, repeated(grey_frame(), frame_count));
    rig.run_until(kCameraLostTimeoutS + 0.3);
    EXPECT_TRUE(NodeRig::messages(topics::kVisionBall).empty()) << frame_count;
  }
}

TEST(VisionNode, TheBallIsVisibleAgainWhenALostCameraComesBack) {
  NodeRig rig;
  rig.frames_from(0.0, repeated(ball_frame(), 3));
  const double back_s = 0.1 + kCameraLostTimeoutS + 0.4;
  rig.frames_from(back_s, repeated(ball_frame(), 3));
  rig.run_until(back_s + 0.1);
  const std::vector<Json> balls = NodeRig::messages(topics::kVisionBall);
  ASSERT_GT(balls.size(), 6U);
  std::vector<bool> is_visible;
  for (const Json& ball : balls) {
    is_visible.push_back(ball.at("is_visible").get<bool>());
  }
  EXPECT_TRUE(is_visible[0] && is_visible[1] && is_visible[2]);
  EXPECT_FALSE(is_visible[3]);
  EXPECT_TRUE(is_visible.back());
  std::vector<std::int64_t> expected_seqs(balls.size());
  for (std::size_t i = 0; i < expected_seqs.size(); ++i) {
    expected_seqs[i] = static_cast<std::int64_t>(i);
  }
  EXPECT_EQ(seqs_of(balls), expected_seqs);
}

// ------------------------------------------------------------ the search for a lost camera (#444)

// The laptop's webcam: a red spot that looks like the ball, but no markers.
cv::Mat webcam_frame() {
  cv::Mat frame = grey_frame();
  cv::circle(frame, {frame.cols / 2, frame.rows / 2}, 10, cv::Scalar(0, 0, 220), cv::FILLED);
  return frame;
}

// Frames from t_s on for duration_s; the time after the last one.
double frames_for(NodeRig& rig, double t_s, double duration_s, const cv::Mat& frame) {
  return rig.frames_from(t_s, repeated(frame, static_cast<int>(duration_s / kFramePeriodS)));
}

TEST(VisionNode, ALostCameraIsSearchedAndAnotherCameraIsNeverUsed) {
  NodeRig rig;
  rig.options().camera_index = 0;
  rig.publish_images();
  const double lost_s = rig.frames_from(0.0, repeated(ball_frame(), 6));
  // The webcam now has index 0. It gives frames until Vision goes on to the next camera, and longer.
  const double webcam_s = lost_s + kCameraLostTimeoutS + 0.2;
  const double webcam_end_s = frames_for(rig, webcam_s, kMarkerSearchTimeoutS, webcam_frame());
  std::size_t images_before = 0;
  rig.at(webcam_s - 0.01, [&] { images_before = rig.images.size(); });
  rig.run_until(webcam_end_s + 0.2);

  EXPECT_EQ(rig.opened_cameras.front(), 0);
  EXPECT_EQ(rig.opened_cameras.back(), 1);
  EXPECT_EQ(rig.images.size(), images_before);
  EXPECT_GT(images_before, 0U);
  const std::vector<Json> balls = NodeRig::messages(topics::kVisionBall);
  for (std::size_t i = 6; i < balls.size(); ++i) {
    EXPECT_FALSE(balls[i].at("is_visible").get<bool>());
    EXPECT_TRUE(balls[i].at("meas_x_mm").is_null());
  }
  EXPECT_FALSE(NodeRig::messages(topics::kVisionStatus).back().at("is_camera_ok").get<bool>());
}

TEST(VisionNode, TheCameraThatSeesTheMarkersIsUsedAgainWithAnotherIndex) {
  NodeRig rig;
  const double lost_s = rig.frames_from(0.0, repeated(ball_frame(), 6));
  const double webcam_s = lost_s + kCameraLostTimeoutS + 0.2;
  const double webcam_end_s = frames_for(rig, webcam_s, kMarkerSearchTimeoutS, webcam_frame());
  const double back_s = webcam_end_s + 0.3;  // camera 1 has been opened by now
  const double end_s = frames_for(rig, back_s, 1.5, ball_frame());
  rig.run_until(end_s);
  EXPECT_EQ(rig.opened_cameras.back(), 1);
  EXPECT_TRUE(NodeRig::messages(topics::kVisionStatus).back().at("is_camera_ok").get<bool>());
  EXPECT_TRUE(NodeRig::messages(topics::kVisionBall).back().at("is_visible").get<bool>());

  // Lost again: the search begins with the camera that worked last.
  const std::size_t opened_before = rig.opened_cameras.size();
  rig.run_until(end_s + kCameraLostTimeoutS + 0.2);
  ASSERT_GT(rig.opened_cameras.size(), opened_before);
  EXPECT_EQ(rig.opened_cameras[opened_before], 1);
}

TEST(VisionNode, HiddenMarkersDoNotStartASearch) {
  NodeRig rig;
  const double hidden_s = rig.frames_from(0.0, repeated(ball_frame(), 6));
  const double end_s = frames_for(rig, hidden_s, 2.0 * kMarkerSearchTimeoutS, grey_frame());
  rig.run_until(end_s);
  // Opened once or, as this rig has no camera to open, again before the first frame came; never another index.
  for (const int index : rig.opened_cameras) {
    EXPECT_EQ(index, 0);
  }
  EXPECT_LE(rig.opened_cameras.size(), 2U);
  EXPECT_TRUE(NodeRig::messages(topics::kVisionStatus).back().at("is_camera_ok").get<bool>());
}

// ------------------------------------------------------------ vision/edit_state (5.5)

TEST(VisionNode, ReadMazeShowsRescanningAndThenClearWithTheMazeId) {
  NodeRig rig;
  rig.frames_from(0.0, repeated(ball_frame(), 12));
  rig.command_at(0.1, msg::Command::kReadMaze, "r1");
  rig.run_until(kAfterAScanS);
  const std::vector<std::string> states = edit_states();
  ASSERT_GE(states.size(), 3U);
  EXPECT_EQ(states[0], "occluded/\"markers_hidden\"/null");
  EXPECT_EQ(states[1], "rescanning/null/null");
  EXPECT_EQ(states[2], "clear/null/\"" + maze_1().maze_id() + "\"");
}

TEST(VisionNode, TheEditStateCarriesTheGameIdOfTheGameState) {
  NodeRig rig;
  rig.game_state_at(0.0, msg::State::kPaused, "20261204-140500");
  rig.run_until(kEditStateRepeatS + 0.4);  // IF-04: the state is repeated every second
  EXPECT_TRUE(NodeRig::messages(topics::kVisionEditState).back().at("game_id") == "20261204-140500");
}

TEST(VisionNode, AHandStopsTheRoutesUntilTheAutomaticRescanIsValid) {
  // C.8: "Hand in the playfield -> ... routes stop until a new scan is valid." The rescan finds the same maze (no wall
  // moved), so the routes come back with the same maze_id.
  NodeRig rig;
  const VisionConfig& config = synthetic_config();
  cv::Mat hand_frame = frame_of(maze_1(), centre_of(maze_1(), kBallCell)).clone();
  hand_frame.setTo(cv::Scalar(150, 170, 200), polygon_mask(hand_polygons_mm(BoardPoint{40.0, -30.0}), config));
  double t_s = rig.frames_from(0.0, repeated(ball_frame(), 15));
  t_s = rig.frames_from(t_s, repeated(hand_frame, 10));
  const double hand_gone_s = t_s;
  rig.frames_from(t_s, repeated(ball_frame(), 90));
  rig.command_at(0.1, msg::Command::kReadMaze, "r1");
  rig.run_until(hand_gone_s + 3.0);
  const std::vector<std::string> states = edit_states();
  EXPECT_NE(std::find(states.begin(), states.end(), "hand_present/\"hand\"/\"" + maze_1().maze_id() + "\""),
            states.end());
  EXPECT_EQ(states.back(), "clear/null/\"" + maze_1().maze_id() + "\"");
  const std::vector<std::int64_t> route_seqs = seqs_of(NodeRig::messages(topics::kPlanRoute), "ball_seq");
  const std::vector<std::int64_t> ball_seqs = seqs_of(NodeRig::messages(topics::kVisionBall));
  EXPECT_LT(route_seqs.size(), ball_seqs.size() - 10);  // a gap while the hand was there and until the rescan
  EXPECT_EQ(route_seqs.back(), ball_seqs.back());
  EXPECT_EQ(strings_of(NodeRig::messages(topics::kVisionMaze), "maze_id"),
            (std::vector<std::string>{maze_1().maze_id(), maze_1().maze_id()}));
}

// ------------------------------------------------------------ set_target (IF-04, #375, #308)

const Cell kTarget{5, 2};
const Cell kOtherTarget{6, 5};
constexpr double kSetTargetS = 0.3;  // the read_maze at 0.1 s has ended

Json json_of(Cell cell) { return Json{{"row", cell.row}, {"col", cell.col}}; }

// The ball on the exit marker, so that a scan does not find the marker.
cv::Mat hidden_marker_frame(const MazeGrid& maze = maze_1()) { return frame_of(maze, maze.exit_mm()); }

MazeGrid with_exit_at(const MazeGrid& maze, Cell cell) {
  Json fields = maze.to_json();
  fields["exit_cell"] = json_of(cell);
  fields["exit_x_mm"] = centre_of(maze, cell).x_mm;
  fields["exit_y_mm"] = centre_of(maze, cell).y_mm;
  return MazeGrid::from_json(fields);
}

TEST(VisionNode, SetTargetPublishesTheSameMazeWithTheTargetAndPlansToIt) {
  NodeRig rig;
  rig.game_state_at(kSetTargetS - 0.01, msg::State::kReady);
  rig.frames_from(0.0, repeated(ball_frame(), 15));
  rig.command_at(0.1, msg::Command::kReadMaze, "r1");
  rig.set_target_at(kSetTargetS, kTarget, "t1");
  rig.run_until(kAfterAScanS);
  EXPECT_EQ(NodeRig::replies("t1"), (std::vector<Reply>{{"accepted", kNull}, {"done", kNull}}));
  const std::vector<Json> mazes = NodeRig::messages(topics::kVisionMaze);
  ASSERT_EQ(mazes.size(), 2U);
  EXPECT_TRUE(mazes[1].at("target_cell") == json_of(kTarget));
  for (const char* field : {"maze_id", "source", "walls", "start_cell", "exit_cell", "exit_x_mm", "exit_y_mm"}) {
    EXPECT_TRUE(mazes[1].at(field) == mazes[0].at(field)) << field;  // the exit fields still give the marker
  }
  const std::vector<Json> maps = NodeRig::messages(topics::kPlanDistanceMap);
  ASSERT_EQ(maps.size(), 2U);
  EXPECT_TRUE(maps[1].at("target_cell") == json_of(kTarget));
  EXPECT_TRUE(maps[1].at("maze_id") == mazes[0].at("maze_id"));
  // The expected steps: the same maze with its exit in the target cell.
  EXPECT_TRUE(maps[1].at("steps") == Json(build_distance_map(with_exit_at(maze_1(), kTarget))));
  const Json route = NodeRig::messages(topics::kPlanRoute).back();
  EXPECT_TRUE(route.at("target_cell") == json_of(kTarget));
  EXPECT_TRUE(route.at("status") == "valid");
  EXPECT_TRUE(route.at("distance_to_exit_cells") == maps[1].at("steps").at(kBallCell.row).at(kBallCell.col));
}

TEST(VisionNode, IsOnExitIsMeasuredFromTheSelectedTarget) {
  NodeRig rig;
  const double on_target_s = rig.frames_from(0.0, repeated(ball_frame(), 12));
  const cv::Mat on_target_frame = frame_of(maze_1(), centre_of(maze_1(), kTarget));
  const double on_marker_s = rig.frames_from(on_target_s, repeated(on_target_frame, 5));
  rig.frames_from(on_marker_s, repeated(hidden_marker_frame(), 5));
  rig.command_at(0.1, msg::Command::kReadMaze, "r1");
  rig.set_target_at(kSetTargetS, kTarget, "t1");
  rig.run_until(on_marker_s + 0.3);
  const std::vector<Json> balls = NodeRig::messages(topics::kVisionBall);
  ASSERT_EQ(balls.size(), 22U);
  EXPECT_FALSE(balls[11].at("is_on_exit").get<bool>());
  EXPECT_TRUE(balls[16].at("is_on_exit").get<bool>());
  EXPECT_FALSE(balls[21].at("is_on_exit").get<bool>());  // on the marker, which is not the target
}

TEST(VisionNode, SetTargetIsRejectedWithTheReasonsOfTheInterface) {
  const Cell start = maze_1().start_cell().value();
  NodeRig rig;
  rig.frames_from(0.0, repeated(ball_frame(), 15));
  rig.set_target_at(0.05, kTarget, "too-early");
  rig.command_at(0.1, msg::Command::kReadMaze, "r1");
  rig.set_target_at(kSetTargetS, Cell{maze_1().rows(), 0}, "outside");
  rig.set_target_at(kSetTargetS, start, "start");
  rig.game_state_at(kSetTargetS + 0.05, msg::State::kPlaying);
  rig.set_target_at(kSetTargetS + 0.06, kTarget, "playing");
  rig.run_until(kAfterAScanS);
  EXPECT_EQ(NodeRig::replies("too-early"), (std::vector<Reply>{{"rejected", "no_maze"}}));
  EXPECT_EQ(NodeRig::replies("outside"), (std::vector<Reply>{{"rejected", "outside_maze"}}));
  EXPECT_EQ(NodeRig::replies("start"), (std::vector<Reply>{{"rejected", "start_cell"}}));
  EXPECT_EQ(NodeRig::replies("playing"), (std::vector<Reply>{{"rejected", "wrong_state"}}));
  EXPECT_EQ(NodeRig::messages(topics::kVisionMaze).size(), 1U);  // nothing changed
  EXPECT_TRUE(NodeRig::messages(topics::kPlanRoute).back().at("target_cell").is_null());
}

TEST(VisionNode, NullAndTheCellOfTheMarkerBothGiveTheExitMarkerAsTheTarget) {
  for (const bool is_null : {true, false}) {
    NodeRig rig;
    rig.frames_from(0.0, repeated(ball_frame(), 15));
    rig.command_at(0.1, msg::Command::kReadMaze, "r1");
    rig.set_target_at(kSetTargetS, kTarget, "t1");
    if (is_null) {
      rig.clear_target_at(kSetTargetS + 0.1, "t2");
    } else {
      rig.set_target_at(kSetTargetS + 0.1, maze_1().exit_cell(), "t2");
    }
    rig.run_until(kAfterAScanS);
    EXPECT_EQ(NodeRig::replies("t2").back(), (Reply{"done", kNull}));
    EXPECT_TRUE(NodeRig::messages(topics::kVisionMaze).back().at("target_cell").is_null());
    EXPECT_TRUE(NodeRig::messages(topics::kPlanRoute).back().at("target_cell").is_null());
    const Json map = NodeRig::messages(topics::kPlanDistanceMap).back();
    EXPECT_TRUE(map.at("target_cell").is_null());
    EXPECT_TRUE(map.at("steps") == Json(build_distance_map(maze_1())));
  }
}

TEST(VisionNode, WithATargetTheScanDoesNotNeedTheMarkerAndTheExitFieldsFollowTheTarget) {
  NodeRig rig;
  const double hidden_s = rig.frames_from(0.0, repeated(ball_frame(), 12));
  rig.frames_from(hidden_s, repeated(hidden_marker_frame(), 25));
  rig.command_at(0.1, msg::Command::kReadMaze, "r1");
  rig.set_target_at(kSetTargetS, kTarget, "t1");
  rig.command_at(hidden_s + 0.1, msg::Command::kReadMaze, "r2");
  rig.clear_target_at(hidden_s + 0.3, "null");
  rig.set_target_at(hidden_s + 0.4, kOtherTarget, "t2");
  rig.set_target_at(hidden_s + 0.5, kOtherTarget, "again");  // exit_cell is the target now: it must not become null
  rig.run_until(hidden_s + 0.7);
  EXPECT_EQ(NodeRig::replies("r2").back(), (Reply{"done", kNull}));
  EXPECT_EQ(NodeRig::replies("null"), (std::vector<Reply>{{"rejected", "no_exit_marker"}}));
  const std::vector<Json> mazes = NodeRig::messages(topics::kVisionMaze);
  ASSERT_EQ(mazes.size(), 5U);  // r1, t1, r2, t2, again
  const std::vector<Cell> targets{kTarget, kOtherTarget, kOtherTarget};
  for (std::size_t i = 0; i < targets.size(); ++i) {
    const Json& maze = mazes[i + 2];
    EXPECT_TRUE(maze.at("maze_id") == maze_1().maze_id());
    EXPECT_TRUE(maze.at("target_cell") == json_of(targets[i]));
    EXPECT_TRUE(maze.at("exit_cell") == json_of(targets[i]));
    EXPECT_DOUBLE_EQ(maze.at("exit_x_mm").get<double>(), centre_of(maze_1(), targets[i]).x_mm);
    EXPECT_DOUBLE_EQ(maze.at("exit_y_mm").get<double>(), centre_of(maze_1(), targets[i]).y_mm);
    EXPECT_TRUE(maze.at("exit_radius_mm") == mazes[0].at("exit_radius_mm"));
  }
}

TEST(VisionNode, TheTargetIsKeptOnANewMazeId) {
  NodeRig rig;
  const double changed_s = rig.frames_from(0.0, repeated(ball_frame(), 12));
  rig.frames_from(changed_s, repeated(ball_frame(moved_wall_maze()), 12));
  rig.command_at(0.1, msg::Command::kReadMaze, "r1");
  rig.set_target_at(kSetTargetS, kTarget, "t1");
  rig.command_at(changed_s + 0.1, msg::Command::kReadMaze, "r2");
  rig.run_until(changed_s + kAfterAScanS);
  const Json maze = NodeRig::messages(topics::kVisionMaze).back();
  EXPECT_TRUE(maze.at("maze_id") != maze_1().maze_id());
  for (const std::string_view topic : {topics::kVisionMaze, topics::kPlanDistanceMap, topics::kPlanRoute}) {
    const Json message = NodeRig::messages(topic).back();
    EXPECT_TRUE(message.at("maze_id") == maze.at("maze_id")) << topic;
    EXPECT_TRUE(message.at("target_cell") == json_of(kTarget)) << topic;
  }
}

TEST(VisionNode, ATargetThatCannotBeReachedShowsNoPathInTheEditState) {
  NodeRig rig;
  const MazeGrid maze = closed_exit_maze();  // only its exit cell is cut off
  rig.frames_from(0.0, repeated(ball_frame(maze), 20));
  rig.command_at(0.1, msg::Command::kReadMaze, "r1");
  rig.set_target_at(kSetTargetS, kTarget, "t1");
  rig.clear_target_at(kSetTargetS + 0.15, "t2");
  rig.run_until(kSetTargetS + 0.3);
  const std::string maze_id = NodeRig::messages(topics::kVisionMaze).front().at("maze_id").dump();
  const std::vector<std::string> states = edit_states();
  ASSERT_GE(states.size(), 3U);
  EXPECT_EQ(std::vector<std::string>(states.end() - 3, states.end()),
            (std::vector<std::string>{"clear/\"no_path\"/" + maze_id, "clear/null/" + maze_id,
                                      "clear/\"no_path\"/" + maze_id}));
}

TEST(VisionNode, SetTargetDuringAnEditDoesNotStartTheRoutesAgain) {
  // C.8: the routes stop until a new scan is valid; that scan then plans to the new target.
  NodeRig rig;
  cv::Mat hand_frame = ball_frame().clone();
  hand_frame.setTo(cv::Scalar(150, 170, 200),
                   polygon_mask(hand_polygons_mm(BoardPoint{40.0, -30.0}), synthetic_config()));
  const double hand_s = rig.frames_from(0.0, repeated(ball_frame(), 15));
  const double hand_gone_s = rig.frames_from(hand_s, repeated(hand_frame, 20));
  rig.frames_from(hand_gone_s, repeated(ball_frame(), 90));
  rig.command_at(0.1, msg::Command::kReadMaze, "r1");
  rig.set_target_at(hand_gone_s - 0.1, kTarget, "t1");
  rig.run_until(hand_gone_s + 3.0);
  EXPECT_EQ(NodeRig::replies("t1").back(), (Reply{"done", kNull}));
  EXPECT_EQ(NodeRig::messages(topics::kVisionMaze).size(), 3U);       // the scan, set_target, the rescan
  EXPECT_EQ(NodeRig::messages(topics::kPlanDistanceMap).size(), 2U);  // the scan, the rescan
  bool is_edit_open = false;
  bool has_target_route = false;
  for (const fakes::PublishedMessage& published : fakes::published()) {
    if (published.topic == topics::kVisionEditState) {
      is_edit_open = published.message.at("state") == "hand_present";
    }
    if (published.topic == topics::kPlanRoute) {
      EXPECT_FALSE(is_edit_open);
      has_target_route = published.message.at("target_cell") == json_of(kTarget);
    }
  }
  EXPECT_TRUE(has_target_route);
}

// ------------------------------------------------------------ vision/image

// The overlay's wall colour after the JPEG compression: clearly more blue than red, unlike the white wall of the plate.
bool has_a_drawn_wall(const cv::Mat& image) {
  const Cell cell = Cell{0, 0};  // the outer W wall of the maze: every layout has it
  const BoardPoint centre = maze_1().cell_centre_mm(cell);
  const cv::Vec3d pixel = board_to_pixel_matrix(synthetic_config(), CameraPose{}) *
                          cv::Vec3d(centre.x_mm - maze_1().cell_size_mm() / 2.0, centre.y_mm, 1.0);
  const auto colour = image.at<cv::Vec3b>(static_cast<int>(std::lround(pixel[1])),
                                          static_cast<int>(std::lround(pixel[0])));
  return colour[0] - colour[2] > kDrawnWallBlueOverRed;
}

TEST(VisionNode, ImagesArePublishedAtImageRateHz) {
  NodeRig rig;
  rig.publish_images();
  rig.variables.apply(Json{{"image_rate_hz", 10}});
  rig.frames_from(0.0, repeated(ball_frame(), 45));  // 1.5 s
  rig.run_until(1.6);
  EXPECT_NEAR(static_cast<double>(rig.images.size()), 15.0, 1.0);
  EXPECT_EQ(rig.images.front().cols, kOverlayWidthPx);
  EXPECT_EQ(NodeRig::messages(topics::kVisionImage).size(), rig.images.size());
}

TEST(VisionNode, ImageRateHzZeroTurnsTheImagesOff) {
  NodeRig rig;
  rig.publish_images();
  rig.variables.apply(Json{{"image_rate_hz", 0}});
  rig.frames_from(0.0, repeated(ball_frame(), 10));
  rig.run_until(0.5);
  EXPECT_TRUE(rig.images.empty());
}

TEST(VisionNode, TheImageOfAFrameComesAfterItsBallAndRoute) {
  NodeRig rig;
  rig.publish_images();
  rig.variables.apply(Json{{"image_rate_hz", 15}});
  rig.frames_from(0.0, repeated(ball_frame(), 20));
  rig.command_at(0.1, msg::Command::kReadMaze, std::nullopt);
  rig.run_until(kAfterAScanS);
  // Every image follows the last message of its frame: the ball before the maze, the route from the scan on.
  bool has_route = false;
  std::string previous;
  for (const fakes::PublishedMessage& published : fakes::published()) {
    if (published.topic == topics::kPlanRoute) {
      has_route = true;
    }
    if (published.topic == topics::kVisionImage) {
      EXPECT_EQ(previous, has_route ? topics::kPlanRoute : topics::kVisionBall);
    }
    if (published.topic == topics::kPlanRoute || published.topic == topics::kVisionBall) {
      previous = published.topic;
    }
  }
  EXPECT_TRUE(has_route);
}

TEST(VisionNode, TheImagesShowTheMazeOfTheScan) {
  NodeRig rig;
  rig.publish_images();
  rig.frames_from(0.0, repeated(ball_frame(), 20));
  rig.command_at(0.1, msg::Command::kReadMaze, std::nullopt);
  rig.run_until(kAfterAScanS);
  ASSERT_GE(rig.images.size(), 2U);
  EXPECT_FALSE(has_a_drawn_wall(rig.images.front()));
  EXPECT_TRUE(has_a_drawn_wall(rig.images.back()));
}

// ------------------------------------------------------------ has_path (ASSUMPTION #50)

DistanceMap steps_with(const MazeGrid& maze, int value) {
  return DistanceMap(static_cast<std::size_t>(maze.rows()), std::vector<int>(static_cast<std::size_t>(maze.cols()),
                                                                               value));
}

MazeGrid with_start(const MazeGrid& maze, std::optional<Cell> start_cell) {
  Json fields = maze.to_json();
  fields["start_cell"] = start_cell ? Json{{"row", start_cell->row}, {"col", start_cell->col}} : Json(nullptr);
  return MazeGrid::from_json(fields);
}

TEST(VisionNode, HasPathReadsTheBallCellThenTheStartCellThenAnyCell) {
  const MazeGrid scanned = with_start(maze_1(), std::nullopt);
  const Cell exit = maze_1().exit_cell();
  DistanceMap closed = steps_with(maze_1(), kUnreachableSteps);
  closed[static_cast<std::size_t>(exit.row)][static_cast<std::size_t>(exit.col)] = 0;
  const DistanceMap open = steps_with(maze_1(), 3);
  DistanceMap ball_cut_off = open;
  ball_cut_off[1][0] = kUnreachableSteps;

  EXPECT_FALSE(has_path(scanned, closed, std::nullopt));  // scanned maze, exit closed: only the exit reaches it
  EXPECT_TRUE(has_path(scanned, open, std::nullopt));
  EXPECT_FALSE(has_path(with_start(maze_1(), Cell{0, 0}), closed, std::nullopt));  // from the file's start cell
  EXPECT_TRUE(has_path(with_start(maze_1(), Cell{0, 0}), open, std::nullopt));
  EXPECT_TRUE(has_path(with_start(maze_1(), Cell{0, 0}), closed, exit));  // the ball's cell first: on the exit
  EXPECT_FALSE(has_path(scanned, ball_cut_off, Cell{1, 0}));  // the ball's cell cannot, others can
  EXPECT_TRUE(has_path(with_start(maze_1(), Cell{1, 0}), ball_cut_off, Cell{0, 0}));  // the start cannot, the ball can
}

}  // namespace
}  // namespace ondos::vision::tests
