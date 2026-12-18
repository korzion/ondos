#include "ondos/auto_controller/ai_controller.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <tuple>
#include <utility>

#include "ondos/auto_controller/observation_scales.h"

namespace ondos::auto_controller {
namespace {

namespace fs = std::filesystem;

constexpr std::string_view kWeightsSuffix = ".weights.json";
constexpr std::string_view kMetadataSuffix = ".json";
constexpr std::string_view kMethodPpo = "ppo";
constexpr std::string_view kMethodBc = "bc";
constexpr std::size_t kDateLength = 8;
constexpr std::size_t kActionDimensions = 2;
constexpr double kExpectedOutputMin = -1.0;
constexpr double kExpectedOutputMax = 1.0;

constexpr std::string_view kActivationTanh = "tanh";
constexpr std::string_view kActivationNone = "none";

constexpr char kFieldModelVersion[] = "model_version";
constexpr char kFieldPolicy[] = "policy";
constexpr char kFieldObservationScales[] = "observation_scales";
constexpr char kFieldTraining[] = "training";
constexpr char kFieldEvaluation[] = "evaluation";

constexpr char kFieldInputKeys[] = "input_keys";
constexpr char kFieldOutputMin[] = "output_min";
constexpr char kFieldOutputMax[] = "output_max";
constexpr char kFieldLayers[] = "layers";
constexpr char kFieldActivation[] = "activation";
constexpr char kFieldBiases[] = "biases";
constexpr char kFieldWeights[] = "weights";

struct VersionParts {
  std::string method;
  std::string date;
  std::uint64_t number = 0;
};

bool is_ascii_digits(std::string_view text) {
  return !text.empty() && std::all_of(text.begin(), text.end(), [](unsigned char c) { return c >= '0' && c <= '9'; });
}

bool parse_version_parts(std::string_view text, VersionParts& out) {
  const std::size_t first_dash = text.find('-');
  if (first_dash == std::string_view::npos) {
    return false;
  }
  const std::string_view method = text.substr(0, first_dash);
  if (method != kMethodPpo && method != kMethodBc) {
    return false;
  }
  const std::size_t second_dash = text.find('-', first_dash + 1);
  if (second_dash == std::string_view::npos) {
    return false;
  }
  const std::string_view date = text.substr(first_dash + 1, second_dash - first_dash - 1);
  const std::string_view num_text = text.substr(second_dash + 1);
  if (date.size() != kDateLength || !is_ascii_digits(date) || !is_ascii_digits(num_text)) {
    return false;
  }
  std::uint64_t number = 0;
  const auto parsed = std::from_chars(num_text.data(), num_text.data() + num_text.size(), number);
  if (parsed.ec != std::errc{} || parsed.ptr != num_text.data() + num_text.size()) {
    return false;
  }
  out.method = std::string(method);
  out.date = std::string(date);
  out.number = number;
  return true;
}

Json read_json_object(const fs::path& path, std::string_view kind) {
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    throw ModelLoadError(path.u8string() + ": " + std::string(kind) + " not found");
  }
  Json data;
  try {
    data = Json::parse(input);
  } catch (const Json::exception& error) {
    throw ModelLoadError(path.u8string() + ": invalid JSON (" + error.what() + ")");
  }
  if (!data.is_object()) {
    throw ModelLoadError(path.u8string() + ": top level must be a JSON object");
  }
  return data;
}

const Json& require_field(const fs::path& path, const Json& object, const char* name) {
  const auto it = object.find(name);
  if (it == object.end()) {
    throw ModelLoadError(path.u8string() + ": missing field \"" + name + "\"");
  }
  return *it;
}

std::string require_string_field(const fs::path& path, const Json& object, const char* name) {
  const Json& value = require_field(path, object, name);
  if (!value.is_string()) {
    throw ModelLoadError(path.u8string() + ": field \"" + name + "\" must be a string");
  }
  return value.get<std::string>();
}

double require_finite_number(const fs::path& path, const Json& value, std::string_view label) {
  if (!value.is_number()) {
    throw ModelLoadError(path.u8string() + ": " + std::string(label) + " must be a number");
  }
  const double result = value.get<double>();
  if (!std::isfinite(result)) {
    throw ModelLoadError(path.u8string() + ": " + std::string(label) + " must be finite");
  }
  return result;
}

template <std::size_t N>
void reject_unknown_fields(const fs::path& path, const Json& object, const std::array<const char*, N>& allowed) {
  for (const auto& item : object.items()) {
    const bool known = std::any_of(allowed.begin(), allowed.end(),
                                   [&item](const char* name) { return item.key() == name; });
    if (!known) {
      throw ModelLoadError(path.u8string() + ": unknown field \"" + item.key() + "\"");
    }
  }
}

ObservationBuilder load_metadata(const fs::path& path, std::string_view version, msg::Policy expected_policy) {
  const Json meta = read_json_object(path, "model JSON");
  constexpr std::array<const char*, 5> kAllowedFields = {
      kFieldModelVersion, kFieldPolicy, kFieldObservationScales, kFieldTraining, kFieldEvaluation,
  };
  reject_unknown_fields(path, meta, kAllowedFields);

  if (require_string_field(path, meta, kFieldModelVersion) != version) {
    throw ModelLoadError(path.u8string() + ": model_version does not match \"" + std::string(version) + "\"");
  }
  if (require_string_field(path, meta, kFieldPolicy) != msg::to_string(expected_policy)) {
    throw ModelLoadError(path.u8string() + ": policy does not match " + std::string(version));
  }
  const Json& scales_json = require_field(path, meta, kFieldObservationScales);
  try {
    return ObservationBuilder(ObservationScales::from_json(scales_json));
  } catch (const std::invalid_argument& error) {
    throw ModelLoadError(path.u8string() + ": " + error.what());
  }
}

double clamp_value(double value, double low, double high) {
  return std::min(high, std::max(low, value));
}

void push_finite(float value, const std::string& model_version, std::vector<double>& out) {
  const double widened = static_cast<double>(value);
  if (!std::isfinite(widened)) {
    throw InvalidActionError("non-finite observation input for model " + model_version);
  }
  out.push_back(widened);
}

}  // namespace

