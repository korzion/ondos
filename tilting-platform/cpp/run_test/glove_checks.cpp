#include "glove_checks.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <sstream>

#include "ondos/generated/messages.h"
#include "ondos/generated/topics.h"
#include "ondos/message.h"

namespace ondos::tilting_platform::requirement_tests {
namespace {

constexpr std::string_view kPlatformConfigKey = "platform";
constexpr std::string_view kReplayWriter = "replay";
constexpr std::string_view kGloveMode = "glove";
constexpr std::string_view kFaultNone = "none";

bool is_ascii_space(char ch) {
  return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == '\v' || ch == '\f';
}

bool has_non_space(std::string_view text) {
  return std::any_of(text.begin(), text.end(), [](char ch) { return !is_ascii_space(ch); });
}

std::optional<double> finite_number(const Json& value) {
  if (!value.is_number()) {
    return std::nullopt;
  }
  const double number = value.get<double>();
  if (!std::isfinite(number)) {
    return std::nullopt;
  }
  return number;
}

std::optional<double> finite_field(const Json& object, const char* key) {
  const auto it = object.find(key);
  if (it == object.end()) {
    return std::nullopt;
  }
  return finite_number(*it);
}

std::optional<bool> bool_field(const Json& object, const char* key) {
  const auto it = object.find(key);
  if (it == object.end() || !it->is_boolean()) {
    return std::nullopt;
  }
  return it->get<bool>();
}

std::optional<std::string> string_field(const Json& object, const char* key) {
  const auto it = object.find(key);
  if (it == object.end() || !it->is_string()) {
    return std::nullopt;
  }
  return it->get<std::string>();
}

std::string bool_text(const std::optional<bool>& value) {
  if (!value) {
    return "null";
  }
  return *value ? "true" : "false";
}

std::string string_text(const std::optional<std::string>& value) { return value ? *value : "null"; }

std::string format_errors(const std::vector<std::string>& errors) {
  if (errors.empty()) {
    return "";
  }
  const std::size_t count = std::min<std::size_t>(errors.size(), 2);
  std::ostringstream out;
  for (std::size_t i = 0; i < count; ++i) {
    if (i > 0) {
      out << "; ";
    }
    out << errors[i];
  }
  return out.str();
}

std::optional<std::string> check_a_t2_step(const std::string& name, const GloveStep& step, double t_start_s,
                                           double t_end_s, const std::vector<ObservedMessage>& glove_samples,
                                           const std::vector<ObservedMessage>& platform_samples,
                                           const AT2Params& params) {
  const double win_start = t_start_s + kAT2BoundaryMarginS;
  const double win_end = t_end_s - kAT2BoundaryMarginS;

  std::vector<const ObservedMessage*> g_win;
  for (const ObservedMessage& sample : glove_samples) {
    if (sample.t_recv_s >= win_start && sample.t_recv_s <= win_end) {
      g_win.push_back(&sample);
    }
  }
  if (g_win.empty()) {
    return name + ": missing glove samples in window";
  }

  for (const ObservedMessage* sample : g_win) {
    const auto hx = finite_field(sample->message, "hand_tilt_x_deg");
    const auto hy = finite_field(sample->message, "hand_tilt_y_deg");
    if (!hx || !hy) {
      return name + ": glove/state missing hand_tilt fields";
    }
    if (std::abs(*hx - step.hand_tilt_x_deg) > kAT2HandMatchTolDeg ||
        std::abs(*hy - step.hand_tilt_y_deg) > kAT2HandMatchTolDeg) {
      return name + ": glove/state (" + fixed(*hx, 2) + "," + fixed(*hy, 2) + ") != fixture (" +
             fixed(step.hand_tilt_x_deg, 2) + "," + fixed(step.hand_tilt_y_deg, 2) + ")";
    }
  }

  const double exp_x = expected_a_t2_tilt(step.hand_tilt_x_deg, params.glove_gain, params.deadzone_deg,
                                          params.max_tilt_deg);
  const double exp_y = expected_a_t2_tilt(step.hand_tilt_y_deg, params.glove_gain, params.deadzone_deg,
                                          params.max_tilt_deg);

  std::vector<const ObservedMessage*> post_settle;
  const double settle_start = t_start_s + params.settle_timeout_s;
  for (const ObservedMessage& sample : platform_samples) {
    if (sample.t_recv_s >= settle_start && sample.t_recv_s <= win_end) {
      post_settle.push_back(&sample);
    }
  }
  if (post_settle.empty()) {
    return name + ": no platform samples after settle_timeout_s";
  }

  for (const ObservedMessage* sample : post_settle) {
    const auto tx = finite_field(sample->message, "tilt_x_deg");
    const auto ty = finite_field(sample->message, "tilt_y_deg");
    if (!tx || !ty) {
      return name + ": platform/state missing tilt fields";
    }
    if (std::abs(*tx - exp_x) > params.tolerance_deg || std::abs(*ty - exp_y) > params.tolerance_deg) {
      return name + ": expected=(" + fixed(exp_x, 1) + "," + fixed(exp_y, 1) + ") imu=(" + fixed(*tx, 2) + "," +
             fixed(*ty, 2) + ")";
    }
  }
  return std::nullopt;
}

}  // namespace

double expected_a_t2_tilt(double hand_deg, double gain, double deadzone_deg, double max_tilt_deg) {
  const double mag = std::abs(hand_deg) - deadzone_deg;
  if (mag <= 0.0) {
    return 0.0;
  }
  return std::clamp(std::copysign(mag * gain, hand_deg), -max_tilt_deg, max_tilt_deg);
}

GloveFixtureValidation validate_a_t2_fixture(const Json& cfg) {
  if (!cfg.is_object()) {
    return {false, "invalid maze_id", std::nullopt};
  }
  const auto maze_id = string_field(cfg, "maze_id");
  if (!maze_id || !has_non_space(*maze_id)) {
    return {false, "invalid maze_id", std::nullopt};
  }
  const auto mode = string_field(cfg, "mode");
  if (!mode || *mode != kGloveMode) {
    return {false, "mode must be 'glove'", std::nullopt};
  }

  const auto tolerance_deg = finite_field(cfg, "tolerance_deg");
  if (!tolerance_deg || *tolerance_deg <= 0.0) {
    return {false, "invalid positive number 'tolerance_deg'", std::nullopt};
  }
  const auto settle_timeout_s = finite_field(cfg, "settle_timeout_s");
  if (!settle_timeout_s || *settle_timeout_s <= 0.0) {
    return {false, "invalid positive number 'settle_timeout_s'", std::nullopt};
  }
  const auto sample_rate_hz = finite_field(cfg, "sample_rate_hz");
  if (!sample_rate_hz || *sample_rate_hz <= 0.0) {
    return {false, "invalid positive number 'sample_rate_hz'", std::nullopt};
  }

  const auto steps_it = cfg.find("steps");
  if (steps_it == cfg.end() || !steps_it->is_array() || steps_it->empty()) {
    return {false, "steps must be a non-empty list", std::nullopt};
  }

  GloveFixture fixture;
  fixture.maze_id = *maze_id;
  fixture.mode = *mode;
  fixture.tolerance_deg = *tolerance_deg;
  fixture.settle_timeout_s = *settle_timeout_s;
  fixture.sample_rate_hz = *sample_rate_hz;
  fixture.steps.reserve(steps_it->size());

  for (std::size_t idx = 0; idx < steps_it->size(); ++idx) {
    const Json& raw = (*steps_it)[idx];
    if (!raw.is_object()) {
      return {false, "step " + std::to_string(idx + 1) + " has invalid fields or hold_s too short for settle_timeout_s",
              std::nullopt};
    }
    const auto hx = finite_field(raw, "hand_tilt_x_deg");
    const auto hy = finite_field(raw, "hand_tilt_y_deg");
    const auto hold_s = finite_field(raw, "hold_s");
    if (!hx || !hy || !hold_s || *hold_s <= *settle_timeout_s + kAT2BoundaryMarginS) {
      return {false, "step " + std::to_string(idx + 1) + " has invalid fields or hold_s too short for settle_timeout_s",
              std::nullopt};
    }
    const auto step_name = string_field(raw, "name");
    fixture.steps.push_back(GloveStep{step_name ? *step_name : "step_" + std::to_string(idx + 1), *hx, *hy, *hold_s});
  }

  const std::string detail = std::to_string(fixture.steps.size()) + " glove steps valid";
  return {true, detail, std::move(fixture)};
}

std::optional<GloveVariables> extract_a_t2_params(const std::vector<ObservedMessage>& observed) {
  std::optional<double> max_tilt_deg;
  std::optional<double> glove_gain;
  std::optional<double> deadzone_deg;
  const std::string spec_topic = topics::variables_spec(kPlatformConfigKey);

  for (const ObservedMessage& entry : observed) {
    if (entry.topic != spec_topic || !entry.message.is_object()) {
      continue;
    }
    const auto vars_it = entry.message.find("variables");
    if (vars_it == entry.message.end() || !vars_it->is_array()) {
      continue;
    }
    for (const Json& var : *vars_it) {
      if (!var.is_object()) {
        continue;
      }
      const auto name = string_field(var, "name");
      const auto value = finite_field(var, "value");
      if (!name || !value) {
        continue;
      }
      if (*name == "max_tilt_deg" && *value > 0.0) {
        max_tilt_deg = *value;
      } else if (*name == "glove_gain" && *value >= 0.0) {
        glove_gain = *value;
      } else if (*name == "glove_deadzone_deg" && *value >= 0.0) {
        deadzone_deg = *value;
      }
    }
  }

  if (!max_tilt_deg || !glove_gain || !deadzone_deg) {
    return std::nullopt;
  }
  return GloveVariables{*max_tilt_deg, *glove_gain, *deadzone_deg};
}

std::vector<ObservedMessage> live_topic_samples(const std::vector<ObservedMessage>& observed,
                                                std::string_view topic_name, std::optional<double> min_t_s) {
  std::vector<ObservedMessage> samples;
  for (const ObservedMessage& entry : observed) {
    if (entry.topic != topic_name || !entry.message.is_object()) {
      continue;
    }
    const auto writer = string_field(entry.message, "writer");
    if (writer && *writer == kReplayWriter) {
      continue;
    }
    if (min_t_s && entry.t_recv_s < *min_t_s) {
      continue;
    }
    samples.push_back(entry);
  }
  return samples;
}

AT2SafetyErrors check_a_t2_safety(const std::vector<ObservedMessage>& glove_samples,
                                  const std::vector<ObservedMessage>& platform_samples, double max_tilt_deg) {
  AT2SafetyErrors errors;

  for (std::size_t idx = 0; idx < glove_samples.size(); ++idx) {
    Json copy = glove_samples[idx].message;
    CheckLog log;
    if (!check_message(topics::kGloveState, copy, log)) {
      errors.schema_errors.push_back("glove[" + std::to_string(idx) + "]: " + log.rejection);
    }
  }

  for (std::size_t idx = 0; idx < platform_samples.size(); ++idx) {
    const Json& msg = platform_samples[idx].message;
    Json copy = msg;
    CheckLog log;
    if (!check_message(topics::kPlatformState, copy, log)) {
      errors.schema_errors.push_back("platform[" + std::to_string(idx) + "]: " + log.rejection);
      continue;
    }
    const bool is_e_stop = msg.at("is_e_stop").get<bool>();
    const std::string fault = msg.at("fault").get<std::string>();
    if (is_e_stop || fault != kFaultNone) {
      errors.fault_errors.push_back("platform[" + std::to_string(idx) +
                                    "]: is_e_stop=" + (is_e_stop ? "true" : "false") + ", fault=" + fault);
    }
    const double ax = msg.at("applied_tilt_x_deg").get<double>();
    const double ay = msg.at("applied_tilt_y_deg").get<double>();
    const double tx = msg.at("tilt_x_deg").get<double>();
    const double ty = msg.at("tilt_y_deg").get<double>();
    if (std::max(std::abs(ax), std::abs(ay)) > max_tilt_deg + kAT2AngleEpsDeg ||
        std::max(std::abs(tx), std::abs(ty)) > max_tilt_deg + kAT2ImuBoundTolDeg) {
      errors.bound_errors.push_back("platform[" + std::to_string(idx) + "]: applied=(" + fixed(ax, 2) + "," +
                                    fixed(ay, 2) + ") imu=(" + fixed(tx, 2) + "," + fixed(ty, 2) + ")");
    }
  }

  return errors;
}

std::vector<std::string> check_a_t2_state(const std::vector<ObservedMessage>& glove_samples,
                                          const std::vector<ObservedMessage>& platform_samples, double start_t_s) {
  std::vector<std::string> errors;
  const double check_after_s = start_t_s + kAT2StartupGraceS;

  for (std::size_t idx = 0; idx < glove_samples.size(); ++idx) {
    if (glove_samples[idx].t_recv_s < check_after_s) {
      continue;
    }
    const Json& msg = glove_samples[idx].message;
    const auto connected = bool_field(msg, "is_connected");
    const auto calibrated = bool_field(msg, "is_calibrated");
    if (!connected.value_or(false) || !calibrated.value_or(false)) {
      errors.push_back("glove[" + std::to_string(idx) + "]: connected=" + bool_text(connected) +
                       ", calibrated=" + bool_text(calibrated));
    }
  }

  for (std::size_t idx = 0; idx < platform_samples.size(); ++idx) {
    if (platform_samples[idx].t_recv_s < check_after_s) {
      continue;
    }
    const Json& msg = platform_samples[idx].message;
    const auto source = string_field(msg, "source");
    const auto mode = string_field(msg, "mode");
    const auto laptop = bool_field(msg, "is_laptop_connected");
    const auto glove = bool_field(msg, "is_glove_connected");
    if (source.value_or("") != kGloveMode || mode.value_or("") != kGloveMode || !laptop.value_or(false) ||
        !glove.value_or(false)) {
      errors.push_back("platform[" + std::to_string(idx) + "]: source=" + string_text(source) +
                       ", mode=" + string_text(mode) + ", laptop=" + bool_text(laptop) +
                       ", glove=" + bool_text(glove));
    }
  }

  return errors;
}

std::vector<std::string> check_a_t2_tracking(const std::vector<GloveStepWindow>& step_windows,
                                             const std::vector<ObservedMessage>& glove_samples,
                                             const std::vector<ObservedMessage>& platform_samples,
                                             const AT2Params& params) {
  std::vector<std::string> failures;
  for (std::size_t idx = 0; idx < step_windows.size(); ++idx) {
    const GloveStepWindow& window = step_windows[idx];
    const std::string name = window.step.name.empty() ? "step_" + std::to_string(idx + 1) : window.step.name;
    if (const auto err =
            check_a_t2_step(name, window.step, window.t_start_s, window.t_end_s, glove_samples, platform_samples, params)) {
      failures.push_back(*err);
    }
  }
  return failures;
}

std::vector<CheckResult> evaluate_a_t2(const GloveFixture& fixture, const std::vector<ObservedMessage>& observed,
                                       const std::vector<GloveStepWindow>& step_windows,
                                       const std::vector<std::string>& stream_errors) {
  std::vector<CheckResult> results;
  const std::optional<double> min_t_s =
      step_windows.empty() ? std::nullopt : std::optional<double>{step_windows.front().t_start_s};
  const std::vector<ObservedMessage> glove_samples = live_topic_samples(observed, topics::kGloveState, min_t_s);
  const std::vector<ObservedMessage> platform_samples = live_topic_samples(observed, topics::kPlatformState, min_t_s);

  const bool got_samples = stream_errors.empty() && !glove_samples.empty() && !platform_samples.empty();
  results.push_back({"received glove/state and platform/state samples", got_samples,
                     "errors=[" + format_errors(stream_errors) + "], glove=" + std::to_string(glove_samples.size()) +
                         ", platform=" + std::to_string(platform_samples.size())});
  if (glove_samples.empty() || platform_samples.empty() || !min_t_s) {
    return results;
  }

  const auto extracted = extract_a_t2_params(observed);
  std::string params_detail = "none";
  if (extracted) {
    params_detail = "max_tilt_deg=" + fixed(extracted->max_tilt_deg, 2) +
                    ", glove_gain=" + fixed(extracted->glove_gain, 2) +
                    ", glove_deadzone_deg=" + fixed(extracted->deadzone_deg, 2);
  }
  results.push_back({"platform/variables_spec provides glove params", extracted.has_value(), params_detail});
  if (!extracted) {
    return results;
  }

  const AT2Params params{extracted->max_tilt_deg, extracted->glove_gain, extracted->deadzone_deg, fixture.tolerance_deg,
                         fixture.settle_timeout_s};
  const AT2SafetyErrors safety = check_a_t2_safety(glove_samples, platform_samples, params.max_tilt_deg);
  const std::vector<std::string> state_err = check_a_t2_state(glove_samples, platform_samples, *min_t_s);
  const std::vector<std::string> track_err = check_a_t2_tracking(step_windows, glove_samples, platform_samples, params);

  results.push_back({"glove/state and platform/state pass IF-02 schema", safety.schema_errors.empty(),
                     format_errors(safety.schema_errors)});
  results.push_back({"glove/platform connection, calibration, source, and mode valid", state_err.empty(),
                     format_errors(state_err)});
  results.push_back({"zero e_stop or fault during test", safety.fault_errors.empty(),
                     format_errors(safety.fault_errors)});
  results.push_back({"tilts remain within +/-" + fixed(params.max_tilt_deg, 1) + " deg", safety.bound_errors.empty(),
                     format_errors(safety.bound_errors)});
  results.push_back({"plate follows hand tilt within +/-" + fixed(params.tolerance_deg, 1) + " deg",
                     step_windows.size() == fixture.steps.size() && track_err.empty(), format_errors(track_err)});
  return results;
}

}  // namespace ondos::tilting_platform::requirement_tests
