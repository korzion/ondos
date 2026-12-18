// run_test of D · Auto Controller (CONTRIBUTING rule 7): `run_test <TEST-ID>`.
// The other D tests are still in run_test.py until they are ported (#314, #320).
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "ondos/auto_controller/ai_controller.h"
#include "ondos/auto_controller/auto_controller_app.h"
#include "ondos/auto_controller/pid_controller.h"
#include "ondos/auto_controller/recording_reader.h"
#include "ondos/bus.h"
#include "ondos/clock.h"
#include "ondos/event_loop.h"
#include "ondos/generated/messages.h"
#include "ondos/generated/topics.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"
#include "ondos/planning.h"
#include "ondos/recording.h"
#include "ondos/test_suite.h"
#include "ondos/topic_info.h"
#include "pid_test_inputs.h"

namespace {

using ondos::CheckLog;
using ondos::Json;
using ondos::Recording;
using ondos::RecordingLine;
using ondos::TestContext;
using ondos::TopicInfo;
using ondos::auto_controller::ball_from;
using ondos::auto_controller::gains_from;
using ondos::auto_controller::LoadedRecording;
using ondos::auto_controller::PIDController;
using ondos::auto_controller::point_from;
using ondos::auto_controller::RecordingReader;
using ondos::auto_controller::TargetTiltDeg;
using ondos::auto_controller::TrainingRow;

// ---------------------------------------------------------------- D-T5

constexpr double kMsPerS = 1000.0;
constexpr double kReferenceMaxStepS = ondos::constants::kControllerInputMaxAgeMs / kMsPerS;
constexpr int kFixedDecimals = 6;
constexpr std::size_t kNumberTextSize = 64;

// One output per step; empty for a reset step.
using Outputs = std::vector<std::optional<TargetTiltDeg>>;

// Settings of one sequence: the fixture's, with the sequence's own overrides.
Json sequence_settings(const Json& fixture, const Json& sequence) {
  Json settings = fixture.at("settings");
  if (sequence.contains("settings")) {
    settings.update(sequence.at("settings"));
  }
  return settings;
}

bool is_reset(const Json& step) { return step.value("reset", false); }

// A number as Python prints it (shortest form that reads back the same, with ".0" for whole numbers).
std::string python_number(double value) {
  char buffer[kNumberTextSize];
  const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
  std::string text(buffer, result.ptr);
  if (std::isfinite(value) && text.find_first_of(".e") == std::string::npos) {
    text += ".0";
  }
  return text;
}

std::string python_tuple(const TargetTiltDeg& tilt) {
  return "(" + python_number(tilt.target_tilt_x_deg) + ", " + python_number(tilt.target_tilt_y_deg) + ")";
}

std::string python_list(const Json& pair) {
  return "[" + python_number(pair.at(0).get<double>()) + ", " + python_number(pair.at(1).get<double>()) + "]";
}

std::string fixed(double value) {
  char buffer[kNumberTextSize];
  std::snprintf(buffer, sizeof(buffer), "%.*f", kFixedDecimals, value);
  return buffer;
}

// One axis of the D.5 formula, written out independently of PIDController.
double reference_axis(const Json& settings, double error_mm, double velocity_mm_s, double dt_s, double& integral_deg) {
  const double max_tilt = settings.at("max_tilt_deg").get<double>();
  const double integral_limit = settings.at("pid_integral_limit_deg").get<double>();
  const double p_term = settings.at("pid_kp_deg_per_mm").get<double>() * error_mm;
  const double d_term = -settings.at("pid_kd_deg_per_mm_s").get<double>() * velocity_mm_s;
  const double new_integral = std::max(
      -integral_limit,
      std::min(integral_limit, integral_deg + settings.at("pid_ki_deg_per_mm_per_s").get<double>() * error_mm * dt_s));
  const double unclamped = p_term + new_integral + d_term;
  const bool saturated = unclamped > max_tilt || unclamped < -max_tilt;
  const bool pushes_further = (new_integral - integral_deg) * unclamped > 0.0;
  if (!(saturated && pushes_further)) {
    integral_deg = new_integral;
  }
  return std::max(-max_tilt, std::min(max_tilt, p_term + integral_deg + d_term));
}

// The D.5 formula step by step: the test computes the expected result itself.
Outputs reference_pid_outputs(const Json& steps, const Json& settings) {
  double integral_x_deg = 0.0;
  double integral_y_deg = 0.0;
  std::optional<double> previous_time_s;
  Outputs outputs;
  for (const Json& step : steps) {
    if (is_reset(step)) {
      integral_x_deg = integral_y_deg = 0.0;
      previous_time_s.reset();
      outputs.emplace_back();
      continue;
    }
    const Json& ball = step.at("ball");
    const Json& target = step.at("target_points_mm").at(0);
    const double time_s = ball.at("timestamp_s").get<double>();
    double dt_s = 0.0;
    if (previous_time_s && time_s > *previous_time_s) {
      dt_s = std::min(time_s - *previous_time_s, kReferenceMaxStepS);
    }
    previous_time_s = time_s;
    TargetTiltDeg tilt;
    tilt.target_tilt_x_deg = reference_axis(settings, target.at(0).get<double>() - ball.at("x_mm").get<double>(),
                                            ball.at("vx_mm_s").get<double>(), dt_s, integral_x_deg);
    tilt.target_tilt_y_deg = reference_axis(settings, target.at(1).get<double>() - ball.at("y_mm").get<double>(),
                                            ball.at("vy_mm_s").get<double>(), dt_s, integral_y_deg);
    outputs.emplace_back(tilt);
  }
  return outputs;
}

// Feeds the steps to PIDController as AutoControllerApp does: dt from consecutive timestamp_s.
Outputs run_pid_controller(const Json& steps, const Json& settings) {
  PIDController controller(gains_from(settings), settings.at("max_tilt_deg").get<double>());
  std::optional<double> previous_time_s;
  Outputs outputs;
  for (const Json& step : steps) {
    if (is_reset(step)) {
      controller.reset();
      previous_time_s.reset();
      outputs.emplace_back();
      continue;
    }
    const Json& ball = step.at("ball");
    const Json& target = step.at("target_points_mm").at(0);
    const double time_s = ball.at("timestamp_s").get<double>();
    std::optional<double> dt_s;
    if (previous_time_s) {
      dt_s = time_s - *previous_time_s;
    }
    previous_time_s = time_s;
    outputs.emplace_back(controller.compute(ball_from(ball), point_from(target), dt_s));
  }
  return outputs;
}

bool is_close(const TargetTiltDeg& got, double expected_x_deg, double expected_y_deg, double tolerance_deg) {
  return std::abs(got.target_tilt_x_deg - expected_x_deg) <= tolerance_deg &&
         std::abs(got.target_tilt_y_deg - expected_y_deg) <= tolerance_deg;
}

void check_matches_formula(TestContext& t, const std::string& name, const Outputs& got, const Outputs& reference,
                           double tolerance_deg) {
  int ball_step_count = 0;
  std::optional<std::size_t> first_mismatch;
  for (std::size_t i = 0; i < got.size(); ++i) {
    if (!got[i]) {
      continue;
    }
    ++ball_step_count;
    const TargetTiltDeg& expected = *reference[i];
    if (!first_mismatch && !is_close(*got[i], expected.target_tilt_x_deg, expected.target_tilt_y_deg, tolerance_deg)) {
      first_mismatch = i;
    }
  }
  const std::string detail = first_mismatch ? "step " + std::to_string(*first_mismatch + 1) + ": got " +
                                                  python_tuple(*got[*first_mismatch]) + ", reference " +
                                                  python_tuple(*reference[*first_mismatch])
                                            : std::to_string(ball_step_count) + " steps";
  t.check(name + ": outputs match the D.5 formula", !first_mismatch, detail);
}

void check_within_bounds(TestContext& t, const std::string& name, const Outputs& got, double max_tilt_deg) {
  std::optional<std::size_t> first_out_of_bounds;
  for (std::size_t i = 0; i < got.size() && !first_out_of_bounds; ++i) {
    if (got[i] && (std::abs(got[i]->target_tilt_x_deg) > max_tilt_deg ||
                   std::abs(got[i]->target_tilt_y_deg) > max_tilt_deg)) {
      first_out_of_bounds = i;
    }
  }
  const std::string detail = first_out_of_bounds ? "step " + std::to_string(*first_out_of_bounds + 1) + ": " +
                                                       python_tuple(*got[*first_out_of_bounds])
                                                 : "";
  t.check(name + ": outputs within +/-" + python_number(max_tilt_deg) + " deg", !first_out_of_bounds, detail);
}

void check_hand_calculated(TestContext& t, const std::string& name, const Json& steps, const Outputs& got,
                           double tolerance_deg) {
  for (std::size_t i = 0; i < steps.size(); ++i) {
    const Json& step = steps.at(i);
    if (!step.contains("expected_tilt_deg")) {
      continue;
    }
    const Json& expected = step.at("expected_tilt_deg");
    const std::string label = name + " step " + std::to_string(i + 1) + ": " + step.value("note", "fixed value");
    if (!got[i]) {
      t.check(label, false, "a reset step has no output to compare");
      continue;
    }
    t.check(label, is_close(*got[i], expected.at(0).get<double>(), expected.at(1).get<double>(), tolerance_deg),
            "got (" + fixed(got[i]->target_tilt_x_deg) + ", " + fixed(got[i]->target_tilt_y_deg) + "), expected " +
                python_list(expected));
  }
}

void d_t5(TestContext& t) {
  const Json fixture = t.load_json("sequences.json");
  const double tolerance_deg = fixture.at("tolerance_deg").get<double>();
  for (const Json& sequence : fixture.at("sequences")) {
    const std::string name = sequence.at("name").get<std::string>();
    const Json settings = sequence_settings(fixture, sequence);
    const Json& steps = sequence.at("steps");
    const Outputs got = run_pid_controller(steps, settings);
    const Outputs reference = reference_pid_outputs(steps, settings);

    check_matches_formula(t, name, got, reference, tolerance_deg);
    check_within_bounds(t, name, got, settings.at("max_tilt_deg").get<double>());
    check_hand_calculated(t, name, steps, got, tolerance_deg);
  }
}

// ---------------------------------------------------------------- D-T6

namespace fs = std::filesystem;

constexpr double kControllerMaxAgeMs = static_cast<double>(ondos::constants::kControllerInputMaxAgeMs);
constexpr double kGameMaxAgeMs = static_cast<double>(ondos::constants::kGameStateMaxAgeMs);

bool is_replay_line(const RecordingLine& line) {
  if (!line.message.is_object()) {
    return false;
  }
  const auto it = line.message.find("writer");
  return it != line.message.end() && it->is_string() &&
         it->get<std::string>() == ondos::msg::to_string(ondos::msg::Writer::kReplay);
}

std::size_t count_non_blank_lines(const fs::path& rec_path) {
  std::ifstream input(rec_path, std::ios::binary);
  if (!input) {
    throw std::runtime_error("cannot open " + rec_path.u8string());
  }
  std::size_t count = 0;
  std::string line;
  while (std::getline(input, line)) {
    if (line.find_first_not_of(" \t\r\n") != std::string::npos) {
      ++count;
    }
  }
  return count;
}

fs::path resolve_d_t6_recording(const TestContext& t) {
  const fs::path preferred = t.fixture_dir() / "recording_maze_change.jsonl";
  std::error_code error;
  if (fs::exists(preferred, error)) {
    return preferred;
  }
  std::vector<fs::path> candidates;
  for (const fs::directory_entry& entry : fs::directory_iterator(t.fixture_dir())) {
    if (entry.is_regular_file(error) && entry.path().extension() == ".jsonl") {
      candidates.push_back(entry.path());
    }
  }
  std::sort(candidates.begin(), candidates.end());
  if (candidates.empty()) {
    throw std::runtime_error(t.test_id() + ": no *.jsonl recording found in " + t.fixture_dir().u8string());
  }
  return candidates.front();
}

std::optional<std::vector<RecordingLine>> load_d_t6_raw(TestContext& t, const fs::path& rec_path) {
  const std::size_t raw_line_count = count_non_blank_lines(rec_path);
  t.check("recording file has header and data lines", raw_line_count >= 2, std::to_string(raw_line_count) + " lines");
  if (raw_line_count < 2) {
    return std::nullopt;
  }
  try {
    Recording rec = ondos::read_recording(rec_path);
    for (const RecordingLine& line : rec.lines) {
      const TopicInfo* info = ondos::find_topic(line.topic);
      if (info == nullptr) {
        throw std::runtime_error("unknown topic: " + line.topic);
      }
      if (info->payload == ondos::Payload::Bool) {
        if (!line.message.is_boolean()) {
          throw std::runtime_error(line.topic + ": expected bool payload");
        }
      } else if (info->payload == ondos::Payload::Json) {
        Json copy = line.message;
        CheckLog log;
        if (!ondos::check_message(line.topic, copy, log)) {
          throw std::runtime_error(line.topic + ": " + log.rejection);
        }
      }
    }
    t.check("recording header and lines match IF-09 schemas", true);
    std::stable_sort(rec.lines.begin(), rec.lines.end(),
                     [](const RecordingLine& a, const RecordingLine& b) { return a.t_recv_s < b.t_recv_s; });
    return rec.lines;
  } catch (const std::exception& exc) {
    t.check("recording header and lines match IF-09 schemas", false, exc.what());
    return std::nullopt;
  }
}

const RecordingLine* latest_raw_at_or_before(const std::vector<RecordingLine>& lines, std::string_view topic,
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

const RecordingLine* raw_route_for_ball_seq(const std::vector<RecordingLine>& lines, std::int64_t ball_seq,
                                            double t_ball) {
  const RecordingLine* best = nullptr;
  double best_dist = 0.0;
  for (const RecordingLine& line : lines) {
    if (line.topic != ondos::topics::kPlanRoute || !line.message.is_object() || is_replay_line(line)) {
      continue;
    }
    const auto seq_it = line.message.find("ball_seq");
    if (seq_it == line.message.end() || !seq_it->is_number_integer() || seq_it->get<std::int64_t>() != ball_seq) {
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

std::string summarize_errors(const std::vector<std::string>& errors) {
  std::string out;
  const std::size_t limit = std::min<std::size_t>(errors.size(), 3);
  for (std::size_t i = 0; i < limit; ++i) {
    if (i > 0) {
      out += "; ";
    }
    out += errors[i];
  }
  return out;
}

bool maze_transitions_contiguous(const std::vector<TrainingRow>& rows, std::vector<std::string>& seen) {
  seen.clear();
  for (const TrainingRow& row : rows) {
    if (seen.empty() || seen.back() != row.maze_id) {
      if (std::find(seen.begin(), seen.end(), row.maze_id) != seen.end()) {
        seen.push_back(row.maze_id);
        return false;
      }
      seen.push_back(row.maze_id);
    }
  }
  return true;
}

void check_d_t6_raw_alignment(TestContext& t, const std::vector<TrainingRow>& rows,
                              const std::vector<RecordingLine>& sorted_entries) {
  std::vector<std::string> maze_mix_errors;
  std::vector<std::string> label_or_fresh_errors;

  for (const TrainingRow& r : rows) {
    const RecordingLine* g = latest_raw_at_or_before(sorted_entries, ondos::topics::kGameState, r.t_recv_s);
    const RecordingLine* m = latest_raw_at_or_before(sorted_entries, ondos::topics::kVisionMaze, r.t_recv_s);
    const RecordingLine* dm = latest_raw_at_or_before(sorted_entries, ondos::topics::kPlanDistanceMap, r.t_recv_s);
    const RecordingLine* rt = raw_route_for_ball_seq(sorted_entries, r.ball_seq, r.t_recv_s);
    const RecordingLine* p = latest_raw_at_or_before(sorted_entries, ondos::topics::kPlatformState, r.t_recv_s);
    if (g == nullptr || m == nullptr || dm == nullptr || rt == nullptr || p == nullptr) {
      maze_mix_errors.push_back("seq " + std::to_string(r.ball_seq) + ": missing raw snapshot");
      continue;
    }

    if (g->t_recv_s != r.t_game_state_s || m->t_recv_s != r.t_maze_s || dm->t_recv_s != r.t_distance_map_s ||
        rt->t_recv_s != r.t_route_s || p->t_recv_s != r.t_platform_state_s) {
      maze_mix_errors.push_back("seq " + std::to_string(r.ball_seq) + ": joined timestamp mismatch");
    }

    CheckLog log;
    const auto parsed_m = ondos::parse_message<ondos::msg::VisionMaze>(m->message, log);
    const auto parsed_dm = ondos::parse_message<ondos::msg::PlanDistanceMap>(dm->message, log);
    const auto parsed_rt = ondos::parse_message<ondos::msg::PlanRoute>(rt->message, log);
    const auto parsed_g = ondos::parse_message<ondos::msg::GameState>(g->message, log);
    const auto parsed_p = ondos::parse_message<ondos::msg::PlatformState>(p->message, log);
    if (!parsed_m || !parsed_dm || !parsed_rt || !parsed_g || !parsed_p) {
      maze_mix_errors.push_back("seq " + std::to_string(r.ball_seq) + ": raw message parse error");
      continue;
    }

    if (r.route_ball_seq != r.ball_seq || parsed_g->state != ondos::msg::State::kPlaying ||
        parsed_rt->status != ondos::msg::RouteStatus::kValid ||
        parsed_g->maze_id != r.maze_id || parsed_m->maze_id != r.maze_id ||
        parsed_dm->maze_id != r.maze_id || parsed_rt->maze_id != r.maze_id ||
        parsed_m->target_cell != r.target_cell || parsed_dm->target_cell != r.target_cell ||
        parsed_rt->target_cell != r.target_cell) {
      maze_mix_errors.push_back("seq " + std::to_string(r.ball_seq) + ": maze/route/state mismatch");
    }

    if (r.platform_age_ms > kControllerMaxAgeMs || r.route_age_ms > kControllerMaxAgeMs ||
        std::abs(rt->t_recv_s - r.t_recv_s) * kMsPerS > kControllerMaxAgeMs ||
        r.game_state_age_ms > kGameMaxAgeMs ||
        r.applied_tilt_x_deg != parsed_p->applied_tilt_x_deg ||
        r.applied_tilt_y_deg != parsed_p->applied_tilt_y_deg ||
        r.mode != parsed_g->mode) {
      label_or_fresh_errors.push_back("seq " + std::to_string(r.ball_seq) + ": freshness/label/mode mismatch");
    }
  }

  t.check("no cross-maze mixing and exact route ball_seq match", maze_mix_errors.empty(),
          summarize_errors(maze_mix_errors));
  t.check("fresh inputs, applied_tilt label, and game/state.mode", label_or_fresh_errors.empty(),
          summarize_errors(label_or_fresh_errors));
}

void check_d_t6_stale_and_imitation(TestContext& t, const std::vector<TrainingRow>& rows,
                                    const std::vector<TrainingRow>& all_rows,
                                    const std::vector<TrainingRow>& imit_rows) {
  std::set<std::int64_t> clean_seqs;
  std::set<std::int64_t> expected_imit_seqs;
  for (const TrainingRow& r : rows) {
    clean_seqs.insert(r.ball_seq);
    if (r.source != ondos::msg::PlatformSource::kNone) {
      expected_imit_seqs.insert(r.ball_seq);
    }
  }
  std::set<std::int64_t> imit_seqs;
  for (const TrainingRow& r : imit_rows) {
    imit_seqs.insert(r.ball_seq);
  }

  bool stale_ok = true;
  std::vector<std::string> bad_details;
  for (const TrainingRow& r : all_rows) {
    if (r.platform_age_ms > kControllerMaxAgeMs) {
      if (!r.is_platform_stale || r.is_usable_for_imitation || clean_seqs.count(r.ball_seq) > 0 ||
          imit_seqs.count(r.ball_seq) > 0) {
        stale_ok = false;
        bad_details.push_back(std::to_string(r.ball_seq));
      }
    }
  }
  if (imit_seqs != expected_imit_seqs) {
    stale_ok = false;
    bad_details.push_back("imitation_rows filter mismatch");
  }
  t.check("stale platform rows marked and excluded from training/imitation", stale_ok, summarize_errors(bad_details));
}

bool row_matches_expected(const TrainingRow& r, const Json& expected) {
  if (r.ball_seq != expected.at("ball_seq").get<std::int64_t>() ||
      r.maze_id != expected.at("maze_id").get<std::string>() ||
      ondos::msg::to_string(r.mode) != expected.at("mode").get<std::string>() ||
      r.applied_tilt_x_deg != expected.at("applied_tilt_x_deg").get<double>() ||
      r.applied_tilt_y_deg != expected.at("applied_tilt_y_deg").get<double>() ||
      r.is_episode_start != expected.at("is_episode_start").get<bool>()) {
    return false;
  }

  const Json& exp_points = expected.at("target_points_mm");
  if (!exp_points.is_array() || r.target_points_mm.size() != exp_points.size()) {
    return false;
  }
  for (std::size_t i = 0; i < exp_points.size(); ++i) {
    const Json& pt = exp_points[i];
    if (!pt.is_array() || pt.size() != 2 || r.target_points_mm[i].x_mm != pt[0].get<double>() ||
        r.target_points_mm[i].y_mm != pt[1].get<double>()) {
      return false;
    }
  }

  const Json& exp_prev_x = expected.at("prev_command_x_deg");
  const Json& exp_prev_y = expected.at("prev_command_y_deg");
  if (exp_prev_x.is_null() != !r.prev_command_x_deg.has_value() ||
      exp_prev_y.is_null() != !r.prev_command_y_deg.has_value()) {
    return false;
  }
  if (r.prev_command_x_deg.has_value() && *r.prev_command_x_deg != exp_prev_x.get<double>()) {
    return false;
  }
  if (r.prev_command_y_deg.has_value() && *r.prev_command_y_deg != exp_prev_y.get<double>()) {
    return false;
  }
  return true;
}

void check_d_t6_expected(TestContext& t, const std::vector<TrainingRow>& rows,
                         const std::vector<TrainingRow>& all_rows, const LoadedRecording& loaded,
                         const std::vector<std::string>& seen_mazes) {
  std::error_code error;
  if (!fs::exists(t.fixture_dir() / "expected.json", error)) {
    return;
  }
  const Json expected = t.load_json("expected.json");

  const auto expected_mazes = expected.at("maze_ids").get<std::vector<std::string>>();
  t.check("maze_ids match expected.json", seen_mazes == expected_mazes);

  const Json& exp_rows = expected.at("kept_rows");
  bool rows_match = rows.size() == exp_rows.size();
  if (rows_match) {
    for (std::size_t i = 0; i < rows.size(); ++i) {
      if (!row_matches_expected(rows[i], exp_rows[i])) {
        rows_match = false;
        break;
      }
    }
  }
  t.check("kept training rows match expected.json", rows_match,
          std::to_string(rows.size()) + " vs " + std::to_string(exp_rows.size()));

  std::vector<std::int64_t> actual_stale_seqs;
  for (const TrainingRow& r : all_rows) {
    if (r.is_platform_stale) {
      actual_stale_seqs.push_back(r.ball_seq);
    }
  }
  std::sort(actual_stale_seqs.begin(), actual_stale_seqs.end());
  const auto exp_stale_seqs = expected.at("stale_platform_ball_seqs").get<std::vector<std::int64_t>>();
  t.check("stale-marked rows match expected.json", actual_stale_seqs == exp_stale_seqs);

  const Json& exp_excluded = expected.at("excluded");
  Json actual_excluded = Json::object();
  for (const auto& [reason, count] : loaded.stats.excluded) {
    actual_excluded[reason] = count;
  }
  // Python expected.json predates D-R6 target_mismatch until the training fixture is updated.
  if (!exp_excluded.contains("target_mismatch") && actual_excluded.value("target_mismatch", -1) == 0) {
    actual_excluded.erase("target_mismatch");
  }
  t.check("excluded counts match expected.json", actual_excluded == exp_excluded, actual_excluded.dump());
}

void d_t6(TestContext& t) {
  const fs::path rec_path = resolve_d_t6_recording(t);
  const std::optional<std::vector<RecordingLine>> sorted_entries = load_d_t6_raw(t, rec_path);
  if (!sorted_entries.has_value()) {
    return;
  }

  RecordingReader reader;
  const LoadedRecording loaded = reader.load(rec_path);
  const std::vector<TrainingRow> rows = reader.training_rows();
  const std::vector<TrainingRow> all_rows = reader.training_rows(/*include_stale_platform=*/true);
  const std::vector<TrainingRow> imit_rows = reader.imitation_rows();
  t.check("produced clean training rows", !rows.empty(), std::to_string(rows.size()) + " kept rows");

  std::vector<std::string> causal_violations;
  for (const TrainingRow& r : all_rows) {
    if (r.t_game_state_s > r.t_recv_s || r.t_platform_state_s > r.t_recv_s || r.t_maze_s > r.t_recv_s ||
        r.t_distance_map_s > r.t_recv_s) {
      causal_violations.push_back(std::to_string(r.ball_seq));
    }
  }
  t.check("causal context timestamps (t_ctx <= t_recv_s)", causal_violations.empty(),
          summarize_errors(causal_violations));

  check_d_t6_raw_alignment(t, rows, *sorted_entries);
  check_d_t6_stale_and_imitation(t, rows, all_rows, imit_rows);

  std::vector<std::string> seen_mazes;
  const bool contiguous = maze_transitions_contiguous(rows, seen_mazes);
  t.check("maze transitions stay contiguous without reverting", contiguous);
  check_d_t6_expected(t, rows, all_rows, loaded, seen_mazes);
}

// ---------------------------------------------------------------- D-T3

constexpr double kDT3AnswerTimeoutS = 0.5;
constexpr double kDT3GameRefreshS = 0.1;
constexpr double kDT3SettleS = 0.3;
constexpr double kDT3FramePeriodS = 1.0 / 30.0;
constexpr double kDT3MeasNoiseMm = 0.5;
constexpr double kDT3FrameAgeMs = 15.0;
constexpr double kDT3Percentile = 0.99;
constexpr const char* kDT3GameId = "20261204-140500";

struct DT3Samples {
  std::vector<double> latencies_ms;
  int unanswered = 0;
  int wrong_topic = 0;
};

struct DT3Params {
  std::string maze_file;
  std::vector<std::string> modes;
  std::optional<std::string> model_version;
  double max_tilt_deg = 0.0;
  double ball_speed_mm_s = 0.0;
  std::uint64_t seed = 0;
  int warmup_samples = 0;
  int samples_per_mode = 0;
  double p99_limit_ms = 0.0;
};

DT3Params parse_d_t3_params(const Json& json) {
  DT3Params p;
  p.maze_file = json.at("maze_file").get<std::string>();
  p.modes = json.at("modes").get<std::vector<std::string>>();
  if (json.contains("model_version") && json["model_version"].is_string()) {
    p.model_version = json["model_version"].get<std::string>();
  }
  p.max_tilt_deg = json.at("max_tilt_deg").get<double>();
  p.ball_speed_mm_s = json.at("ball_speed_mm_s").get<double>();
  p.seed = json.at("seed").get<std::uint64_t>();
  p.warmup_samples = json.at("warmup_samples").get<int>();
  p.samples_per_mode = json.at("samples_per_mode").get<int>();
  p.p99_limit_ms = json.at("p99_limit_ms").get<double>();
  return p;
}

std::string format_fixed(double value, int precision) {
  std::ostringstream oss;
  oss << std::fixed << std::setprecision(precision) << value;
  return oss.str();
}

std::string command_topic_for_mode(std::string_view mode) {
  if (mode == "ai") {
    return std::string(ondos::topics::kAiTargetTilt);
  }
  if (mode == "simple") {
    return std::string(ondos::topics::kControlTargetTilt);
  }
  return {};
}

ondos::msg::Mode mode_enum_for_name(std::string_view mode) {
  return mode == "ai" ? ondos::msg::Mode::kAi : ondos::msg::Mode::kSimple;
}

ondos::Cell d_t3_start_cell(const ondos::MazeGrid& maze) {
  return maze.start_cell().value_or(ondos::Cell{0, 0});
}

std::vector<ondos::Cell> d_t3_shortest_cells(const ondos::MazeGrid& maze,
                                             const ondos::DistanceMap& steps) {
  struct Step {
    std::uint8_t wall_flag;
    int dr;
    int dc;
  };
  constexpr std::array<Step, 4> kSteps = {{
      {ondos::kWallNorth, 1, 0},
      {ondos::kWallEast, 0, 1},
      {ondos::kWallSouth, -1, 0},
      {ondos::kWallWest, 0, -1},
  }};
  std::vector<ondos::Cell> cells{d_t3_start_cell(maze)};
  while (!(cells.back() == maze.exit_cell())) {
    const ondos::Cell cur = cells.back();
    const int cur_dist = steps[static_cast<std::size_t>(cur.row)][static_cast<std::size_t>(cur.col)];
    bool advanced = false;
    for (const Step& step : kSteps) {
      if ((maze.walls(cur) & step.wall_flag) != 0) {
        continue;
      }
      const int nr = cur.row + step.dr;
      const int nc = cur.col + step.dc;
      if (nr < 0 || nr >= maze.rows() || nc < 0 || nc >= maze.cols()) {
        continue;
      }
      if (steps[static_cast<std::size_t>(nr)][static_cast<std::size_t>(nc)] == cur_dist - 1) {
        cells.push_back(ondos::Cell{nr, nc});
        advanced = true;
        break;
      }
    }
    if (!advanced) {
      throw std::runtime_error("maze shortest path stalled before exit");
    }
  }
  return cells;
}

class DT3BallPath {
 public:
  DT3BallPath(const ondos::MazeGrid& maze, const ondos::DistanceMap& steps, double speed_mm_s,
              std::uint64_t seed)
      : speed_mm_s_(speed_mm_s),
        step_mm_(speed_mm_s * kDT3FramePeriodS),
        rng_(static_cast<std::mt19937_64::result_type>(seed)),
        noise_(0.0, kDT3MeasNoiseMm) {
    const std::vector<ondos::Cell> cells = d_t3_shortest_cells(maze, steps);
    centres_.reserve(cells.size());
    for (const ondos::Cell& cell : cells) {
      centres_.push_back(maze.cell_centre_mm(cell));
    }
  }

  ondos::msg::VisionBall next() {
    while (true) {
      if (segment_index_ + 1 >= centres_.size()) {
        segment_index_ = 0;
        along_mm_ = 0.0;
      }
      const ondos::BoardPoint& p0 = centres_[segment_index_];
      const ondos::BoardPoint& p1 = centres_[segment_index_ + 1];
      const double dx = p1.x_mm - p0.x_mm;
      const double dy = p1.y_mm - p0.y_mm;
      const double length_mm = std::hypot(dx, dy);
      if (along_mm_ < length_mm && length_mm > 0.0) {
        const double ratio = along_mm_ / length_mm;
        ondos::msg::VisionBall ball;
        ball.x_mm = p0.x_mm + dx * ratio;
        ball.y_mm = p0.y_mm + dy * ratio;
        ball.vx_mm_s = speed_mm_s_ * dx / length_mm;
        ball.vy_mm_s = speed_mm_s_ * dy / length_mm;
        ball.is_visible = true;
        ball.is_predicted = false;
        ball.is_on_exit = false;
        ball.frame_age_ms = kDT3FrameAgeMs;
        ball.meas_x_mm = ball.x_mm + noise_(rng_);
        ball.meas_y_mm = ball.y_mm + noise_(rng_);
        along_mm_ += step_mm_;
        return ball;
      }
      ++segment_index_;
      along_mm_ = 0.0;
    }
  }

 private:
  double speed_mm_s_;
  double step_mm_;
  std::vector<ondos::BoardPoint> centres_;
  std::size_t segment_index_ = 0;
  double along_mm_ = 0.0;
  std::mt19937_64 rng_;
  std::normal_distribution<double> noise_;
};

ondos::msg::VisionMaze d_t3_vision_maze(const ondos::MazeGrid& maze) {
  ondos::msg::VisionMaze out;
  out.maze_id = maze.maze_id();
  out.source = ondos::msg::MazeSource::kFileChecked;
  out.cell_size_mm = maze.cell_size_mm();
  out.rows = maze.rows();
  out.cols = maze.cols();
  out.origin_x_mm = maze.origin_mm().x_mm;
  out.origin_y_mm = maze.origin_mm().y_mm;
  out.walls.resize(static_cast<std::size_t>(maze.rows()));
  for (int r = 0; r < maze.rows(); ++r) {
    out.walls[static_cast<std::size_t>(r)].resize(static_cast<std::size_t>(maze.cols()));
    for (int c = 0; c < maze.cols(); ++c) {
      out.walls[static_cast<std::size_t>(r)][static_cast<std::size_t>(c)] =
          maze.walls(ondos::Cell{r, c});
    }
  }
  out.wall_thickness_mm = maze.wall_thickness_mm();
  out.wall_height_mm = maze.wall_height_mm();
  out.start_cell = maze.start_cell();
  out.exit_cell = maze.exit_cell();
  out.exit_x_mm = maze.exit_mm().x_mm;
  out.exit_y_mm = maze.exit_mm().y_mm;
  out.exit_radius_mm = maze.exit_radius_mm();
  out.target_cell = std::nullopt;
  out.ball_diameter_mm = maze.ball_diameter_mm();
  return out;
}

void publish_d_t3_game_state(ondos::Bus& game_bus, const std::string& maze_id,
                             ondos::msg::Mode mode) {
  ondos::msg::GameState msg;
  msg.state = ondos::msg::State::kPlaying;
  msg.mode = mode;
  msg.game_id = std::string(kDT3GameId);
  msg.maze_id = maze_id;
  msg.elapsed_s = 0.0;
  msg.progress_pct = 0.0;
  msg.result = ondos::msg::Result::kNone;
  game_bus.publish(std::string(ondos::topics::kGameState), ondos::message_fields(msg));
}

void publish_d_t3_platform_state(ondos::Bus& bridge_bus, ondos::msg::Mode mode) {
  ondos::msg::PlatformState msg;
  msg.source = mode == ondos::msg::Mode::kAi ? ondos::msg::PlatformSource::kAi
                                             : ondos::msg::PlatformSource::kSimple;
  msg.mode = mode;
  msg.is_e_stop = false;
  msg.is_laptop_connected = true;
  msg.is_glove_connected = false;
  msg.fault = ondos::msg::Fault::kNone;
  bridge_bus.publish(std::string(ondos::topics::kPlatformState), ondos::message_fields(msg));
}

void publish_d_t3_setup(ondos::Bus& vision_bus, ondos::Bus& game_bus, ondos::Bus& bridge_bus,
                        const ondos::MazeGrid& maze, const ondos::DistanceMap& steps,
                        ondos::msg::Mode mode, double max_tilt_deg) {
  vision_bus.publish(std::string(ondos::topics::kVisionMaze),
                     ondos::message_fields(d_t3_vision_maze(maze)));

  ondos::msg::PlanDistanceMap dmap;
  dmap.maze_id = maze.maze_id();
  dmap.rows = maze.rows();
  dmap.cols = maze.cols();
  dmap.target_cell = std::nullopt;
  dmap.steps = steps;
  vision_bus.publish(std::string(ondos::topics::kPlanDistanceMap), ondos::message_fields(dmap));

  ondos::msg::VariableSpecEntry var;
  var.name = "max_tilt_deg";
  var.value = max_tilt_deg;
  var.default_value = max_tilt_deg;
  var.min = 0.0;
  var.max = 15.0;
  var.step = 0.5;
  var.is_live = true;
  var.description = "Maximum allowed platform tilt angle.";
  ondos::msg::VariablesSpec spec;
  spec.variables.push_back(std::move(var));
  bridge_bus.publish(ondos::topics::variables_spec("platform"), ondos::message_fields(spec));

  publish_d_t3_game_state(game_bus, maze.maze_id(), mode);
  publish_d_t3_platform_state(bridge_bus, mode);
}

void clear_d_t3_retained(const std::string& host, int port) {
  ondos::EventLoop loop;
  ondos::BusOptions opts;
  opts.host = host;
  opts.port = port;
  ondos::Bus bus(loop, "auto_controller", opts);
  bus.connect();
  const std::vector<std::string> retained = {
      std::string(ondos::topics::kGameState),
      std::string(ondos::topics::kVisionMaze),
      std::string(ondos::topics::kPlanDistanceMap),
      ondos::topics::variables_spec("platform"),
      ondos::topics::variables_spec("ai"),
      ondos::topics::variables_spec("pid"),
      ondos::topics::cs_variables("ai"),
      ondos::topics::cs_variables("pid"),
      ondos::topics::sys_online("vision"),
      ondos::topics::sys_online("auto_controller"),
  };
  for (const std::string& topic : retained) {
    bus.clear_retained(topic);
  }
  bus.close();
}

DT3Samples run_d_t3_mode(const std::string& host, int port, const std::string& mode,
                         const ondos::MazeGrid& maze, const ondos::DistanceMap& steps,
                         const DT3Params& params,
                         const std::optional<ondos::auto_controller::AIController>& ai_controller) {
  ondos::EventLoop loop;
  ondos::BusOptions bus_opts;
  bus_opts.host = host;
  bus_opts.port = port;

  ondos::Bus app_bus(loop, "auto_controller", bus_opts);
  ondos::Bus vision_bus(loop, "vision", bus_opts);
  ondos::Bus game_bus(loop, "game_manager", bus_opts);
  ondos::Bus bridge_bus(loop, "bridge", bus_opts);

  std::map<std::int64_t, std::vector<double>> arrivals_s;
  std::map<std::int64_t, std::pair<std::string, double>> commands;
  std::optional<std::int64_t> awaited_seq;
  bool answered_current = false;
  ondos::EventLoop::TimerId timeout_timer = 0;

  ondos::auto_controller::AutoControllerApp::Options app_options;
  app_options.models_dir = ONDOS_MODELS_DIR;
  app_options.load_default_model = false;
  app_options.initial_ai_controller = ai_controller;

  std::function<void()> send_next_sample;
  ondos::auto_controller::AutoControllerApp app(
      [&](std::string_view topic, const ondos::Json& fields) {
        const std::string topic_str(topic);
        app_bus.publish(topic_str, fields);
        if (topic == ondos::topics::kAiTargetTilt || topic == ondos::topics::kControlTargetTilt) {
          const double published_s = ondos::now_s();
          const std::int64_t ball_seq = fields.at("ball_seq").get<std::int64_t>();
          commands[ball_seq] = {topic_str, published_s};
          if (awaited_seq.has_value() && *awaited_seq == ball_seq) {
            answered_current = true;
            awaited_seq.reset();
            if (timeout_timer != 0) {
              loop.cancel(timeout_timer);
              timeout_timer = 0;
            }
            loop.post(send_next_sample);
          }
        }
      },
      []() { return ondos::now_s(); },
      std::move(app_options));

  app_bus.subscribe(std::string(ondos::topics::kVisionBall),
                    [&](const ondos::ReceivedMessage& received) {
                      const std::int64_t seq = received.message.at("seq").get<std::int64_t>();
                      arrivals_s[seq].push_back(received.t_recv_s);
                      app.on_ball(received.message);
                    },
                    ondos::ReplayMessages::Ignore);
  app_bus.subscribe(std::string(ondos::topics::kPlanRoute),
                    [&](const ondos::ReceivedMessage& received) {
                      const std::int64_t ball_seq =
                          received.message.at("ball_seq").get<std::int64_t>();
                      arrivals_s[ball_seq].push_back(received.t_recv_s);
                      app.on_route(received.message);
                    },
                    ondos::ReplayMessages::Ignore);

  const std::vector<std::string> other_topics = {
      std::string(ondos::topics::kVisionMaze),
      std::string(ondos::topics::kPlanDistanceMap),
      std::string(ondos::topics::kPlatformState),
      std::string(ondos::topics::kGameState),
      ondos::topics::variables_spec("platform"),
      ondos::topics::cs_variables("ai"),
      ondos::topics::cs_variables("pid"),
      ondos::topics::sys_online("vision"),
  };
  for (const std::string& topic : other_topics) {
    app_bus.subscribe(topic,
                      [&app, topic](const ondos::ReceivedMessage& received) {
                        app.on_message(topic, received.message);
                      },
                      ondos::ReplayMessages::Ignore);
  }

  app_bus.connect();
  vision_bus.connect();
  game_bus.connect();
  bridge_bus.connect();

  const ondos::msg::Mode mode_enum = mode_enum_for_name(mode);
  app.start();
  publish_d_t3_setup(vision_bus, game_bus, bridge_bus, maze, steps, mode_enum, params.max_tilt_deg);

  DT3BallPath path(maze, steps, params.ball_speed_mm_s, params.seed);
  const int total_samples = params.warmup_samples + params.samples_per_mode;
  int next_index = 0;
  double last_game_s = ondos::now_s();

  send_next_sample = [&]() {
    if (next_index >= total_samples) {
      loop.stop();
      return;
    }
    const int sample_index = next_index++;
    publish_d_t3_platform_state(bridge_bus, mode_enum);
    const double t_now = ondos::now_s();
    if (t_now - last_game_s >= kDT3GameRefreshS) {
      publish_d_t3_game_state(game_bus, maze.maze_id(), mode_enum);
      last_game_s = ondos::now_s();
    }

    const ondos::msg::VisionBall ball = path.next();
    const ondos::Route route =
        ondos::plan_route(maze, steps, ondos::BoardPoint{ball.x_mm, ball.y_mm});
    const auto ball_seq = static_cast<std::int64_t>(sample_index);

    ondos::msg::PlanRoute route_msg;
    route_msg.maze_id = maze.maze_id();
    route_msg.target_cell = std::nullopt;
    route_msg.ball_seq = ball_seq;
    route_msg.status = route.status;
    route_msg.ball_cell = route.ball_cell;
    route_msg.target_points_mm = route.target_points_mm;
    route_msg.distance_to_exit_cells = route.distance_to_exit_cells;

    awaited_seq = ball_seq;
    answered_current = false;
    timeout_timer = loop.call_after(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::duration<double>(kDT3AnswerTimeoutS)),
        [&, expected = ball_seq]() {
          if (awaited_seq.has_value() && *awaited_seq == expected && !answered_current) {
            awaited_seq.reset();
            send_next_sample();
          }
        });

    const bool route_first = (sample_index % 2) == 1;
    if (route_first) {
      vision_bus.publish(std::string(ondos::topics::kPlanRoute), ondos::message_fields(route_msg));
    }
    vision_bus.publish(std::string(ondos::topics::kVisionBall), ondos::message_fields(ball));
    if (!route_first) {
      vision_bus.publish(std::string(ondos::topics::kPlanRoute), ondos::message_fields(route_msg));
    }
  };

  loop.call_after(
      std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::duration<double>(kDT3SettleS)),
      send_next_sample);
  loop.call_every(std::chrono::milliseconds(100), [&app]() { app.tick(); });

  loop.run();

  bridge_bus.close();
  game_bus.close();
  vision_bus.close();
  app_bus.close();

  DT3Samples samples;
  const std::string expected_topic = command_topic_for_mode(mode);
  for (int i = params.warmup_samples; i < total_samples; ++i) {
    const auto seq = static_cast<std::int64_t>(i);
    const auto cmd_it = commands.find(seq);
    const auto arr_it = arrivals_s.find(seq);
    if (cmd_it == commands.end() || arr_it == arrivals_s.end() || arr_it->second.size() != 2) {
      ++samples.unanswered;
    } else if (cmd_it->second.first != expected_topic) {
      ++samples.wrong_topic;
    } else {
      const double last_arrival_s =
          std::max(arr_it->second[0], arr_it->second[1]);
      samples.latencies_ms.push_back((cmd_it->second.second - last_arrival_s) * kMsPerS);
    }
  }
  return samples;
}

double nearest_rank(std::vector<double> values, double fraction) {
  std::sort(values.begin(), values.end());
  const std::size_t raw_rank =
      static_cast<std::size_t>(std::ceil(fraction * static_cast<double>(values.size())));
  const std::size_t idx = raw_rank > 0 ? raw_rank - 1 : 0;
  return values.at(idx);
}

void check_d_t3_mode(TestContext& t, const std::string& mode, double limit_ms,
                     const DT3Samples& samples, const std::string& model_note) {
  const std::string topic = command_topic_for_mode(mode);
  t.check(mode + ": every command on " + topic, samples.wrong_topic == 0,
          std::to_string(samples.wrong_topic) + " on the other mode's topic");

  std::vector<double> times_ms = samples.latencies_ms;
  for (int i = 0; i < samples.unanswered; ++i) {
    times_ms.push_back(std::numeric_limits<double>::infinity());
  }
  const double p99_ms = nearest_rank(times_ms, kDT3Percentile);
  const double median_ms = nearest_rank(times_ms, 0.5);
  const std::string largest =
      samples.latencies_ms.empty()
          ? "none"
          : format_fixed(*std::max_element(samples.latencies_ms.begin(), samples.latencies_ms.end()),
                         2) +
                " ms";
  const std::string detail =
      std::to_string(samples.latencies_ms.size()) + " of " + std::to_string(times_ms.size()) +
      " answered (" + std::to_string(samples.unanswered) + " without a command), median " +
      format_fixed(median_ms, 2) + " ms, p99 " + format_fixed(p99_ms, 2) +
      " ms, largest answered " + largest + "; " + model_note;
  t.check(mode + ": 99th percentile < " + format_fixed(limit_ms, 0) +
              " ms (D-R3), a sample without a command counts as slower",
          p99_ms < limit_ms, detail);
}

void d_t3(TestContext& t, const std::string& host, int port) {
  const DT3Params params = parse_d_t3_params(t.load_json("params.json"));
  const ondos::MazeGrid maze = ondos::MazeGrid::load(t.path(params.maze_file));
  const std::optional<ondos::DistanceMap> steps =
      maze.validate() ? std::optional<ondos::DistanceMap>(ondos::build_distance_map(maze))
                      : std::nullopt;
  const ondos::Cell start = d_t3_start_cell(maze);
  const bool has_way =
      steps.has_value() &&
      (*steps)[static_cast<std::size_t>(start.row)][static_cast<std::size_t>(start.col)] !=
          ondos::kUnreachableSteps;
  const bool valid_modes =
      !params.modes.empty() &&
      std::all_of(params.modes.begin(), params.modes.end(),
                  [](const std::string& m) { return m == "ai" || m == "simple"; });
  const bool is_valid = has_way && valid_modes;
  t.check("fixture: a valid maze with a way from the start to the exit, and the modes ai / simple",
          is_valid, "maze " + maze.maze_id());
  if (!is_valid) {
    return;
  }

  t.require_broker();

  std::optional<ondos::auto_controller::AIController> ai_controller;
  std::string model_note = "PID";
  if (std::find(params.modes.begin(), params.modes.end(), "ai") != params.modes.end()) {
    ondos::auto_controller::AIController loaded(ONDOS_MODELS_DIR);
    loaded.load(params.model_version);
    model_note = "model " + loaded.model_version().value_or("unknown");
    ai_controller = std::move(loaded);
  }

  struct RetainedGuard {
    std::string host;
    int port;
    ~RetainedGuard() {
      try {
        clear_d_t3_retained(host, port);
      } catch (...) {
      }
    }
  } guard{host, port};

  for (const std::string& mode : params.modes) {
    const DT3Samples samples =
        run_d_t3_mode(host, port, mode, maze, *steps, params, ai_controller);
    check_d_t3_mode(t, mode, params.p99_limit_ms, samples, mode == "ai" ? model_note : "PID");
  }
}

void parse_broker_args(int argc, char** argv, std::string& host, int& port) {
  for (int i = 1; i + 1 < argc; ++i) {
    const std::string_view arg(argv[i]);
    if (arg == "--host") {
      host = argv[++i];
    } else if (arg == "--port") {
      const std::string_view raw(argv[++i]);
      int parsed = 0;
      const auto res = std::from_chars(raw.data(), raw.data() + raw.size(), parsed);
      if (res.ec == std::errc{} && res.ptr == raw.data() + raw.size() && parsed > 0) {
        port = parsed;
      }
    }
  }
}

}  // namespace

int main(int argc, char** argv) {
  std::string host(ondos::constants::kBrokerHost);
  int port = ondos::constants::kBrokerTcpPort;
  parse_broker_args(argc, argv, host, port);

  ondos::TestSuite suite(ONDOS_MODULE_DIR);
  suite.add("D-T3", "Decision time", "D-R3",
            [host, port](TestContext& t) { d_t3(t, host, port); });
  suite.add("D-T5", "PID output", "D-R5", d_t5);
  suite.add("D-T6", "Training rows", "D-R6", d_t6);
  return suite.main(argc, argv);
}