bool is_model_version(std::string_view text) {
  VersionParts ignored;
  return parse_version_parts(text, ignored);
}

msg::Policy policy_of(std::string_view model_version) {
  VersionParts parts;
  if (!parse_version_parts(model_version, parts)) {
    throw std::invalid_argument("invalid model_version \"" + std::string(model_version) + "\"");
  }
  return parts.method == kMethodPpo ? msg::Policy::kRl : msg::Policy::kImitation;
}

fs::path weights_file(const fs::path& models_dir, std::string_view model_version) {
  return models_dir / fs::u8path(std::string(model_version) + std::string(kWeightsSuffix));
}

fs::path metadata_file(const fs::path& models_dir, std::string_view model_version) {
  return models_dir / fs::u8path(std::string(model_version) + std::string(kMetadataSuffix));
}

std::vector<std::string> list_model_versions(const fs::path& models_dir) {
  std::error_code error;
  if (!fs::is_directory(models_dir, error)) {
    return {};
  }
  struct Entry {
    std::string version;
    VersionParts parts;
  };
  std::vector<Entry> found;
  for (const fs::directory_entry& item : fs::directory_iterator(models_dir, error)) {
    if (!item.is_regular_file(error)) {
      continue;
    }
    const std::string filename = item.path().filename().u8string();
    if (filename.size() <= kWeightsSuffix.size() ||
        filename.compare(filename.size() - kWeightsSuffix.size(), kWeightsSuffix.size(), kWeightsSuffix) != 0) {
      continue;
    }
    const std::string candidate = filename.substr(0, filename.size() - kWeightsSuffix.size());
    VersionParts parts;
    if (!parse_version_parts(candidate, parts)) {
      continue;
    }
    if (!fs::is_regular_file(metadata_file(models_dir, candidate), error)) {
      continue;
    }
    found.push_back(Entry{candidate, parts});
  }
  std::sort(found.begin(), found.end(), [](const Entry& a, const Entry& b) {
    return std::tie(a.parts.date, a.parts.number, a.parts.method) <
           std::tie(b.parts.date, b.parts.number, b.parts.method);
  });
  std::vector<std::string> versions;
  versions.reserve(found.size());
  for (Entry& entry : found) {
    versions.push_back(std::move(entry.version));
  }
  return versions;
}

std::optional<std::string> newest_model_version(const fs::path& models_dir) {
  const std::vector<std::string> versions = list_model_versions(models_dir);
  if (versions.empty()) {
    return std::nullopt;
  }
  return versions.back();
}

AIController::AIController(fs::path models_dir) : models_dir_(std::move(models_dir)) {}

