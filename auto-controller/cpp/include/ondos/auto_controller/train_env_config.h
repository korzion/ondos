// TrainEnvConfig: Learning's own configuration of TrainEnv (IF-08, Parameters and randomisation).
//
// The numbers live in auto-controller/ai/config/train_env.json, not in the code, so a measured value only changes the
// file. The whole configuration is saved with each model (IF-08), see to_json().
#pragma once

#include <filesystem>

#include "ondos/json.h"

namespace ondos::auto_controller {

// A parameter of the IF-08 table that is drawn at reset: its nominal value and the range a value is drawn from.
struct RandomisedParameter {
  double nominal = 0.0;
  double random_min = 0.0;
  double random_max = 0.0;
};

// Contents of config/train_env.json, with the names of the IF-08 table.
struct TrainEnvConfig {
  double max_tilt_deg = 0.0;
  double max_tilt_speed_deg_s = 0.0;

  double plate_width_mm = 0.0;
  double plate_height_mm = 0.0;
  double ball_mass_g = 0.0;

  RandomisedParameter friction_coeff;
  RandomisedParameter restitution;
  RandomisedParameter latency_ms;
  RandomisedParameter noise_std_mm;
  RandomisedParameter tilt_offset_deg;
  RandomisedParameter step_dt_s;
  RandomisedParameter start_offset_cells;  // start_offset_mm in cell sizes: IF-08 gives ±cell_size/4

  double filter_noise = 0.0;
  double lost_timeout_ms = 0.0;
  double occlusion_rate_per_s = 0.0;
  double occlusion_wall_gap_mm = 0.0;
  double occlusion_min_ms = 0.0;
  double occlusion_max_ms = 0.0;
  double frame_drop_chance = 0.0;

  double time_limit_s = 0.0;
  int exit_hold_frames = 0;
  double wall_hit_min_speed_mm_s = 0.0;

  double progress_reward_per_mm = 0.0;
  double time_penalty_per_s = 0.0;
  double wall_hit_penalty = 0.0;
  double tilt_change_penalty_per_deg2 = 0.0;
};

// Reads the configuration file. Throws std::invalid_argument on a missing or unknown field, a field of the wrong kind
// (a value where a randomised parameter belongs, or the other way round) or a value that is not a number; a typo in a
// field name must not be ignored silently. std::runtime_error when the file cannot be read or is not JSON.
TrainEnvConfig load_train_env_config(const std::filesystem::path& path);
TrainEnvConfig train_env_config_from_json(const Json& data);

// All values, to be saved in the model's JSON beside the model file (D.5); a randomised parameter is an object with
// nominal, random_min and random_max.
Json to_json(const TrainEnvConfig& config);

}  // namespace ondos::auto_controller
