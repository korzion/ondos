#include "target_checks.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <sstream>
#include <stdexcept>
#include <string_view>

#include "ondos/generated/topics.h"

namespace ondos::tilting_platform::requirement_tests {
namespace {

constexpr std::string_view kLiveWriter = "auto_controller";
constexpr std::string_view kReplayWriter = "replay";

// True for the first allowed value, false for the second one.
bool is_first_of(const Json& fields, const std::string& key, std::string_view first, std::string_view second) {
  const std::string value = fields.at(key).get<std::string>();
  if (value != first && value != second) {
    throw std::invalid_argument("cases.json: " + key + " is '" + value + "', not '" + std::string(first) + "' or '" +
                                std::string(second) + "'");
  }
  return value == first;
}

template <typename Enum>
Enum enum_from(const Json& fields, const std::string& key) {
  const std::string text = fields.at(key).get<std::string>();
  Enum value{};
  if (!from_string(text, value)) {
    throw std::invalid_argument("cases.json: " + key + " has the unknown value '" + text + "'");
  }
  return value;
}

TargetCase target_case_from(const Json& fields) {
  TargetCase target_case;
  target_case.name = fields.at("name").get<std::string>();
  target_case.target_x_deg = fields.at("target").at(0).get<double>();
  target_case.target_y_deg = fields.at("target").at(1).get<double>();
  target_case.is_applied_expected = is_first_of(fields, "expect", "applied", "rejected");
  target_case.state = enum_from<msg::State>(fields, "state");
  target_case.mode = enum_from<msg::Mode>(fields, "mode");
  target_case.maze_id = fields.at("maze_id").get<std::string>();
  target_case.game_state_age_ms = fields.at("game_state_age_ms").get<double>();
  target_case.is_ai_target = is_first_of(fields, "topic", topics::kAiTargetTilt, topics::kControlTargetTilt);
  target_case.is_replay = is_first_of(fields, "writer", kReplayWriter, kLiveWriter);
  target_case.target_maze_id = fields.at("target_maze_id").get<std::string>();
  return target_case;
}

double largest_applied_tilt_deg(const msg::PlatformState& state) {
  return std::max(std::abs(state.applied_tilt_x_deg), std::abs(state.applied_tilt_y_deg));
}

}  // namespace

std::vector<TargetCase> target_cases_from(const Json& cases_file) {
  std::vector<TargetCase> cases;
  for (const Json& changes : cases_file.at("cases")) {
    Json fields = cases_file.at("defaults");
    fields.update(changes);
    cases.push_back(target_case_from(fields));
  }
  return cases;
}

bool is_level(const msg::PlatformState& state, double tolerance_deg) {
  return largest_applied_tilt_deg(state) <= tolerance_deg;
}

CheckResult check_applied(const TargetCase& target_case, const std::vector<msg::PlatformState>& states,
                          double max_tilt_deg, double tolerance_deg) {
  const std::string name = target_case.name + ": applied";
  if (states.empty()) {
    return {name, false, "no platform/state during the stream"};
  }
  const double want_x_deg = std::clamp(target_case.target_x_deg, -max_tilt_deg, max_tilt_deg);
  const double want_y_deg = std::clamp(target_case.target_y_deg, -max_tilt_deg, max_tilt_deg);
  const msg::PlatformSource want_source =
      target_case.is_ai_target ? msg::PlatformSource::kAi : msg::PlatformSource::kSimple;
  const msg::PlatformState& last = states.back();
  const auto beyond_count = std::count_if(states.begin(), states.end(), [&](const msg::PlatformState& state) {
    return largest_applied_tilt_deg(state) > max_tilt_deg + tolerance_deg;
  });
  const bool ok = last.source == want_source && std::abs(last.applied_tilt_x_deg - want_x_deg) <= tolerance_deg &&
                  std::abs(last.applied_tilt_y_deg - want_y_deg) <= tolerance_deg && beyond_count == 0;
  std::ostringstream detail;
  detail << "target (" << target_case.target_x_deg << ", " << target_case.target_y_deg << ") -> want (" << want_x_deg
         << ", " << want_y_deg << ") from " << to_string(want_source) << "; got (" << fixed(last.applied_tilt_x_deg, 2)
         << ", " << fixed(last.applied_tilt_y_deg, 2) << ") from " << to_string(last.source);
  if (beyond_count > 0) {
    detail << "; " << beyond_count << " messages beyond max_tilt_deg";
  }
  return {name, ok, detail.str()};
}

CheckResult check_rejected(const TargetCase& target_case, const std::vector<msg::PlatformState>& states,
                           double tolerance_deg) {
  const std::string name = target_case.name + ": rejected";
  if (states.empty()) {
    return {name, false, "no platform/state during the stream"};
  }
  std::size_t followed_count = 0;
  double worst_deg = 0.0;
  for (const msg::PlatformState& state : states) {
    const bool has_followed = state.source != msg::PlatformSource::kNone || !is_level(state, tolerance_deg);
    followed_count += has_followed ? 1 : 0;
    worst_deg = std::max(worst_deg, largest_applied_tilt_deg(state));
  }
  return {name, followed_count == 0,
          std::to_string(states.size()) + " platform/state, " + std::to_string(followed_count) +
              " followed the target, largest applied tilt " + fixed(worst_deg, 2) + " deg"};
}

}  // namespace ondos::tilting_platform::requirement_tests