AIController::Layer AIController::parse_layer(const fs::path& path, const Json& layer_json,
                                              std::size_t expected_input_dim) {
  if (!layer_json.is_object()) {
    throw ModelLoadError(path.u8string() + ": layer must be an object");
  }
  constexpr std::array<const char*, 3> kLayerFields = {kFieldActivation, kFieldBiases, kFieldWeights};
  reject_unknown_fields(path, layer_json, kLayerFields);

  const std::string activation_text = require_string_field(path, layer_json, kFieldActivation);
  Activation activation = Activation::kNone;
  if (activation_text == kActivationTanh) {
    activation = Activation::kTanh;
  } else if (activation_text != kActivationNone) {
    throw ModelLoadError(path.u8string() + ": unknown activation \"" + activation_text + "\"");
  }

  const Json& biases_json = require_field(path, layer_json, kFieldBiases);
  const Json& rows_json = require_field(path, layer_json, kFieldWeights);
  if (!biases_json.is_array() || biases_json.empty()) {
    throw ModelLoadError(path.u8string() + ": layer biases must be a non-empty array");
  }
  if (!rows_json.is_array() || rows_json.size() != biases_json.size()) {
    throw ModelLoadError(path.u8string() + ": layer weights row count must match biases");
  }

  Layer layer;
  layer.activation = activation;
  layer.input_dim = expected_input_dim;
  layer.output_dim = biases_json.size();
  layer.biases.reserve(layer.output_dim);
  for (const Json& bias : biases_json) {
    layer.biases.push_back(require_finite_number(path, bias, "layer bias"));
  }
  layer.weights.reserve(layer.output_dim * layer.input_dim);
  for (const Json& row : rows_json) {
    if (!row.is_array() || row.size() != layer.input_dim) {
      throw ModelLoadError(path.u8string() + ": layer weight row size mismatch");
    }
    for (const Json& weight : row) {
      layer.weights.push_back(require_finite_number(path, weight, "layer weight"));
    }
  }
  return layer;
}

void AIController::load(const std::optional<std::string>& model_version) {
  std::string target_version;
  if (!model_version.has_value() || model_version->empty()) {
    const std::optional<std::string> newest = newest_model_version(models_dir_);
    if (!newest.has_value()) {
      throw ModelLoadError("no complete model in " + models_dir_.u8string());
    }
    target_version = *newest;
  } else {
    target_version = *model_version;
  }

  if (!is_model_version(target_version)) {
    throw ModelLoadError("\"" + target_version + "\" is not a model_version (<method>-<YYYYMMDD>-<n>)");
  }

  const msg::Policy expected_policy = policy_of(target_version);
  ObservationBuilder obs_builder =
      load_metadata(metadata_file(models_dir_, target_version), target_version, expected_policy);

  const fs::path w_path = weights_file(models_dir_, target_version);
  const Json w_json = read_json_object(w_path, "weights JSON");
  constexpr std::array<const char*, 5> kWeightsFields = {
      kFieldModelVersion, kFieldInputKeys, kFieldOutputMin, kFieldOutputMax, kFieldLayers,
  };
  reject_unknown_fields(w_path, w_json, kWeightsFields);

  if (require_string_field(w_path, w_json, kFieldModelVersion) != target_version) {
    throw ModelLoadError(w_path.u8string() + ": model_version does not match \"" + target_version + "\"");
  }

  const Json& keys_json = require_field(w_path, w_json, kFieldInputKeys);
  if (!keys_json.is_array()) {
    throw ModelLoadError(w_path.u8string() + ": input_keys must be an array");
  }
  std::vector<std::string> keys;
  keys.reserve(keys_json.size());
  for (const Json& key : keys_json) {
    if (!key.is_string()) {
      throw ModelLoadError(w_path.u8string() + ": every input_key must be a string");
    }
    keys.push_back(key.get<std::string>());
  }
  std::size_t current_dim = 0;
  try {
    current_dim = network_input(Observation{}, keys).size();
  } catch (const std::invalid_argument& error) {
    throw ModelLoadError(w_path.u8string() + ": " + error.what());
  }

  struct SlotMapping {
    std::string_view key;
    InputSlot slot;
  };
  constexpr std::array<SlotMapping, kObservationKeyCount> kSlotMappings = {{
      {"target_points_mm", InputSlot::kTargetPoints},
      {"target_tilt_x_deg", InputSlot::kTargetTiltX},
      {"target_tilt_y_deg", InputSlot::kTargetTiltY},
      {"tilt_x_deg", InputSlot::kTiltX},
      {"tilt_y_deg", InputSlot::kTiltY},
      {"vx_mm_s", InputSlot::kVx},
      {"vy_mm_s", InputSlot::kVy},
  }};
  std::array<InputSlot, kObservationKeyCount> input_order{};
  for (std::size_t i = 0; i < kObservationKeyCount; ++i) {
    const auto found = std::find_if(kSlotMappings.begin(), kSlotMappings.end(),
                                    [&](const SlotMapping& mapping) { return mapping.key == keys[i]; });
    if (found == kSlotMappings.end()) {
      throw ModelLoadError(w_path.u8string() + ": unknown observation key \"" + keys[i] + "\"");
    }
    input_order[i] = found->slot;
  }

  const double output_min =
      require_finite_number(w_path, require_field(w_path, w_json, kFieldOutputMin), kFieldOutputMin);
  const double output_max =
      require_finite_number(w_path, require_field(w_path, w_json, kFieldOutputMax), kFieldOutputMax);
  if (output_min != kExpectedOutputMin || output_max != kExpectedOutputMax) {
    throw ModelLoadError(w_path.u8string() + ": output bounds must be [-1, 1]");
  }

  const Json& layers_json = require_field(w_path, w_json, kFieldLayers);
  if (!layers_json.is_array() || layers_json.empty()) {
    throw ModelLoadError(w_path.u8string() + ": layers must be a non-empty array");
  }

  std::size_t max_width = current_dim;
  std::vector<Layer> parsed_layers;
  parsed_layers.reserve(layers_json.size());
  for (const Json& layer_json : layers_json) {
    Layer layer = parse_layer(w_path, layer_json, current_dim);
    current_dim = layer.output_dim;
    max_width = std::max(max_width, layer.output_dim);
    parsed_layers.push_back(std::move(layer));
  }
  if (current_dim != kActionDimensions) {
    throw ModelLoadError(w_path.u8string() + ": final layer output must have size " +
                         std::to_string(kActionDimensions));
  }

  LoadedModel candidate{
      std::move(target_version),
      expected_policy,
      std::move(obs_builder),
      input_order,
      max_width,
      output_min,
      output_max,
      std::move(parsed_layers),
  };
  loaded_ = std::move(candidate);
}

