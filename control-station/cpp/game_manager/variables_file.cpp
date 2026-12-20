#include "game_manager/variables_file.h"

#include <fstream>
#include <iostream>
#include <optional>
#include <string>
#include <system_error>
#include <utility>

#include "game_manager/game_manager.h"
#include "ondos/json.h"
#include "ondos/variable_rules.h"

namespace ondos::control_station {
namespace {

constexpr int kJsonIndent = 2;

std::filesystem::path temporary_file_of(const std::filesystem::path& file) {
  std::filesystem::path temporary = file;
  temporary += ".tmp";
  return temporary;
}

void warn(const std::filesystem::path& file, const std::string& text) {
  std::cout << kGameManagerProgram << ": warning: variables file " << file.u8string() << ": " << text << std::endl;
}

// The saved {name: value} of the game key, or nothing when the file gives none we can use.
std::optional<Json> read_saved_values(const std::filesystem::path& file) {
  std::error_code error;
  if (!std::filesystem::exists(file, error)) {
    return std::nullopt;
  }
  std::ifstream input(file);
  if (!input) {
    warn(file, "cannot be read, the defaults stay");
    return std::nullopt;
  }
  const Json saved = Json::parse(input, nullptr, false);
  if (!saved.is_object()) {
    warn(file, "is not a JSON object, the defaults stay");
    return std::nullopt;
  }
  const std::string key(kGameKey);
  if (!saved.contains(key)) {
    return std::nullopt;
  }
  if (!saved.at(key).is_object()) {
    warn(file, "\"" + key + "\" is not an object, the defaults stay");
    return std::nullopt;
  }
  return std::optional<Json>(std::in_place, saved.at(key));
}

}  // namespace

GameVariables load_game_variables_file(const std::filesystem::path& file) {
  const GameVariables defaults = default_game_variables();
  const std::optional<Json> saved = read_saved_values(file);
  if (!saved) {
    return defaults;
  }
  const VariableChanges changes = check_variable_changes(kGameKey, *saved);
  if (changes.is_rejected()) {
    warn(file, changes.rejection + ", the defaults stay");
    return defaults;
  }
  for (const std::string& limited : changes.limited) {
    warn(file, limited);
  }
  return apply_variable_changes(defaults, changes.values);
}

void save_game_variables_file(const std::filesystem::path& file, const GameVariables& values) {
  const std::filesystem::path temporary = temporary_file_of(file);
  std::error_code error;
  if (file.has_parent_path()) {
    std::filesystem::create_directories(file.parent_path(), error);
  }
  if (!error) {
    std::ofstream output(temporary, std::ios::trunc);
    output << Json{{std::string(kGameKey), game_variables_json(values)}}.dump(kJsonIndent) << '\n';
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

}  // namespace ondos::control_station
