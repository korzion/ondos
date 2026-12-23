// Saving a trained model in the format of ai/models/ (auto-controller/ai/README.md, Model files): the weights of the
// policy network in <model_version>.weights.json and the metadata in <model_version>.json. AIController loads both.
#pragma once

#include <filesystem>
#include <string>
#include <string_view>

#include "ondos/auto_controller/mlp.h"
#include "ondos/auto_controller/observation_scales.h"
#include "ondos/json.h"

namespace ondos::auto_controller {

// What the metadata says about a new model.
struct ModelDescription {
  std::string method;  // "bc" or "ppo", the first part of the model_version
  ObservationScales observation_scales;
  Json training;  // how it was trained (free-form)
};

// Today as YYYYMMDD in local time, the second part of a model_version.
[[nodiscard]] std::string date_today();

// <method>-<date>-<n> with the next free n of that day. n counts over both methods, and a file that is there alone
// keeps its number, so a new model never overwrites another one.
[[nodiscard]] std::string next_model_version(std::string_view method, std::string_view date,
                                             const std::filesystem::path& models_dir);

// Writes both files into models_dir, which is made when it is missing; returns the new model_version. Throws
// std::invalid_argument for an unknown method and std::runtime_error when a file cannot be written.
std::string save_model(const Mlp& policy, const ModelDescription& description, std::string_view date,
                       const std::filesystem::path& models_dir);

// Replaces the evaluation in the metadata of a saved model; the other fields stay as they are.
void save_evaluation(const std::filesystem::path& models_dir, std::string_view model_version, const Json& evaluation);

// The policy network of a saved model, to train it further. Throws ModelLoadError for a model that AIController refuses
// and for one with other input_keys or activations than the models trained here.
[[nodiscard]] Mlp load_policy_network(const std::filesystem::path& models_dir, const std::string& model_version);

}  // namespace ondos::auto_controller
