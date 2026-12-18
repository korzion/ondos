// Comparison test of C++ RecordingReader against Python RecordingReader golden outputs (Issue #319).
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>

#include "ondos/auto_controller/recording_reader.h"
#include "ondos/generated/messages.h"
#include "ondos/json.h"
#include "test_support.h"

namespace ondos::auto_controller::testing {
namespace {

namespace fs = std::filesystem;

const Json& golden_data() {
  static const Json golden = [] {
    std::ifstream input(fs::path(ONDOS_RECORDING_READER_GOLDEN_DIR) / "recording_reader_golden.json",
                        std::ios::binary);
    return Json::parse(input);
  }();
  return golden;
}

void expect_optional_double_eq(const std::optional<double>& actual, const Json& expected, const std::string& label) {
  if (expected.is_null()) {
    EXPECT_FALSE(actual.has_value()) << label;
  } else {
    ASSERT_TRUE(actual.has_value()) << label;
    EXPECT_DOUBLE_EQ(*actual, expected.get<double>()) << label;
  }
}

void expect_same_row(const TrainingRow& actual, const Json& expected) {
  EXPECT_EQ(actual.game_id, expected.at("game_id").get<std::string>());
  EXPECT_EQ(actual.maze_id, expected.at("maze_id").get<std::string>());
  EXPECT_EQ(std::string(msg::to_string(actual.mode)), expected.at("mode").get<std::string>());
  EXPECT_EQ(actual.ball_seq, expected.at("ball_seq").get<std::int64_t>());
  EXPECT_EQ(actual.route_ball_seq, expected.at("route_ball_seq").get<std::int64_t>());
  EXPECT_DOUBLE_EQ(actual.t_recv_s, expected.at("t_recv_s").get<double>());
  EXPECT_DOUBLE_EQ(actual.t_game_state_s, expected.at("t_game_state_s").get<double>());
  EXPECT_DOUBLE_EQ(actual.t_platform_state_s, expected.at("t_platform_state_s").get<double>());
  EXPECT_DOUBLE_EQ(actual.t_maze_s, expected.at("t_maze_s").get<double>());
  EXPECT_DOUBLE_EQ(actual.t_distance_map_s, expected.at("t_distance_map_s").get<double>());
  EXPECT_DOUBLE_EQ(actual.t_route_s, expected.at("t_route_s").get<double>());

  EXPECT_DOUBLE_EQ(actual.x_mm, expected.at("x_mm").get<double>());
  EXPECT_DOUBLE_EQ(actual.y_mm, expected.at("y_mm").get<double>());
  EXPECT_DOUBLE_EQ(actual.vx_mm_s, expected.at("vx_mm_s").get<double>());
  EXPECT_DOUBLE_EQ(actual.vy_mm_s, expected.at("vy_mm_s").get<double>());
  EXPECT_EQ(actual.is_predicted, expected.at("is_predicted").get<bool>());
  EXPECT_EQ(actual.is_on_exit, expected.at("is_on_exit").get<bool>());
  EXPECT_DOUBLE_EQ(actual.tilt_x_deg, expected.at("tilt_x_deg").get<double>());
  EXPECT_DOUBLE_EQ(actual.tilt_y_deg, expected.at("tilt_y_deg").get<double>());

  const Json& exp_pts = expected.at("target_points_mm");
  ASSERT_EQ(actual.target_points_mm.size(), exp_pts.size());
  for (std::size_t i = 0; i < exp_pts.size(); ++i) {
    EXPECT_DOUBLE_EQ(actual.target_points_mm[i].x_mm, exp_pts[i][0].get<double>());
    EXPECT_DOUBLE_EQ(actual.target_points_mm[i].y_mm, exp_pts[i][1].get<double>());
  }
  if (expected.at("distance_to_exit_cells").is_null()) {
    EXPECT_FALSE(actual.distance_to_exit_cells.has_value());
  } else {
    ASSERT_TRUE(actual.distance_to_exit_cells.has_value());
    EXPECT_EQ(*actual.distance_to_exit_cells, expected.at("distance_to_exit_cells").get<int>());
  }
  if (expected.at("ball_cell").is_null()) {
    EXPECT_FALSE(actual.ball_cell.has_value());
  } else {
    ASSERT_TRUE(actual.ball_cell.has_value());
    EXPECT_EQ(actual.ball_cell->row, expected.at("ball_cell").at("row").get<int>());
    EXPECT_EQ(actual.ball_cell->col, expected.at("ball_cell").at("col").get<int>());
  }

  EXPECT_EQ(actual.maze_rows, expected.at("maze_rows").get<int>());
  EXPECT_EQ(actual.maze_cols, expected.at("maze_cols").get<int>());
  EXPECT_DOUBLE_EQ(actual.cell_size_mm, expected.at("cell_size_mm").get<double>());
  EXPECT_DOUBLE_EQ(actual.applied_tilt_x_deg, expected.at("applied_tilt_x_deg").get<double>());
  EXPECT_DOUBLE_EQ(actual.applied_tilt_y_deg, expected.at("applied_tilt_y_deg").get<double>());
  EXPECT_EQ(std::string(msg::to_string(actual.source)), expected.at("source").get<std::string>());

  expect_optional_double_eq(actual.prev_command_x_deg, expected.at("prev_command_x_deg"), "prev_command_x_deg");
  expect_optional_double_eq(actual.prev_command_y_deg, expected.at("prev_command_y_deg"), "prev_command_y_deg");
  EXPECT_EQ(actual.is_episode_start, expected.at("is_episode_start").get<bool>());
  EXPECT_NEAR(actual.platform_age_ms, expected.at("platform_age_ms").get<double>(), 1e-6);
  EXPECT_NEAR(actual.game_state_age_ms, expected.at("game_state_age_ms").get<double>(), 1e-6);
  EXPECT_NEAR(actual.route_age_ms, expected.at("route_age_ms").get<double>(), 1e-6);
  EXPECT_EQ(actual.is_platform_stale, expected.at("is_platform_stale").get<bool>());
  EXPECT_EQ(actual.is_usable_for_imitation, expected.at("is_usable_for_imitation").get<bool>());
}

void expect_matches_golden(const fs::path& rec_path, const Json& expected) {
  RecordingReader reader;
  const LoadedRecording loaded = reader.load(rec_path);
  const auto imit_rows = reader.imitation_rows();

  const Json& exp_stats = expected.at("stats");
  EXPECT_EQ(loaded.stats.total_lines, exp_stats.at("total_lines").get<int>());
  EXPECT_EQ(loaded.stats.ball_samples, exp_stats.at("ball_samples").get<int>());
  EXPECT_EQ(loaded.stats.kept_rows, exp_stats.at("kept_rows").get<int>());
  EXPECT_EQ(loaded.stats.stale_platform_marked, exp_stats.at("stale_platform_marked").get<int>());
  EXPECT_EQ(loaded.stats.imitation_rows, exp_stats.at("imitation_rows").get<int>());
  EXPECT_EQ(loaded.stats.maze_ids, exp_stats.at("maze_ids").get<std::vector<std::string>>());

  const Json& exp_excluded = exp_stats.at("excluded");
  Json actual_excluded = Json::object();
  for (const auto& [reason, count] : loaded.stats.excluded) {
    actual_excluded[reason] = count;
  }
  EXPECT_EQ(actual_excluded.value("target_mismatch", -1), 0);
  if (!exp_excluded.contains("target_mismatch")) {
    actual_excluded.erase("target_mismatch");
  }
  EXPECT_EQ(actual_excluded, exp_excluded);

  const Json& exp_rows = expected.at("rows");
  ASSERT_EQ(loaded.rows.size(), exp_rows.size());
  for (std::size_t i = 0; i < exp_rows.size(); ++i) {
    SCOPED_TRACE("row " + std::to_string(i));
    expect_same_row(loaded.rows[i], exp_rows[i]);
  }

  const Json& exp_all = expected.at("all_rows");
  ASSERT_EQ(loaded.all_rows.size(), exp_all.size());
  for (std::size_t i = 0; i < exp_all.size(); ++i) {
    SCOPED_TRACE("all_row " + std::to_string(i));
    expect_same_row(loaded.all_rows[i], exp_all[i]);
  }

  std::vector<std::int64_t> imit_seqs;
  for (const TrainingRow& r : imit_rows) {
    imit_seqs.push_back(r.ball_seq);
  }
  EXPECT_EQ(imit_seqs, expected.at("imitation_ball_seqs").get<std::vector<std::int64_t>>());
}

TEST(RecordingReaderGolden, DT6FixtureMatchesPythonOutput) {
  const Json& golden = golden_data();
  const fs::path fixture_path = fs::path(ONDOS_REPO_DIR) / golden.at("d_t6_fixture_path").get<std::string>();
  expect_matches_golden(fixture_path, golden.at("d_t6_fixture"));
}

TEST_F(RecordingFixtureFiles, SyntheticEdgeCasesMatchPythonOutput) {
  const Json& cases = golden_data().at("synthetic_cases");
  ASSERT_GE(cases.size(), 4u);
  for (const auto& item : cases.items()) {
    SCOPED_TRACE(item.key());
    const fs::path p = write_text(item.key() + ".jsonl", item.value().at("text").get<std::string>());
    expect_matches_golden(p, item.value());
  }
}

}  // namespace
}  // namespace ondos::auto_controller::testing
