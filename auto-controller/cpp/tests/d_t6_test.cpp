// C++ D-T6 verification checks against fixtures/D-T6/ (Issue #319).
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "ondos/auto_controller/recording_reader.h"
#include "ondos/generated/topics.h"
#include "ondos/json.h"
#include "ondos/recording.h"

namespace ondos::auto_controller::testing {
namespace {

namespace fs = std::filesystem;

constexpr double kMsPerS = 1000.0;

std::vector<RecordingLine> sorted_raw_lines(const fs::path& rec_path) {
  Recording rec = read_recording(rec_path);
  std::stable_sort(rec.lines.begin(), rec.lines.end(),
                   [](const RecordingLine& a, const RecordingLine& b) { return a.t_recv_s < b.t_recv_s; });
  return rec.lines;
}

bool is_replay_line(const RecordingLine& line) {
  if (!line.message.is_object()) {
    return false;
  }
  const auto it = line.message.find("writer");
  return it != line.message.end() && it->is_string() &&
         it->get<std::string>() == msg::to_string(msg::Writer::kReplay);
}

const RecordingLine* latest_raw_before(const std::vector<RecordingLine>& lines, std::string_view topic,
                                       double t_limit) {
  const RecordingLine* found = nullptr;
  for (const RecordingLine& line : lines) {
    if (line.t_recv_s > t_limit) {
      break;
    }
    if (line.topic == topic && !is_replay_line(line)) {
      found = &line;
    }
  }
  return found;
}

const RecordingLine* nearest_raw_route(const std::vector<RecordingLine>& lines, std::int64_t ball_seq, double t_ball) {
  const RecordingLine* best = nullptr;
  double best_dist = 0.0;
  for (const RecordingLine& line : lines) {
    if (line.topic != topics::kPlanRoute || !line.message.is_object() || is_replay_line(line)) {
      continue;
    }
    if (line.message.value("ball_seq", std::int64_t{-1}) != ball_seq) {
      continue;
    }
    const double dist = std::abs(line.t_recv_s - t_ball);
    if (best == nullptr || dist < best_dist) {
      best = &line;
      best_dist = dist;
    }
  }
  return best;
}

bool maze_transitions_contiguous(const std::vector<TrainingRow>& rows, std::vector<std::string>& seen) {
  seen.clear();
  for (const TrainingRow& row : rows) {
    if (seen.empty() || seen.back() != row.maze_id) {
      if (std::find(seen.begin(), seen.end(), row.maze_id) != seen.end()) {
        return false;
      }
      seen.push_back(row.maze_id);
    }
  }
  return true;
}

TEST(DT6TrainingRows, MatchesFixtureExpectationsAndCausalRules) {
  const fs::path fixture_dir = fs::path(ONDOS_AUTO_CONTROLLER_DIR) / "fixtures" / "D-T6";
  const fs::path rec_path = fixture_dir / "recording_maze_change.jsonl";
  ASSERT_TRUE(fs::exists(rec_path));

  const auto raw_lines = sorted_raw_lines(rec_path);
  ASSERT_GE(raw_lines.size(), 1u);

  RecordingReader reader;
  const LoadedRecording loaded = reader.load(rec_path);
  const auto rows = reader.training_rows();
  const auto all_rows = reader.training_rows(/*include_stale_platform=*/true);
  const auto imit_rows = reader.imitation_rows();
  ASSERT_FALSE(rows.empty());

  // Causal context timestamps: no future context leakage.
  for (const TrainingRow& r : all_rows) {
    EXPECT_LE(r.t_game_state_s, r.t_recv_s) << "seq=" << r.ball_seq;
    EXPECT_LE(r.t_platform_state_s, r.t_recv_s) << "seq=" << r.ball_seq;
    EXPECT_LE(r.t_maze_s, r.t_recv_s) << "seq=" << r.ball_seq;
    EXPECT_LE(r.t_distance_map_s, r.t_recv_s) << "seq=" << r.ball_seq;
  }

  // Raw stream alignment and freshness/label consistency.
  for (const TrainingRow& r : rows) {
    const RecordingLine* g = latest_raw_before(raw_lines, topics::kGameState, r.t_recv_s);
    const RecordingLine* p = latest_raw_before(raw_lines, topics::kPlatformState, r.t_recv_s);
    const RecordingLine* m = latest_raw_before(raw_lines, topics::kVisionMaze, r.t_recv_s);
    const RecordingLine* dm = latest_raw_before(raw_lines, topics::kPlanDistanceMap, r.t_recv_s);
    const RecordingLine* rt = nearest_raw_route(raw_lines, r.ball_seq, r.t_recv_s);
    ASSERT_TRUE(g && p && m && dm && rt) << "seq=" << r.ball_seq;

    EXPECT_EQ(r.route_ball_seq, r.ball_seq);
    EXPECT_EQ(g->message.at("state"), "playing");
    EXPECT_EQ(rt->message.at("status"), "valid");
    EXPECT_EQ(g->message.at("maze_id"), r.maze_id);
    EXPECT_EQ(m->message.at("maze_id"), r.maze_id);
    EXPECT_EQ(dm->message.at("maze_id"), r.maze_id);
    EXPECT_EQ(rt->message.at("maze_id"), r.maze_id);

    EXPECT_LE(r.platform_age_ms, static_cast<double>(constants::kControllerInputMaxAgeMs));
    EXPECT_LE(r.route_age_ms, static_cast<double>(constants::kControllerInputMaxAgeMs));
    EXPECT_LE(std::abs(rt->t_recv_s - r.t_recv_s) * kMsPerS,
              static_cast<double>(constants::kControllerInputMaxAgeMs));
    EXPECT_LE(r.game_state_age_ms, static_cast<double>(constants::kGameStateMaxAgeMs));
    EXPECT_DOUBLE_EQ(r.applied_tilt_x_deg, p->message.at("applied_tilt_x_deg").get<double>());
    EXPECT_DOUBLE_EQ(r.applied_tilt_y_deg, p->message.at("applied_tilt_y_deg").get<double>());
    EXPECT_EQ(std::string(msg::to_string(r.mode)), g->message.at("mode").get<std::string>());
  }

  // Stale platform marking and imitation filter.
  std::set<std::int64_t> clean_seqs;
  std::set<std::int64_t> expected_imit_seqs;
  for (const TrainingRow& r : rows) {
    clean_seqs.insert(r.ball_seq);
    if (r.source != msg::PlatformSource::kNone) {
      expected_imit_seqs.insert(r.ball_seq);
    }
  }
  std::set<std::int64_t> actual_imit_seqs;
  for (const TrainingRow& r : imit_rows) {
    actual_imit_seqs.insert(r.ball_seq);
  }
  EXPECT_EQ(actual_imit_seqs, expected_imit_seqs);

  std::vector<std::int64_t> stale_seqs;
  for (const TrainingRow& r : all_rows) {
    if (r.platform_age_ms > static_cast<double>(constants::kControllerInputMaxAgeMs)) {
      EXPECT_TRUE(r.is_platform_stale);
      EXPECT_FALSE(r.is_usable_for_imitation);
      EXPECT_EQ(clean_seqs.count(r.ball_seq), 0u);
      EXPECT_EQ(actual_imit_seqs.count(r.ball_seq), 0u);
    }
    if (r.is_platform_stale) {
      stale_seqs.push_back(r.ball_seq);
    }
  }
  std::sort(stale_seqs.begin(), stale_seqs.end());

  std::vector<std::string> seen_mazes;
  EXPECT_TRUE(maze_transitions_contiguous(rows, seen_mazes));

  // Verify against expected.json.
  std::ifstream exp_in(fixture_dir / "expected.json", std::ios::binary);
  const Json expected = Json::parse(exp_in);
  EXPECT_EQ(seen_mazes, expected.at("maze_ids").get<std::vector<std::string>>());
  EXPECT_EQ(stale_seqs, expected.at("stale_platform_ball_seqs").get<std::vector<std::int64_t>>());
  for (const auto& [reason, count] : expected.at("excluded").items()) {
    EXPECT_EQ(loaded.stats.excluded.at(reason), count.get<int>()) << "reason=" << reason;
  }

  const Json& exp_rows = expected.at("kept_rows");
  ASSERT_EQ(rows.size(), exp_rows.size());
  for (std::size_t i = 0; i < rows.size(); ++i) {
    const TrainingRow& r = rows[i];
    const Json& er = exp_rows[i];
    EXPECT_EQ(r.ball_seq, er.at("ball_seq").get<std::int64_t>());
    EXPECT_EQ(r.maze_id, er.at("maze_id").get<std::string>());
    EXPECT_EQ(std::string(msg::to_string(r.mode)), er.at("mode").get<std::string>());
    EXPECT_DOUBLE_EQ(r.applied_tilt_x_deg, er.at("applied_tilt_x_deg").get<double>());
    EXPECT_DOUBLE_EQ(r.applied_tilt_y_deg, er.at("applied_tilt_y_deg").get<double>());
    EXPECT_EQ(r.is_episode_start, er.at("is_episode_start").get<bool>());
    if (er.at("prev_command_x_deg").is_null()) {
      EXPECT_FALSE(r.prev_command_x_deg.has_value());
      EXPECT_FALSE(r.prev_command_y_deg.has_value());
    } else {
      ASSERT_TRUE(r.prev_command_x_deg.has_value());
      ASSERT_TRUE(r.prev_command_y_deg.has_value());
      EXPECT_DOUBLE_EQ(*r.prev_command_x_deg, er.at("prev_command_x_deg").get<double>());
      EXPECT_DOUBLE_EQ(*r.prev_command_y_deg, er.at("prev_command_y_deg").get<double>());
    }
  }
}

}  // namespace
}  // namespace ondos::auto_controller::testing
