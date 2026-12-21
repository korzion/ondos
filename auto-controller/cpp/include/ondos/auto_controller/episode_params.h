// EpisodeParams: the parameters of one TrainEnv episode, drawn at reset (IF-08, Parameters and randomisation). The
// names are the names of the IF-08 table.
//
// Randomising them keeps the AI from fitting one exact simulated platform, so it also works on the real one (D.10,
// first risk).
#pragma once

#include <array>

#include "ondos/auto_controller/train_env_config.h"
#include "ondos/auto_controller/train_random.h"
#include "ondos/json.h"

namespace ondos::auto_controller {

// Values that stay fixed during one episode. Offsets are {x, y}, one value for each axis.
struct EpisodeParams {
  double friction_coeff = 0.0;
  double restitution = 0.0;
  double latency_ms = 0.0;
  double noise_std_mm = 0.0;
  std::array<double, 2> tilt_offset_deg{};
  std::array<double, 2> start_offset_mm{};
  double step_dt_s = 0.0;
};

// The nominal values, for reset with randomize = false.
EpisodeParams nominal_episode_params(const TrainEnvConfig& config, double cell_size_mm);

// Values drawn uniformly from the ranges in the config, in the order of the fields; random comes from reset(seed), so
// a seed repeats an episode.
EpisodeParams random_episode_params(const TrainEnvConfig& config, TrainRandom& random, double cell_size_mm);

// The values of an episode, for the reset info (IF-08). They are not saved per episode: the same seed draws them again.
Json to_json(const EpisodeParams& params);

}  // namespace ondos::auto_controller
