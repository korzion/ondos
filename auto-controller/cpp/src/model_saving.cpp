#include "ondos/auto_controller/model_saving.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <ctime>
#include <fstream>
#include <ios>
#include <stdexcept>
#include <vector>

#include "ondos/auto_controller/actor_critic.h"
#include "ondos/auto_controller/ai_controller.h"
#include "ondos/generated/messages.h"

namespace ondos::auto_controller {
namespace {

namespace fs = std::filesystem;

constexpr int kJsonIndent = 2;
constexpr std::size_t kNumberTextSize = 32;
constexpr std::size_t kDateTextSize = 16;
constexpr char kTanh[] = "tanh";
constexpr char kNoActivation[] = "none";
constexpr std::string_view kNumberSeparator = ", ";

void write_text(const fs::path& path, const std::string& text) {
  std::ofstream file(path, std::ios::binary);  // binary: the same file on Windows and Linux
  file << text;
  file.close();
  if (!file) {
    throw std::runtime_error("cannot write " + path.u8string());
  }
}

Json read_json(const fs::path& path) {
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    throw std::runtime_error("cannot read " + path.u8string());
  }
  return Json::parse(file);
}

// The shortest text that reads back as the same float; a double would need twice as many digits.
std::string number_text(float value) {
  std::array<char, kNumberTextSize> buffer{};
  const auto result = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
  return std::string(buffer.data(), result.ptr);
}

template <typename ValueAt>
std::string row_text(std::size_t count, const ValueAt& value_at) {
  std::string text = "[";
  for (std::size_t i = 0; i < count; ++i) {
    text += (i > 0 ? std::string(kNumberSeparator) : std::string()) + number_text(value_at(i));
  }
  return text + "]";
}

std::string layer_text(const Mlp& network, const Mlp::Layer& layer, const char* activation) {
  const std::vector<float>& parameters = network.parameters();
  std::string text = "  {\"activation\": " + Json(activation).dump() + ",\n   \"biases\": ";
  text += row_text(layer.output_count, [&](std::size_t i) { return parameters[layer.biases_offset + i]; });
  text += ",\n   \"weights\": [\n";
  for (std::size_t output = 0; output < layer.output_count; ++output) {
    text += "    " + row_text(layer.input_count, [&](std::size_t input) {
              return parameters[layer.weight_index(output, input)];
            });
    text += output + 1 < layer.output_count ? ",\n" : "\n";
  }
  return text + "   ]}";
}

// The text ai/weight_export.py writes: one row of weights per line, so the file can be read.
std::string weights_text(const Mlp& policy, const std::string& model_version) {
  std::string text = "{\n \"model_version\": " + Json(model_version).dump();
  text += ",\n \"input_keys\": " + Json(model_input_keys()).dump();
  text += ",\n \"output_min\": -1.0,\n \"output_max\": 1.0,\n \"layers\": [\n";
  const std::vector<Mlp::Layer>& layers = policy.layers();
  for (std::size_t i = 0; i < layers.size(); ++i) {
    const bool is_last = i + 1 == layers.size();
    text += layer_text(policy, layers[i], is_last ? kNoActivation : kTanh) + (is_last ? "\n" : ",\n");
  }
  return text + " ]\n}\n";
}

Json scales_json(const ObservationScales& scales) {
  return {{"velocity_mm_s", scales.velocity_mm_s},
          {"tilt_deg", scales.tilt_deg},
          {"target_offset_mm", scales.target_offset_mm}};
}

// The n of a file named <method>-<date>-<n>.<anything>, or 0.
std::uint64_t model_number(const fs::path& path, std::string_view date) {
  const std::string name = path.filename().u8string();
  const std::string version = name.substr(0, name.find('.'));
  if (!is_model_version(version) || version.find("-" + std::string(date) + "-") == std::string::npos) {
    return 0;
  }
  const char* digits = version.data() + version.rfind('-') + 1;
  std::uint64_t number = 0;
  std::from_chars(digits, version.data() + version.size(), number);
  return number;
}

}  // namespace

std::string date_today() {
  const std::time_t now = std::time(nullptr);
  std::tm local{};
#ifdef _WIN32
  const bool is_known = localtime_s(&local, &now) == 0;
#else
  const bool is_known = localtime_r(&now, &local) != nullptr;
#endif
  if (!is_known) {
    throw std::runtime_error("the local time is not available");
  }
  std::array<char, kDateTextSize> text{};
  return std::string(text.data(), std::strftime(text.data(), text.size(), "%Y%m%d", &local));
}

std::string next_model_version(std::string_view method, std::string_view date, const fs::path& models_dir) {
  std::uint64_t newest = 0;
  if (fs::is_directory(models_dir)) {
    for (const fs::directory_entry& entry : fs::directory_iterator(models_dir)) {
      newest = std::max(newest, model_number(entry.path(), date));
    }
  }
  std::string version = std::string(method) + "-" + std::string(date) + "-" + std::to_string(newest + 1);
  if (!is_model_version(version)) {
    throw std::invalid_argument("\"" + version + "\" is not a model_version (<method>-<YYYYMMDD>-<n>)");
  }
  return version;
}

std::string save_model(const Mlp& policy, const ModelDescription& description, std::string_view date,
                       const fs::path& models_dir) {
  fs::create_directories(models_dir);
  const std::string version = next_model_version(description.method, date, models_dir);
  const Json metadata = {{"model_version", version},
                         {"policy", msg::to_string(policy_of(version))},
                         {"observation_scales", scales_json(description.observation_scales)},
                         {"training", description.training},
                         {"evaluation", Json::object()}};
  write_text(weights_file(models_dir, version), weights_text(policy, version));
  write_text(metadata_file(models_dir, version), metadata.dump(kJsonIndent) + "\n");
  return version;
}

void save_evaluation(const fs::path& models_dir, std::string_view model_version, const Json& evaluation) {
  const fs::path path = metadata_file(models_dir, model_version);
  Json metadata = read_json(path);
  metadata["evaluation"] = evaluation;
  write_text(path, metadata.dump(kJsonIndent) + "\n");
}

Mlp load_policy_network(const fs::path& models_dir, const std::string& model_version) {
  AIController(models_dir).load(model_version);  // checks both files, so the fields can be read without checks here
  const fs::path path = weights_file(models_dir, model_version);
  const Json data = read_json(path);
  const Json& layers = data.at("layers");
  std::vector<std::size_t> layer_sizes{kNetworkInputCount};
  for (std::size_t i = 0; i < layers.size(); ++i) {
    layer_sizes.push_back(layers.at(i).at("biases").size());
    if (layers.at(i).at("activation") != (i + 1 < layers.size() ? kTanh : kNoActivation)) {
      throw ModelLoadError(path.u8string() + ": only tanh layers and a linear last layer can be trained further");
    }
  }
  if (data.at("input_keys") != Json(model_input_keys())) {
    throw ModelLoadError(path.u8string() + ": the input_keys are in another order than in the training");
  }
  Mlp network(layer_sizes);
  for (std::size_t i = 0; i < layers.size(); ++i) {
    const Mlp::Layer& layer = network.layers()[i];
    for (std::size_t output = 0; output < layer.output_count; ++output) {
      network.parameters()[layer.biases_offset + output] = layers.at(i).at("biases").at(output).get<float>();
      for (std::size_t input = 0; input < layer.input_count; ++input) {
        network.parameters()[layer.weight_index(output, input)] =
            layers.at(i).at("weights").at(output).at(input).get<float>();
      }
    }
  }
  return network;
}

}  // namespace ondos::auto_controller
