// Unit tests for C++ RecordingReader (episode continuity, guards, and D-R6 target_cell separation).
#include <gtest/gtest.h>

#include <stdexcept>
#include <string>
#include <vector>

#include "ondos/auto_controller/recording_reader.h"
#include "ondos/generated/topics.h"
#include "ondos/json.h"
#include "test_support.h"

namespace ondos::auto_controller::testing {
namespace {

constexpr double kStalePlatformOffsetS = (static_cast<double>(constants::kControllerInputMaxAgeMs) / 1000.0) + 0.05;
constexpr double kStaleGameStateOffsetS = (static_cast<double>(constants::kGameStateMaxAgeMs) / 1000.0) + 0.05;

TEST_F(RecordingFixtureFiles, ThrowsBeforeLoadWhenQueryingRows) {
  const RecordingReader reader;
  EXPECT_THROW(static_cast<void>(reader.training_rows()), std::runtime_error);
  EXPECT_THROW(static_cast<void>(reader.imitation_rows()), std::runtime_error);
}

TEST_F(RecordingFixtureFiles, InvalidOrEmptyHeaderThrows) {
  RecordingReader reader;
  EXPECT_THROW(static_cast<void>(reader.load(write_text("empty.jsonl", ""))), std::runtime_error);
  EXPECT_THROW(static_cast<void>(reader.load(write_text("bad_json.jsonl", "{truncated\n"))), std::runtime_error);

  const std::string wrong_version = Json{
      {"type", "header"},
      {"format_version", 99},
      {"game_id", kTestGameId},
      {"maze_id", kTestMazeId},
      {"mode", "simple"},
      {"start_time_s", kBaseTimeS},
      {"git_commit", nullptr},
  }
                                        .dump();
  EXPECT_THROW(static_cast<void>(reader.load(write_lines("wrong_ver.jsonl", {wrong_version}))), std::runtime_error);

  const std::string bad_game_id = Json{
      {"type", "header"},
      {"format_version", kRecordingFormatVersion},
      {"game_id", "not-a-game-id"},
      {"maze_id", kTestMazeId},
      {"mode", "simple"},
      {"start_time_s", kBaseTimeS},
      {"git_commit", nullptr},
  }
                                      .dump();
  EXPECT_THROW(static_cast<void>(reader.load(write_lines("bad_id.jsonl", {bad_game_id}))), std::runtime_error);
}

TEST_F(RecordingFixtureFiles, CutOffAndMalformedBodyLinesCountedWithoutLosingRecording) {
  const double t0 = kBaseTimeS;
  std::vector<std::string> lines = context_lines(t0);
  lines.push_back(platform_line(t0 + kStepS, 1));
  append_lines(lines, ball_and_route_lines(t0 + kStepS, 1));
  lines.push_back(command_line(t0 + kStepS + kCommandDelayS, 1, 2.0, -1.0));
  // Malformed outer recording_line objects and truncated JSON at EOF.
  lines.push_back("{\"t_recv_s\": 1764849600.03, \"topic\": \"vision/ball\"}");
  lines.push_back("{\"t_recv_s\": \"bad\", \"topic\": \"vision/ball\", \"msg\": {}}");
  lines.push_back(platform_line(t0 + 2 * kStepS, 2));
  append_lines(lines, ball_and_route_lines(t0 + 2 * kStepS, 2));
  lines.push_back("{\"t_recv_s\": 1764849600.06, \"topic\": \"vision/ball\", \"msg\": {\"timestamp_s\":");

  RecordingReader reader;
  const LoadedRecording loaded = reader.load(write_lines("cut_last_line.jsonl", lines));
  EXPECT_EQ(loaded.stats.excluded.at("invalid_message"), 3);
  ASSERT_EQ(loaded.rows.size(), 2u);
  EXPECT_EQ(loaded.rows[0].ball_seq, 1);
  EXPECT_EQ(loaded.rows[1].ball_seq, 2);
  EXPECT_TRUE(loaded.rows[0].is_episode_start);
  EXPECT_FALSE(loaded.rows[1].is_episode_start);
  EXPECT_EQ(loaded.rows[1].prev_command_x_deg, 2.0);
  EXPECT_EQ(loaded.rows[1].prev_command_y_deg, -1.0);
}

TEST_F(RecordingFixtureFiles, DroppedBallResetsEpisodeAndClearsPrevCommand) {
  const double t0 = kBaseTimeS;
  std::vector<std::string> lines = context_lines(t0);
  lines.push_back(platform_line(t0 + kStepS, 1));
  append_lines(lines, ball_and_route_lines(t0 + kStepS, 1));
  lines.push_back(command_line(t0 + kStepS + kCommandDelayS, 1, 2.5, -1.5));
  lines.push_back(platform_line(t0 + 2 * kStepS, 2));
  append_lines(lines, ball_and_route_lines(t0 + 2 * kStepS, 2, /*visible=*/false));
  lines.push_back(platform_line(t0 + 3 * kStepS, 3));
  append_lines(lines, ball_and_route_lines(t0 + 3 * kStepS, 3));

  RecordingReader reader;
  const auto rows = reader.training_rows(write_lines("rec.jsonl", lines));
  ASSERT_EQ(rows.size(), 2u);
  EXPECT_EQ(rows[0].ball_seq, 1);
  EXPECT_EQ(rows[1].ball_seq, 3);
  EXPECT_TRUE(rows[0].is_episode_start);
  EXPECT_TRUE(rows[1].is_episode_start);
  EXPECT_FALSE(rows[1].prev_command_x_deg.has_value());
  EXPECT_FALSE(rows[1].prev_command_y_deg.has_value());
}

TEST_F(RecordingFixtureFiles, NoPathAndStalePlatformResetEpisode) {
  const double t0 = kBaseTimeS;
  std::vector<std::string> lines = context_lines(t0);
  lines.push_back(platform_line(t0 + kStepS, 1));
  append_lines(lines, ball_and_route_lines(t0 + kStepS, 1));
  lines.push_back(command_line(t0 + kStepS + kCommandDelayS, 1, 1.5, 0.5));
  lines.push_back(platform_line(t0 + 2 * kStepS, 2));
  append_lines(lines, ball_and_route_lines(t0 + 2 * kStepS, 2, true, "no_path"));
  lines.push_back(platform_line(t0 + 3 * kStepS, 3));
  append_lines(lines, ball_and_route_lines(t0 + 3 * kStepS, 3));
  lines.push_back(command_line(t0 + 3 * kStepS + kCommandDelayS, 3, -2.0, 3.0));
  const double t_stale = t0 + 3 * kStepS + kStalePlatformOffsetS;
  append_lines(lines, ball_and_route_lines(t_stale, 4));
  lines.push_back(platform_line(t_stale + kStepS, 5));
  append_lines(lines, ball_and_route_lines(t_stale + kStepS, 5));

  RecordingReader reader;
  const auto rows = reader.training_rows(write_lines("rec.jsonl", lines));
  ASSERT_EQ(rows.size(), 3u);
  EXPECT_EQ(rows[0].ball_seq, 1);
  EXPECT_EQ(rows[1].ball_seq, 3);
  EXPECT_EQ(rows[2].ball_seq, 5);
  for (const TrainingRow& row : rows) {
    EXPECT_TRUE(row.is_episode_start);
    EXPECT_FALSE(row.prev_command_x_deg.has_value());
    EXPECT_FALSE(row.prev_command_y_deg.has_value());
  }
}

TEST_F(RecordingFixtureFiles, ConsecutiveKeptRowsPreserveEpisodeAndPrevCommand) {
  const double t0 = kBaseTimeS;
  std::vector<std::string> lines = context_lines(t0);
  lines.push_back(platform_line(t0 + kStepS, 1));
  append_lines(lines, ball_and_route_lines(t0 + kStepS, 1));
  lines.push_back(command_line(t0 + kStepS + kCommandDelayS, 1, 2.5, -1.5));
  // Reordered same-seq command must be ignored for ball_seq == 2.
  lines.push_back(command_line(t0 + kStepS + 2 * kCommandDelayS, 2, 9.0, 9.0));
  lines.push_back(platform_line(t0 + 2 * kStepS, 2));
  append_lines(lines, ball_and_route_lines(t0 + 2 * kStepS, 2));

  RecordingReader reader;
  const auto rows = reader.training_rows(write_lines("rec.jsonl", lines));
  ASSERT_EQ(rows.size(), 2u);
  EXPECT_TRUE(rows[0].is_episode_start);
  EXPECT_FALSE(rows[1].is_episode_start);
  EXPECT_EQ(rows[1].prev_command_x_deg, 2.5);
  EXPECT_EQ(rows[1].prev_command_y_deg, -1.5);
}

TEST_F(RecordingFixtureFiles, TargetCellSeparatesEpisodesAndRejectsMismatches) {
  const Cell target_a{0, 1};
  const Cell target_b{1, 1};
  const double t0 = kBaseTimeS;

  std::vector<std::string> lines = context_lines(t0, target_a);
  lines.push_back(platform_line(t0 + kStepS, 1));
  append_lines(lines, ball_and_route_lines(t0 + kStepS, 1, true, "valid", target_a));
  lines.push_back(command_line(t0 + kStepS + kCommandDelayS, 1, 1.8, -0.9));

  // Route with mismatched target_cell is rejected with target_mismatch and breaks the episode.
  lines.push_back(platform_line(t0 + 2 * kStepS, 2));
  append_lines(lines, ball_and_route_lines(t0 + 2 * kStepS, 2, true, "valid", target_b));

  // Matching route on target_a restores clean row after break.
  lines.push_back(platform_line(t0 + 3 * kStepS, 3));
  append_lines(lines, ball_and_route_lines(t0 + 3 * kStepS, 3, true, "valid", target_a));
  lines.push_back(command_line(t0 + 3 * kStepS + kCommandDelayS, 3, 2.2, 0.4));

  // Selecting target_b on the same maze_id resets the episode and clears prev_command.
  const double t_switch = t0 + 4 * kStepS;
  lines.push_back(maze_line(t_switch, 2, kTestMazeId, target_b));
  lines.push_back(distance_map_line(t_switch, 2, kTestMazeId, target_b));
  lines.push_back(platform_line(t_switch + kStepS, 4));
  append_lines(lines, ball_and_route_lines(t_switch + kStepS, 4, true, "valid", target_b));

  RecordingReader reader;
  const LoadedRecording loaded = reader.load(write_lines("target_split.jsonl", lines));
  ASSERT_EQ(loaded.rows.size(), 3u);
  EXPECT_EQ(loaded.rows[0].ball_seq, 1);
  EXPECT_EQ(loaded.rows[0].target_cell, target_a);
  EXPECT_TRUE(loaded.rows[0].is_episode_start);

  EXPECT_EQ(loaded.rows[1].ball_seq, 3);
  EXPECT_EQ(loaded.rows[1].target_cell, target_a);
  EXPECT_TRUE(loaded.rows[1].is_episode_start);
  EXPECT_FALSE(loaded.rows[1].prev_command_x_deg.has_value());

  EXPECT_EQ(loaded.rows[2].ball_seq, 4);
  EXPECT_EQ(loaded.rows[2].target_cell, target_b);
  EXPECT_TRUE(loaded.rows[2].is_episode_start);
  EXPECT_FALSE(loaded.rows[2].prev_command_x_deg.has_value());
  EXPECT_EQ(loaded.stats.excluded.at("target_mismatch"), 1);
}

TEST_F(RecordingFixtureFiles, DistanceMapTargetCellMismatchRejected) {
  const Cell target_a{0, 1};
  const Cell target_b{1, 1};
  const double t0 = kBaseTimeS;

  std::vector<std::string> lines = {
      header_line(t0),
      maze_line(t0, 1, kTestMazeId, target_a),
      distance_map_line(t0, 1, kTestMazeId, target_b),
      game_state_line(t0, 1),
      platform_line(t0 + kStepS, 1),
  };
  append_lines(lines, ball_and_route_lines(t0 + kStepS, 1, true, "valid", target_a));
  lines.push_back(distance_map_line(t0 + 2 * kStepS, 2, kTestMazeId, target_a));
  lines.push_back(platform_line(t0 + 3 * kStepS, 2));
  append_lines(lines, ball_and_route_lines(t0 + 3 * kStepS, 2, true, "valid", target_a));

  RecordingReader reader;
  const LoadedRecording loaded = reader.load(write_lines("dmap_target_mismatch.jsonl", lines));
  EXPECT_EQ(loaded.stats.excluded.at("target_mismatch"), 1);
  ASSERT_EQ(loaded.rows.size(), 1u);
  EXPECT_EQ(loaded.rows[0].ball_seq, 2);
  EXPECT_TRUE(loaded.rows[0].is_episode_start);
}

TEST_F(RecordingFixtureFiles, StaleGameStateExcludedAndResetsEpisode) {
  const double t0 = kBaseTimeS;
  std::vector<std::string> lines = context_lines(t0);
  lines.push_back(platform_line(t0 + kStepS, 1));
  append_lines(lines, ball_and_route_lines(t0 + kStepS, 1));
  lines.push_back(command_line(t0 + kStepS + kCommandDelayS, 1, 1.0, 2.0));

  const double t_stale_gs = t0 + kStaleGameStateOffsetS;
  lines.push_back(platform_line(t_stale_gs, 2));
  append_lines(lines, ball_and_route_lines(t_stale_gs, 2));

  lines.push_back(game_state_line(t_stale_gs + kStepS, 2));
  lines.push_back(platform_line(t_stale_gs + 2 * kStepS, 3));
  append_lines(lines, ball_and_route_lines(t_stale_gs + 2 * kStepS, 3));

  RecordingReader reader;
  const LoadedRecording loaded = reader.load(write_lines("stale_gs.jsonl", lines));
  EXPECT_EQ(loaded.stats.excluded.at("stale_game_state"), 1);
  ASSERT_EQ(loaded.rows.size(), 2u);
  EXPECT_EQ(loaded.rows[0].ball_seq, 1);
  EXPECT_EQ(loaded.rows[1].ball_seq, 3);
  EXPECT_TRUE(loaded.rows[1].is_episode_start);
  EXPECT_FALSE(loaded.rows[1].prev_command_x_deg.has_value());
}

TEST_F(RecordingFixtureFiles, OutOfOrderLinesSortedByReceiveTime) {
  const double t0 = kBaseTimeS;
  std::vector<std::string> lines = context_lines(t0);
  // Put t0 + 2*kStepS maze/route lines in the file BEFORE t0 + kStepS ball/platform lines.
  lines.push_back(maze_line(t0 + 2 * kStepS, 2, "maze-later"));
  lines.push_back(distance_map_line(t0 + 2 * kStepS, 2, "maze-later"));
  lines.push_back(game_state_line(t0 + 2 * kStepS, 2, "playing", "simple", std::string("maze-later")));
  lines.push_back(platform_line(t0 + kStepS, 1));
  append_lines(lines, ball_and_route_lines(t0 + kStepS, 1));

  RecordingReader reader;
  const LoadedRecording loaded = reader.load(write_lines("out_of_order.jsonl", lines));
  ASSERT_EQ(loaded.rows.size(), 1u);
  EXPECT_EQ(loaded.rows[0].maze_id, kTestMazeId);
  EXPECT_DOUBLE_EQ(loaded.rows[0].t_maze_s, t0);
}

TEST_F(RecordingFixtureFiles, SelectsNearestRouteCandidateForSameBallSeq) {
  const double t0 = kBaseTimeS;
  const double t_ball = t0 + 0.030;
  std::vector<std::string> lines = context_lines(t0);
  lines.push_back(platform_line(t_ball, 1));
  lines.push_back(ball_line(t_ball, 1));
  lines.push_back(route_line(t_ball - 0.015, 1, kTestMazeId, "valid", std::nullopt,
                             Json::array({Json::array({-10.0, -10.0})})));
  lines.push_back(route_line(t_ball + 0.002, 1, kTestMazeId, "valid", std::nullopt,
                             Json::array({Json::array({20.0, 20.0})})));

  RecordingReader reader;
  const LoadedRecording loaded = reader.load(write_lines("nearest_route.jsonl", lines));
  ASSERT_EQ(loaded.rows.size(), 1u);
  EXPECT_DOUBLE_EQ(loaded.rows[0].t_route_s, t_ball + 0.002);
  ASSERT_EQ(loaded.rows[0].target_points_mm.size(), 1u);
  EXPECT_DOUBLE_EQ(loaded.rows[0].target_points_mm[0].x_mm, 20.0);
  EXPECT_DOUBLE_EQ(loaded.rows[0].target_points_mm[0].y_mm, 20.0);
}

TEST_F(RecordingFixtureFiles, MissingContextAndPlatformFaultReasonsCounted) {
  const double t0 = kBaseTimeS;
  std::vector<std::string> lines = {
      header_line(t0),
      ball_line(t0 + 0.01, 1),
      game_state_line(t0 + 0.02, 1),
      ball_line(t0 + 0.03, 2),
      maze_line(t0 + 0.04, 1),
      ball_line(t0 + 0.05, 3),
      distance_map_line(t0 + 0.06, 1),
      ball_line(t0 + 0.07, 4),
      ball_line(t0 + 0.08, 5),
      route_line(t0 + 0.08, 5),
      platform_line(t0 + 0.09, 1, /*is_e_stop=*/true),
      ball_line(t0 + 0.10, 6),
      route_line(t0 + 0.10, 6),
  };

  RecordingReader reader;
  const LoadedRecording loaded = reader.load(write_lines("missing_and_fault.jsonl", lines));
  EXPECT_EQ(loaded.stats.excluded.at("missing_game_state"), 1);
  EXPECT_EQ(loaded.stats.excluded.at("missing_maze"), 1);
  EXPECT_EQ(loaded.stats.excluded.at("missing_distance_map"), 1);
  EXPECT_EQ(loaded.stats.excluded.at("missing_route"), 1);
  EXPECT_EQ(loaded.stats.excluded.at("missing_platform_state"), 1);
  EXPECT_EQ(loaded.stats.excluded.at("platform_fault_or_estop"), 1);
  EXPECT_TRUE(loaded.rows.empty());
}

TEST_F(RecordingFixtureFiles, CountsInvalidTopicPayloadAndIgnoresUnknownTopics) {
  const double t0 = kBaseTimeS;
  std::vector<std::string> lines = context_lines(t0);
  // Unknown topic should not abort or increment invalid_message.
  lines.push_back(line_json(t0 + 0.005, "future/telemetry", Json{{"value", 42}}));
  // Known topic with malformed payload increments invalid_message.
  lines.push_back(line_json(t0 + 0.01, topics::kVisionBall, Json{{"bad_field", 1}}));
  lines.push_back(platform_line(t0 + kStepS, 1));
  append_lines(lines, ball_and_route_lines(t0 + kStepS, 1));

  RecordingReader reader(/*validate_messages=*/true);
  const LoadedRecording loaded = reader.load(write_lines("invalid_topic.jsonl", lines));
  EXPECT_EQ(loaded.stats.excluded.at("invalid_message"), 1);
  ASSERT_EQ(loaded.rows.size(), 1u);
  EXPECT_EQ(loaded.rows[0].ball_seq, 1);
}

}  // namespace
}  // namespace ondos::auto_controller::testing