bool AIController::is_loaded() const { return loaded_.has_value(); }

std::optional<std::string> AIController::model_version() const {
  if (!loaded_.has_value()) {
    return std::nullopt;
  }
  return loaded_->model_version;
}

std::optional<msg::Policy> AIController::policy() const {
  if (!loaded_.has_value()) {
    return std::nullopt;
  }
  return loaded_->policy;
}

const ObservationBuilder& AIController::observation_builder() const {
  if (!loaded_.has_value()) {
    throw NoModelError("no model loaded");
  }
  return loaded_->observation_builder;
}

NormalizedAction AIController::act(const Observation& observation) const {
  if (!loaded_.has_value()) {
    throw NoModelError("no model loaded");
  }
  std::vector<double> current;
  std::vector<double> next;
  current.reserve(loaded_->max_layer_width);
  next.reserve(loaded_->max_layer_width);

  for (const InputSlot slot : loaded_->input_order) {
    switch (slot) {
      case InputSlot::kTargetPoints:
        for (const auto& point : observation.target_points_mm) {
          push_finite(point[0], loaded_->model_version, current);
          push_finite(point[1], loaded_->model_version, current);
        }
        break;
      case InputSlot::kTargetTiltX:
        push_finite(observation.target_tilt_x_deg, loaded_->model_version, current);
        break;
      case InputSlot::kTargetTiltY:
        push_finite(observation.target_tilt_y_deg, loaded_->model_version, current);
        break;
      case InputSlot::kTiltX:
        push_finite(observation.tilt_x_deg, loaded_->model_version, current);
        break;
      case InputSlot::kTiltY:
        push_finite(observation.tilt_y_deg, loaded_->model_version, current);
        break;
      case InputSlot::kVx:
        push_finite(observation.vx_mm_s, loaded_->model_version, current);
        break;
      case InputSlot::kVy:
        push_finite(observation.vy_mm_s, loaded_->model_version, current);
        break;
    }
  }

  for (const Layer& layer : loaded_->layers) {
    next.resize(layer.output_dim);
    for (std::size_t row = 0; row < layer.output_dim; ++row) {
      double sum = layer.biases[row];
      const double* row_weights = layer.weights.data() + (row * layer.input_dim);
      for (std::size_t col = 0; col < layer.input_dim; ++col) {
        sum += row_weights[col] * current[col];
      }
      if (layer.activation == Activation::kTanh) {
        sum = std::tanh(sum);
      }
      next[row] = sum;
    }
    current.swap(next);
  }

  const double raw_x = current[0];
  const double raw_y = current[1];
  if (!std::isfinite(raw_x) || !std::isfinite(raw_y)) {
    throw InvalidActionError("model " + loaded_->model_version + " returned a non-finite action");
  }
  return NormalizedAction{
      clamp_value(raw_x, loaded_->output_min, loaded_->output_max),
      clamp_value(raw_y, loaded_->output_min, loaded_->output_max),
  };
}

}  // namespace ondos::auto_controller
