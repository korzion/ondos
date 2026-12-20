#include "ondos/auto_controller/train_env_config.h"

#include <cmath>
#include <fstream>
#include <functional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace ondos::auto_controller {
namespace {

constexpr char kCommentKey[] = "$comment";  // a JSON file has no comments; this key holds the explanation and is skipped
constexpr char kValueKey[] = "value";
constexpr char kNominalKey[] = "nominal";
constexpr char kRandomMinKey[] = "random_min";
constexpr char kRandomMaxKey[] = "random_max";
// A whole number of the file must fit an int; any count of TrainEnv is far below this.
constexpr double kLargestWholeNumber = 1e9;

// How each field of the file is read into TrainEnvConfig; the names are the IF-08 names, in the order of the struct.
using Reader = std::function<void(const std::string& name, const Json& entry, TrainEnvConfig& config)>;

double number_in(const std::string& name, const Json& entry, const char* key) {
  const auto found = entry.find(key);
  if (found == entry.end() || !found->is_number()) {
    throw std::invalid_argument("train env config: field " + name + " needs a number in \"" + key + "\"");
  }
  return found->get<double>();
}

Reader plain(double TrainEnvConfig::*member) {
  return [member](const std::string& name, const Json& entry, TrainEnvConfig& config) {
    if (entry.contains(kNominalKey)) {
      throw std::invalid_argument("train env config: field " + name + " is a value, not a randomised parameter");
    }
    config.*member = number_in(name, entry, kValueKey);
  };
}

Reader whole(int TrainEnvConfig::*member) {
  return [member](const std::string& name, const Json& entry, TrainEnvConfig& config) {
    if (entry.contains(kNominalKey)) {
      throw std::invalid_argument("train env config: field " + name + " is a value, not a randomised parameter");
    }
    const double value = number_in(name, entry, kValueKey);
    if (std::floor(value) != value || std::abs(value) > kLargestWholeNumber) {
      throw std::invalid_argument("train env config: field " + name + " must be a whole number");
    }
    config.*member = static_cast<int>(value);
  };
}

Reader randomised(RandomisedParameter TrainEnvConfig::*member) {
  return [member](const std::string& name, const Json& entry, TrainEnvConfig& config) {
    if (!entry.contains(kNominalKey)) {
      throw std::invalid_argument("train env config: field " + name + " is a randomised parameter and needs \"" +
                                  kNominalKey + "\"");
    }
    config.*member = RandomisedParameter{number_in(name, entry, kNominalKey), number_in(name, entry, kRandomMinKey),
                                         number_in(name, entry, kRandomMaxKey)};
  };
}

const std::vector<std::pair<std::string, Reader>>& readers() {
  static const std::vector<std::pair<std::string, Reader>> kReaders = {
      {"max_tilt_deg", plain(&TrainEnvConfig::max_tilt_deg)},
      {"max_tilt_speed_deg_s", plain(&TrainEnvConfig::max_tilt_speed_deg_s)},
      {"plate_width_mm", plain(&TrainEnvConfig::plate_width_mm)},
      {"plate_height_mm", plain(&TrainEnvConfig::plate_height_mm)},
      {"ball_mass_g", plain(&TrainEnvConfig::ball_mass_g)},
      {"friction_coeff", randomised(&TrainEnvConfig::friction_coeff)},
      {"restitution", randomised(&TrainEnvConfig::restitution)},
      {"latency_ms", randomised(&TrainEnvConfig::latency_ms)},
      {"noise_std_mm", randomised(&TrainEnvConfig::noise_std_mm)},
      {"tilt_offset_deg", randomised(&TrainEnvConfig::tilt_offset_deg)},
      {"step_dt_s", randomised(&TrainEnvConfig::step_dt_s)},
      {"start_offset_cells", randomised(&TrainEnvConfig::start_offset_cells)},
      {"filter_noise", plain(&TrainEnvConfig::filter_noise)},
      {"lost_timeout_ms", plain(&TrainEnvConfig::lost_timeout_ms)},
      {"occlusion_rate_per_s", plain(&TrainEnvConfig::occlusion_rate_per_s)},
      {"occlusion_wall_gap_mm", plain(&TrainEnvConfig::occlusion_wall_gap_mm)},
      {"occlusion_min_ms", plain(&TrainEnvConfig::occlusion_min_ms)},
      {"occlusion_max_ms", plain(&TrainEnvConfig::occlusion_max_ms)},
      {"frame_drop_chance", plain(&TrainEnvConfig::frame_drop_chance)},
      {"time_limit_s", plain(&TrainEnvConfig::time_limit_s)},
      {"exit_hold_frames", whole(&TrainEnvConfig::exit_hold_frames)},
      {"wall_hit_min_speed_mm_s", plain(&TrainEnvConfig::wall_hit_min_speed_mm_s)},
      {"progress_reward_per_mm", plain(&TrainEnvConfig::progress_reward_per_mm)},
      {"time_penalty_per_s", plain(&TrainEnvConfig::time_penalty_per_s)},
      {"wall_hit_penalty", plain(&TrainEnvConfig::wall_hit_penalty)},
      {"tilt_change_penalty_per_deg2", plain(&TrainEnvConfig::tilt_change_penalty_per_deg2)},
  };
  return kReaders;
}

std::string joined(const std::set<std::string>& names) {
  std::string text;
  for (const std::string& name : names) {
    text += (text.empty() ? "" : ", ") + name;
  }
  return "[" + text + "]";
}

Json randomised_json(const RandomisedParameter& parameter) {
  return Json{{kNominalKey, parameter.nominal},
              {kRandomMinKey, parameter.random_min},
              {kRandomMaxKey, parameter.random_max}};
}

}  // namespace

