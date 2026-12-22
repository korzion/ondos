#include "b_test_scenarios.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <optional>
#include <set>
#include <stdexcept>
#include <utility>
#include <vector>

#include "ondos/glove_controller/bt2_analysis.h"
#include "ondos/glove_controller/bt4_analysis.h"
#include "ondos/glove_controller/log_entry.h"
#include "ondos/glove_controller/number_text.h"
#include "ondos/glove_controller/session_log.h"

namespace ondos::glove_controller::requirement_tests::scenarios {
namespace {

// ---- make_logs (test_bt1_analysis.py)
constexpr std::int64_t kPeriodUs = 20'000;  // 50 Hz
constexpr int kCapturePackets = 3000;       // 60 s
constexpr std::int64_t kClockModuloUs = std::int64_t{1} << 32;

std::set<int> seqs_of(const Json& spec, const std::string& list_key, const std::string& range_key) {
  std::set<int> seqs;
  if (spec.contains(list_key)) {
    for (const auto& seq : spec.at(list_key)) {
      seqs.insert(seq.get<int>());
    }
  }
  if (spec.contains(range_key)) {
    const auto& range = spec.at(range_key);
    for (int seq = range[0].get<int>(); seq < range[1].get<int>(); seq += range[2].get<int>()) {
      seqs.insert(seq);
    }
  }
  return seqs;
}

std::string old_rx_lines(const std::set<int>& seqs) {
  std::string text;
  for (const int seq : seqs) {
    text += "rx," + std::to_string(seq) + "," + std::to_string(seq * kPeriodUs) + ",0.00,0.00,1\n";
  }
  return text;
}

std::map<std::string, std::string> b_t1_files(const Json& spec) {
  const int packet_count = spec.value("packet_count", kCapturePackets);
  const std::int64_t rtt_half_us = spec.value("rtt_half_us", 5000);
  constexpr std::int64_t kRxStartUs = 1000;
  constexpr std::int64_t kGloveStartUs = 500;
  const std::set<int> lost = seqs_of(spec, "lost", "lost_range");
  std::string glove;
  std::string receiver;
  for (int seq = 0; seq < packet_count; ++seq) {
    const std::int64_t tx_us = (kGloveStartUs + seq * kPeriodUs) % kClockModuloUs;
    glove += "tx," + std::to_string(seq) + "," + std::to_string(tx_us) + "\n";
    if (lost.count(seq) != 0) {
      continue;
    }
    receiver += "rx," + std::to_string(seq) + "," + std::to_string((kRxStartUs + seq * kPeriodUs) % kClockModuloUs) +
                ",0.00,0.00,1\n";
    if (seq % 10 == 0) {
      glove += "echo," + std::to_string(seq) + "," + std::to_string((tx_us + 2 * rtt_half_us) % kClockModuloUs) + "\n";
    }
  }
  glove += spec.value("extra_glove", std::string());
  receiver += spec.value("extra_receiver", std::string());
  return {{"glove.log", glove},
          {"receiver.log", old_rx_lines(seqs_of(spec, "", "receiver_before_range")) + receiver +
                               old_rx_lines(seqs_of(spec, "receiver_after", ""))}};
}

std::string entries_text(const std::vector<LogEntry>& entries) {
  std::string text;
  for (std::size_t i = 0; i < entries.size(); ++i) {
    text += (i == 0 ? "" : "\n") + format_entry(entries[i]);
  }
  return text + "\n";
}

void sort_by_time(std::vector<LogEntry>& entries) {
  std::stable_sort(entries.begin(), entries.end(),
                   [](const LogEntry& lhs, const LogEntry& rhs) { return lhs.t_s < rhs.t_s; });
}

// The entries whose text is in the spec's remove_texts are left out.
void remove_texts(std::vector<LogEntry>& entries, const Json& spec) {
  const std::vector<std::string> removed = spec.value("remove_texts", std::vector<std::string>{});
  entries.erase(std::remove_if(entries.begin(), entries.end(),
                               [&removed](const LogEntry& entry) {
                                 return std::find(removed.begin(), removed.end(), entry.text) != removed.end();
                               }),
                entries.end());
}

// ---- b_t2_directory (test_bt2_bt3.py)
constexpr std::string_view kCasesCsv =
    "pattern_id,intensity_pct,duration_ms,vibration_enabled\n1,100,0,1\n3,60,300,1\n2,100,0,0\n9,100,0,1\n4,0,0,1\n";

std::map<std::string, std::string> b_t2_files(const Json& spec) {
  const int motor_delay_us = spec.value("motor_delay_us", 500);
  const bool drop_haptic_rx = spec.value("drop_haptic_rx", false);
  const bool motor_when_off = spec.value("motor_when_off", false);
  const bool error = spec.value("error", false);
  const bool receiver_error = spec.value("receiver_error", false);
  std::vector<LogEntry> entries;
  const auto cases = bt2::parse_cases(kCasesCsv);
  for (std::size_t index = 0; index < cases.size(); ++index) {
    const bt2::HapticCase& haptic = cases[index];
    const std::string pattern = std::to_string(haptic.pattern_id);
    const double t_s = static_cast<double>(index) * 2.0;
    entries.push_back({t_s, "pc", "case," + std::to_string(index) + "," + pattern});
    if (!(drop_haptic_rx && index == 0)) {
      entries.push_back({t_s + 0.1, "glove", "haptic_rx," + pattern + ",1000"});
    }
    if (haptic.expects_motor() || (motor_when_off && index == 2)) {
      entries.push_back({t_s + 0.1, "glove", "motor_on," + pattern + "," + std::to_string(1000 + motor_delay_us)});
    }
    if (error && index == 1) {
      entries.push_back({t_s + 0.2, "glove", "err,echo_queue_full"});
    }
    if (receiver_error && index == 1) {
      entries.push_back({t_s + 0.2, "receiver", "err,haptic_send"});
    }
  }
  std::map<std::string, std::string> files{{"haptic_cases.csv", std::string(kCasesCsv)},
                                           {"capture.log", entries_text(entries)}};
  if (spec.contains("cases_csv")) {
    files["haptic_cases.csv"] = spec.at("cases_csv").get<std::string>();
  }
  if (spec.value("without_capture", false)) {
    files.erase("capture.log");
  }
  return files;
}

// ---- disconnect_log (test_bt2_bt3.py)
std::vector<LogEntry> rx_lines(double start_s, double end_s) {
  constexpr double kStepS = 0.02;
  std::vector<LogEntry> entries;
  int seq = 0;
  for (double t_s = start_s; t_s <= end_s; t_s += kStepS, ++seq) {
    entries.push_back({t_s, "receiver",
                       "rx," + std::to_string(seq) + "," + std::to_string(static_cast<std::int64_t>(t_s * 1e6)) +
                           ",0.00,0.00,1"});
  }
  return entries;
}

// A seconds argument of the spec: its default when it is not there, none when it is null.
std::optional<double> seconds(const Json& spec, const std::string& key, std::optional<double> fallback) {
  if (!spec.contains(key)) {
    return fallback;
  }
  return spec.at(key).is_null() ? std::nullopt : std::optional<double>(spec.at(key).get<double>());
}

std::map<std::string, std::string> b_t3_files(const Json& spec) {
  const double off_s = spec.value("off_s", 3.0);
  const std::optional<double> pattern_after_s = seconds(spec, "pattern_after_s", 0.9);
  const std::optional<double> pattern_before_s = seconds(spec, "pattern_before_s", std::nullopt);
  std::vector<LogEntry> entries{{0.1, "pc", "gameinfo on"}};
  for (auto& entry : rx_lines(0.2, spec.value("rx_until_s", 6.0))) {
    entries.push_back(std::move(entry));
  }
  if (spec.contains("rx_gap") && !spec.at("rx_gap").is_null()) {
    const double from_s = spec.at("rx_gap")[0].get<double>();
    const double to_s = spec.at("rx_gap")[1].get<double>();
    const auto in_gap = [from_s, to_s](const LogEntry& entry) { return from_s < entry.t_s && entry.t_s < to_s; };
    entries.erase(std::remove_if(entries.begin(), entries.end(), in_gap), entries.end());
  }
  entries.push_back({off_s, "pc", "gameinfo off"});
  if (spec.value("with_ok", true)) {
    entries.push_back({off_s + 0.01, "receiver", "ok,gameinfo_off,1"});
  }
  if (pattern_after_s) {
    entries.push_back({off_s + *pattern_after_s, "glove", "motor_on,0,123456"});
  }
  if (pattern_before_s) {
    entries.push_back({*pattern_before_s, "glove", "motor_on,0,100"});
  }
  sort_by_time(entries);
  remove_texts(entries, spec);
  return {{"capture.log", entries_text(entries)}};
}

// ---- good_capture (test_bt4.py)
struct PhaseValues {
  double mean_x = 0.0;
  double mean_y = 0.0;
  int is_calibrated = 1;
  int samples = 30;  // SAMPLES: 0.6 s at 50 Hz
};

void add_phase_lines(std::vector<LogEntry>& entries, const std::string& name, const PhaseValues& values, double t_s) {
  entries.push_back({t_s, "pc", "phase," + name});
  for (int i = 0; i < values.samples; ++i) {
    entries.push_back({t_s + 0.01 * (i + 1), "receiver",
                       "rx," + std::to_string(i) + "," + std::to_string(i * 20000) + "," +
                           fixed_text(values.mean_x, 2) + "," + fixed_text(values.mean_y, 2) + "," +
                           std::to_string(values.is_calibrated)});
  }
  entries.push_back({t_s + 0.01 * (values.samples + 1), "pc", "phase_end"});
}

std::map<std::string, std::string> b_t4_files(const Json& spec) {
  std::map<std::string, std::optional<PhaseValues>> values{
      {"hold_a", PhaseValues{0.2, -0.3}},  {"right", PhaseValues{15.0, 2.0}},   {"left", PhaseValues{-14.0, -1.0}},
      {"forward", PhaseValues{1.0, 16.0}}, {"back", PhaseValues{-1.0, -15.0}}, {"position_b", PhaseValues{9.0, -6.0}},
      {"hold_b", PhaseValues{-0.4, 0.5}}};
  if (spec.contains("overrides")) {
    for (const auto& [phase, value] : spec.at("overrides").items()) {
      if (value.is_null()) {
        values[phase] = std::nullopt;
      } else if (value.is_array()) {
        values[phase] = PhaseValues{value[0].get<double>(), value[1].get<double>()};
      } else {
        values[phase] = PhaseValues{value.at("mean_x").get<double>(), value.at("mean_y").get<double>(),
                                    value.value("is_calibrated", 1), value.value("samples", 30)};
      }
    }
  }
  std::vector<LogEntry> entries{{0.1, "pc", "calibrate"},     {0.11, "receiver", "ok,calibrate,1000"},
                                {0.5, "glove", "motor_on,4,7000"}, {18.5, "pc", "calibrate"},
                                {18.51, "receiver", "ok,calibrate,2000"}, {18.9, "glove", "motor_on,4,9000"}};
  for (std::size_t index = 0; index < bt4::kPhases.size(); ++index) {
    const std::string phase(bt4::kPhases[index]);
    if (values.at(phase)) {
      add_phase_lines(entries, phase, *values.at(phase), 1.0 + 3.0 * static_cast<double>(index));
    }
  }
  remove_texts(entries, spec);
  if (spec.contains("extra_entries")) {
    for (const auto& extra : spec.at("extra_entries")) {
      entries.push_back({extra[0].get<double>(), extra[1].get<std::string>(), extra[2].get<std::string>()});
    }
    sort_by_time(entries);
  }
  return {{"capture.log", entries_text(entries)}};
}

}  // namespace

std::map<std::string, std::string> input_files(const std::string& test_id, const Json& spec) {
  if (test_id == "B-T1") {
    return b_t1_files(spec);
  }
  if (test_id == "B-T2") {
    return b_t2_files(spec);
  }
  if (test_id == "B-T3") {
    return b_t3_files(spec);
  }
  if (test_id == "B-T4") {
    return b_t4_files(spec);
  }
  throw std::invalid_argument("no scenarios for " + test_id);
}

std::string fnv1a64(std::string_view bytes) {
  std::uint64_t hash = 0xcbf29ce484222325ULL;
  for (const char byte : bytes) {
    hash ^= static_cast<unsigned char>(byte);
    hash *= 0x100000001b3ULL;
  }
  std::array<char, 17> text{};
  std::snprintf(text.data(), text.size(), "%016llx", static_cast<unsigned long long>(hash));
  return std::string(text.data(), 16);
}

}  // namespace ondos::glove_controller::requirement_tests::scenarios
