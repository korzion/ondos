// AIController of D · Auto Controller (design document D.5, issue #313): loads exported JSON model
// weights and metadata (<model_version>.weights.json and <model_version>.json) and evaluates the MLP
// without PyTorch at runtime.
#pragma once

#include <array>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "ondos/auto_controller/action_scaling.h"
#include "ondos/auto_controller/observation_builder.h"
#include "ondos/generated/messages.h"
#include "ondos/json.h"

namespace ondos::auto_controller {

// Raised when a model cannot be loaded because its files are missing, malformed, or incompatible (ai/status = no_model).
class ModelLoadError : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

// Raised when act() or observation_builder() is called before load() succeeds.
class NoModelError : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

// Raised when the observation input or computed action contains a non-finite number (D.8).
class InvalidActionError : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

// True when text matches <ppo|bc>-<YYYYMMDD>-<n>.
[[nodiscard]] bool is_model_version(std::string_view text);

// Policy corresponding to a model_version prefix ("ppo" -> kRl, "bc" -> kImitation).
// Throws std::invalid_argument if model_version does not match the naming scheme.
[[nodiscard]] msg::Policy policy_of(std::string_view model_version);

[[nodiscard]] std::filesystem::path weights_file(const std::filesystem::path& models_dir,
                                                   std::string_view model_version);

[[nodiscard]] std::filesystem::path metadata_file(const std::filesystem::path& models_dir,
                                                    std::string_view model_version);

// Returns every complete model (<version>.weights.json + <version>.json) in models_dir, oldest first.
[[nodiscard]] std::vector<std::string> list_model_versions(const std::filesystem::path& models_dir);

// Returns the newest complete model_version in models_dir, or std::nullopt if none exists.
[[nodiscard]] std::optional<std::string> newest_model_version(const std::filesystem::path& models_dir);

// Loads an exported policy network and evaluates normalized actions (-1..1 per axis).
// Runtime: ObservationBuilder::build() -> AIController::act() -> to_target_tilt_deg() -> OutputShaper::shape().
class AIController {
 public:
  explicit AIController(std::filesystem::path models_dir);

  // Loads model_version, or the newest complete model when omitted.
  // Throws ModelLoadError on failure; any previously loaded model remains active.
  void load(const std::optional<std::string>& model_version = std::nullopt);

  [[nodiscard]] bool is_loaded() const;
  [[nodiscard]] std::optional<std::string> model_version() const;
  [[nodiscard]] std::optional<msg::Policy> policy() const;
  [[nodiscard]] const ObservationBuilder& observation_builder() const;

  // Computes the clipped normalized action (-1..1 per axis) for observation.
  // Throws NoModelError before load() and InvalidActionError on non-finite input/output.
  [[nodiscard]] NormalizedAction act(const Observation& observation) const;

 private:
  static constexpr std::size_t kObservationKeyCount = 7;

  enum class Activation { kNone, kTanh };

  enum class InputSlot { kTargetPoints, kTargetTiltX, kTargetTiltY, kTiltX, kTiltY, kVx, kVy };

  struct Layer {
    Activation activation = Activation::kNone;
    std::size_t input_dim = 0;
    std::size_t output_dim = 0;
    std::vector<double> biases;
    std::vector<double> weights;  // row-major, size output_dim * input_dim
  };

  struct LoadedModel {
    std::string model_version;
    msg::Policy policy = msg::Policy::kRl;
    ObservationBuilder observation_builder;
    std::array<InputSlot, kObservationKeyCount> input_order{};
    std::size_t max_layer_width = 0;
    double output_min = -1.0;
    double output_max = 1.0;
    std::vector<Layer> layers;
  };

  static Layer parse_layer(const std::filesystem::path& path, const Json& layer_json,
                           std::size_t expected_input_dim);

  std::filesystem::path models_dir_;
  std::optional<LoadedModel> loaded_;
};

}  // namespace ondos::auto_controller
