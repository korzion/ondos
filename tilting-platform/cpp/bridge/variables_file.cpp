#include "variables_file.h"

#include <fstream>
#include <string>
#include <system_error>

#include "log.h"

namespace ondos::bridge {
namespace {

constexpr int kJsonIndent = 2;

std::filesystem::path temporary_file_of(const std::filesystem::path& file) {
  std::filesystem::path temporary = file;
  temporary += ".tmp";
  return temporary;
}

void warn(const std::filesystem::path& file, const std::string& text) {
  log_warning("variables file " + file.u8string() + ": " + text);
}

void apply_key(const Json& saved, std::string_view key, Variables& variables, const std::filesystem::path& file) {
  const std::string key_name(key);
  if (!saved.contains(key_name)) {
    return;
  }
  if (!saved.at(key_name).is_object()) {
    warn(file, "\"" + key_name + "\" is not an object, the defaults stay");
    return;
  }
  variables.update(key, saved.at(key_name));
}

}  // namespace

void load_variables_file(const std::filesystem::path& file, Variables& variables) {
  std::error_code error;
  if (!std::filesystem::exists(file, error)) {
    return;
  }
  std::ifstream input(file);
  if (!input) {
    warn(file, "cannot be read, the defaults stay");
    return;
  }
  const Json saved = Json::parse(input, nullptr, false);
  if (!saved.is_object()) {
    warn(file, "is not a JSON object, the defaults stay");
    return;
  }
  apply_key(saved, kPlatformKey, variables, file);
  apply_key(saved, kGloveKey, variables, file);
}

void save_variables_file(const std::filesystem::path& file, const Variables& variables) {
  const std::filesystem::path temporary = temporary_file_of(file);
  std::error_code error;
  if (file.has_parent_path()) {
    std::filesystem::create_directories(file.parent_path(), error);
  }
  if (!error) {
    std::ofstream output(temporary, std::ios::trunc);
    output << variables.to_json().dump(kJsonIndent) << '\n';
    output.close();
    if (!output) {
      error = std::make_error_code(std::errc::io_error);
    }
  }
  if (!error) {
    std::filesystem::rename(temporary, file, error);
  }
  if (error) {
    warn(file, "cannot be saved (" + error.message() + ")");
  }
}

}  // namespace ondos::bridge
