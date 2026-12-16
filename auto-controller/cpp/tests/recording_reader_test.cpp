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

constexpr double kStaleOffsetS = (static_cast<double>(constants::kControllerInputMaxAgeMs) / 1000.0) + 0.05;

TEST_F(RecordingFixtureFiles, ThrowsBeforeLoadWhenQueryingRows) {
  const RecordingReader reader;
  EXPECT_THROW(static_cast<void>(reader.training_rows()), std::runtime_error);
  EXPECT_THROW(static_cast<void>(reader.imitation_rows()), std::runtime_error);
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
  const double t_stale = t0 + 3 * kStepS + kStaleOffsetS;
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
  // Uses validate_messages=false while #268 is not yet merged into shared/cpp schemas.
  const Cell target_a{0, 1};
  const Cell target_b{1, 1};
  const double t0 = kBaseTimeS;

  std::vector<std::string> lines = context_lines(t0, target_a, /*include_target_cell=*/true);
  lines.push_back(platform_line(t0 + kStepS, 1));
  append_lines(lines, ball_and_route_lines(t0 + kStepS, 1, true, "valid", target_a, true));
  lines.push_back(command_line(t0 + kStepS + kCommandDelayS, 1, 1.8, -0.9));

  // Route with mismatched target_cell is rejected with target_mismatch and breaks the episode.
  lines.push_back(platform_line(t0 + 2 * kStepS, 2));
  append_lines(lines, ball_and_route_lines(t0 + 2 * kStepS, 2, true, "valid", target_b, true));

  // Matching route on target_a restores clean row after break.
  lines.push_back(platform_line(t0 + 3 * kStepS, 3));
  append_lines(lines, ball_and_route_lines(t0 + 3 * kStepS, 3, true, "valid", target_a, true));
  lines.push_back(command_line(t0 + 3 * kStepS + kCommandDelayS, 3, 2.2, 0.4));

  // Selecting target_b on the same maze_id resets the episode and clears prev_command.
  const double t_switch = t0 + 4 * kStepS;
  const Json maze_b = {
      {"timestamp_s", t_switch}, {"seq", 2}, {"version", 1}, {"writer", "vision"},
      {"maze_id", kTestMazeId}, {"source", "file_checked"}, {"cell_size_mm", 40.0},
      {"rows", 2}, {"cols", 2}, {"origin_x_mm", -40.0}, {"origin_y_mm", -40.0},
      {"walls", Json::array({Json::array({14, 14}), Json::array({9, 3})})},
      {"wall_thickness_mm", 4.0}, {"wall_height_mm", 10.0},
      {"start_cell", Json{{"row", 0}, {"col", 0}}},
      {"exit_cell", Json{{"row", 0}, {"col", 1}}},
      {"exit_x_mm", 20.0}, {"exit_y_mm", -20.0}, {"exit_radius_mm", 8.0}, {"ball_diameter_mm", 12.0},
      {"target_cell", target_cell_json(target_b)},
  };
  const Json dmap_b = {
      {"timestamp_s", t_switch}, {"seq", 2}, {"version", 1}, {"writer", "vision"},
      {"maze_id", kTestMazeId}, {"rows", 2}, {"cols", 2},
      {"steps", Json::array({Json::array({3, 2}), Json::array({1, 0})})},
      {"target_cell", target_cell_json(target_b)},
  };
  lines.push_back(line_json(t_switch, topics::kVisionMaze, maze_b));
  lines.push_back(line_json(t_switch, topics::kPlanDistanceMap, dmap_b));
  lines.push_back(platform_line(t_switch + kStepS, 4));
  append_lines(lines, ball_and_route_lines(t_switch + kStepS, 4, true, "valid", target_b, true));

  RecordingReader reader(/*validate_messages=*/false);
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
