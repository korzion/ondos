#include "ondos/vision/variables_file.h"

#include <fstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "ondos/json.h"

namespace ondos::vision {
namespace {

constexpr int kJsonIndent = 2;

std::string warning(const std::filesystem::path& file, const std::string& text) {
  return "variables file " + file.u8string() + ": " + text;
}

std::string joined(const std::vector<std::string>& texts) {
  std::string text;
  for (const std::string& part : texts) {
    text += text.empty() ? part : "; " + part;
  }
  return text;
}

// Names in the file that are not Vision variables: a typo must not be ignored silently.
std::vector<std::string> unknown_names(const Json& saved, const VisionVariables& variables) {
  std::vector<std::string> unknown;
  for (const auto& item : saved.items()) {
    if (!variables.values().contains(item.key())) {
      unknown.push_back(item.key() + " is not a Vision variable");
    }
  }
  return unknown;
}

std::filesystem::path temporary_file_of(const std::filesystem::path& file) {
  std::filesystem::path temporary = file;
  temporary += ".tmp";
  return temporary;
}

}  // namespace

std::optional<std::string> load_variables_file(const std::filesystem::path& file, VisionVariables& variables) {
  std::error_code error;
  if (!std::filesystem::exists(file, error)) {
    return std::nullopt;
  }
  std::ifstream input(file, std::ios::binary);
  if (!input) {
    return warning(file, "cannot be read, the values stay");
  }
  const Json data = Json::parse(input, nullptr, false);
  const std::string key(kConfigKey);
  if (!data.is_object() || !data.contains(key) || !data.at(key).is_object()) {
    return warning(file, "is not {\"" + key + "\": {name: value}}, the values stay");
  }
  const Json& saved = data.at(key);
  const VariablesUpdate update = variables.apply(saved);
  if (update.is_rejected()) {
    return warning(file, update.rejection + ", the values stay");
  }
  std::vector<std::string> notes = update.limited;
  for (std::string& unknown : unknown_names(saved, variables)) {
    notes.push_back(std::move(unknown));
  }
  if (notes.empty()) {
    return std::nullopt;
  }
  return warning(file, joined(notes));
}

std::optional<std::string> save_variables_file(const std::filesystem::path& file, const VisionVariables& variables) {
  const std::filesystem::path temporary = temporary_file_of(file);
  std::error_code error;
  if (file.has_parent_path()) {
    std::filesystem::create_directories(file.parent_path(), error);
  }
  if (!error) {
    std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
    Json data = Json::object();
    data[std::string(kConfigKey)] = variables.values();
    output << data.dump(kJsonIndent) << '\n';
    output.close();
    if (!output) {
      error = std::make_error_code(std::errc::io_error);
    }
  }
  if (!error) {
    std::filesystem::rename(temporary, file, error);
  }
  if (error) {
    return warning(file, "cannot be saved (" + error.message() + ")");
  }
  return std::nullopt;
}

}  // namespace ondos::vision