TrainEnvConfig train_env_config_from_json(const Json& data) {
  if (!data.is_object()) {
    throw std::invalid_argument("train env config: the file must hold a JSON object");
  }
  // A typo in a field name must not be ignored silently.
  std::set<std::string> missing;
  std::set<std::string> known;
  for (const auto& [name, reader] : readers()) {
    known.insert(name);
    if (!data.contains(name)) {
      missing.insert(name);
    }
  }
  if (!missing.empty()) {
    throw std::invalid_argument("train env config: missing field(s) " + joined(missing));
  }
  std::set<std::string> unknown;
  for (const auto& item : data.items()) {
    if (item.key() != kCommentKey && known.count(item.key()) == 0) {
      unknown.insert(item.key());
    }
  }
  if (!unknown.empty()) {
    throw std::invalid_argument("train env config: unknown field(s) " + joined(unknown));
  }

  TrainEnvConfig config;
  for (const auto& [name, reader] : readers()) {
    const Json& entry = data.at(name);
    if (!entry.is_object()) {
      throw std::invalid_argument("train env config: field " + name + " must be an object");
    }
    reader(name, entry, config);
  }
  return config;
}

TrainEnvConfig load_train_env_config(const std::filesystem::path& path) {
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    throw std::runtime_error("train env config: cannot read " + path.string());
  }
  std::ostringstream text;
  text << file.rdbuf();
  Json data;
  try {
    data = Json::parse(text.str());
  } catch (const Json::parse_error& error) {
    throw std::runtime_error("train env config: " + path.string() + " is not JSON: " + error.what());
  }
  try {
    return train_env_config_from_json(data);
  } catch (const std::invalid_argument& error) {
    throw std::invalid_argument(path.string() + ": " + error.what());
  }
}

Json to_json(const TrainEnvConfig& config) {
  return Json{
      {"max_tilt_deg", config.max_tilt_deg},
      {"max_tilt_speed_deg_s", config.max_tilt_speed_deg_s},
      {"plate_width_mm", config.plate_width_mm},
      {"plate_height_mm", config.plate_height_mm},
      {"ball_mass_g", config.ball_mass_g},
      {"friction_coeff", randomised_json(config.friction_coeff)},
      {"restitution", randomised_json(config.restitution)},
      {"latency_ms", randomised_json(config.latency_ms)},
      {"noise_std_mm", randomised_json(config.noise_std_mm)},
      {"tilt_offset_deg", randomised_json(config.tilt_offset_deg)},
      {"step_dt_s", randomised_json(config.step_dt_s)},
      {"start_offset_cells", randomised_json(config.start_offset_cells)},
      {"filter_noise", config.filter_noise},
      {"lost_timeout_ms", config.lost_timeout_ms},
      {"occlusion_rate_per_s", config.occlusion_rate_per_s},
      {"occlusion_wall_gap_mm", config.occlusion_wall_gap_mm},
      {"occlusion_min_ms", config.occlusion_min_ms},
      {"occlusion_max_ms", config.occlusion_max_ms},
      {"frame_drop_chance", config.frame_drop_chance},
      {"time_limit_s", config.time_limit_s},
      {"exit_hold_frames", config.exit_hold_frames},
      {"wall_hit_min_speed_mm_s", config.wall_hit_min_speed_mm_s},
      {"progress_reward_per_mm", config.progress_reward_per_mm},
      {"time_penalty_per_s", config.time_penalty_per_s},
      {"wall_hit_penalty", config.wall_hit_penalty},
      {"tilt_change_penalty_per_deg2", config.tilt_change_penalty_per_deg2},
  };
}

}  // namespace ondos::auto_controller
