#include "ondos/auto_controller/episode_params.h"

namespace ondos::auto_controller {
namespace {

// A uniform value between random_min and random_max.
double draw(TrainRandom& random, const RandomisedParameter& parameter) {
  return random.uniform(parameter.random_min, parameter.random_max);
}

}  // namespace

EpisodeParams nominal_episode_params(const TrainEnvConfig& config, double cell_size_mm) {
  const double start_offset_mm = config.start_offset_cells.nominal * cell_size_mm;
  EpisodeParams params;
  params.friction_coeff = config.friction_coeff.nominal;
  params.restitution = config.restitution.nominal;
  params.latency_ms = config.latency_ms.nominal;
  params.noise_std_mm = config.noise_std_mm.nominal;
  params.tilt_offset_deg = {config.tilt_offset_deg.nominal, config.tilt_offset_deg.nominal};
  params.start_offset_mm = {start_offset_mm, start_offset_mm};
  params.step_dt_s = config.step_dt_s.nominal;
  return params;
}

EpisodeParams random_episode_params(const TrainEnvConfig& config, TrainRandom& random, double cell_size_mm) {
  // One statement per value, so the values are drawn in this order on every compiler.
  EpisodeParams params;
  params.friction_coeff = draw(random, config.friction_coeff);
  params.restitution = draw(random, config.restitution);
  params.latency_ms = draw(random, config.latency_ms);
  params.noise_std_mm = draw(random, config.noise_std_mm);
  params.tilt_offset_deg[0] = draw(random, config.tilt_offset_deg);
  params.tilt_offset_deg[1] = draw(random, config.tilt_offset_deg);
  params.start_offset_mm[0] = draw(random, config.start_offset_cells) * cell_size_mm;
  params.start_offset_mm[1] = draw(random, config.start_offset_cells) * cell_size_mm;
  params.step_dt_s = draw(random, config.step_dt_s);
  return params;
}

Json to_json(const EpisodeParams& params) {
  return Json{
      {"friction_coeff", params.friction_coeff},
      {"restitution", params.restitution},
      {"latency_ms", params.latency_ms},
      {"noise_std_mm", params.noise_std_mm},
      {"tilt_offset_deg", Json::array({params.tilt_offset_deg[0], params.tilt_offset_deg[1]})},
      {"start_offset_mm", Json::array({params.start_offset_mm[0], params.start_offset_mm[1]})},
      {"step_dt_s", params.step_dt_s},
  };
}

}  // namespace ondos::auto_controller
