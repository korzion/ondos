// run_test of D · Auto Controller (CONTRIBUTING rule 7): `run_test <TEST-ID>`.
// D-T4 is still in run_test.py.
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "ondos/auto_controller/pid_controller.h"
#include "ondos/auto_controller/recording_reader.h"
#include "ondos/generated/messages.h"
#include "ondos/generated/topics.h"
#include "ondos/json.h"
#include "ondos/recording.h"
#include "ondos/test_suite.h"
#include "ondos/topic_info.h"
#include "pid_test_inputs.h"
#include "run_test/d_t1_d_t2.h"
#include "run_test/d_t3.h"
#include "run_test/d_t4.h"
#include "run_test/d_t7.h"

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

// Remove once ondos::TestContext exposes host() and port().
bool parse_broker_args(int argc, char** argv, std::string& host, int& port, std::string& error_out) {
  constexpr int kMinTcpPort = 1;
  constexpr int kMaxTcpPort = 65535;
  for (int i = 1; i < argc; ++i) {
    const std::string_view arg(argv[i]);
    if (arg == "--host") {
      if (i + 1 >= argc) {
        error_out = "--host requires a value";
        return false;
      }
      host = argv[++i];
    } else if (arg == "--port") {
      if (i + 1 >= argc) {
        error_out = "--port requires a value";
        return false;
      }
      const std::string_view raw(argv[++i]);
      int parsed = 0;
      const auto res = std::from_chars(raw.data(), raw.data() + raw.size(), parsed);
      if (res.ec != std::errc{} || res.ptr != raw.data() + raw.size() || parsed < kMinTcpPort ||
          parsed > kMaxTcpPort) {
        error_out = "invalid --port value: " + std::string(raw);
        return false;
      }
      port = parsed;
    }
  }
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  std::string host(ondos::constants::kBrokerHost);
  int port = ondos::constants::kBrokerTcpPort;
  std::string arg_error;
  if (!parse_broker_args(argc, argv, host, port, arg_error)) {
    std::fprintf(stderr, "run_test: %s\n", arg_error.c_str());
    return ondos::kExitNotImplemented;
  }

  ondos::TestSuite suite(ONDOS_MODULE_DIR);
#ifdef ONDOS_HAS_EVALUATOR  // not in a build of the runtime programs only (ONDOS_BUILD_TRAIN_ENV=OFF)
  suite.add("D-T1", "AI in training environment", "D-R1", ondos::auto_controller::test_runner::run_d_t1);
  suite.add("D-T2", "AI vs PID", "D-R2", ondos::auto_controller::test_runner::run_d_t2);
#endif
  suite.add("D-T3", "Decision time", "D-R3",
            [host, port](TestContext& t) { ondos::auto_controller::test_runner::run_d_t3(t, host, port); });
  suite.add("D-T4", "Only valid commands", "D-R4",
            [host, port](TestContext& t) { ondos::auto_controller::test_runner::run_d_t4(t, host, port); });
  suite.add("D-T5", "PID output", "D-R5", d_t5);
  suite.add("D-T6", "Training rows", "D-R6", d_t6);
#ifdef ONDOS_HAS_EVALUATOR
  suite.add("D-T7", "Signs", "D-R7", ondos::auto_controller::test_runner::run_d_t7);
#endif
  return suite.main(argc, argv);
}
