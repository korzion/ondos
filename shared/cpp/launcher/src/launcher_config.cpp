#include "launcher_config.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <fstream>
#include <limits>
#include <optional>
#include <utility>

#include "ondos/json.h"

namespace ondos::launcher {
namespace {

constexpr std::array kModeNames = {
    std::pair{RunMode::Cpp, std::string_view{"cpp"}},
    std::pair{RunMode::Python, std::string_view{"python"}},
    std::pair{RunMode::Stub, std::string_view{"stub"}},
    std::pair{RunMode::Off, std::string_view{"off"}},
};

constexpr std::string_view kModeChoices = "cpp, python, stub or off";
constexpr auto kMaxCameraIndex = static_cast<std::uint64_t>(std::numeric_limits<int>::max());

std::optional<RunMode> parse_mode(std::string_view name) {
  for (const auto& [mode, mode_text] : kModeNames) {
    if (mode_text == name) {
      return mode;
    }
  }
  return std::nullopt;
}

bool is_in_start_order(std::string_view program) {
  const auto& order = start_order();
  return std::find(order.begin(), order.end(), program) != order.end();
}

std::string start_order_text() {
  std::string text;
  for (const auto program : start_order()) {
    text += (text.empty() ? "" : ", ") + std::string(program);
  }
  return text;
}

Json read_document(const std::filesystem::path& file) {
  std::ifstream input(file);
  if (!input) {
    throw ConfigError({"cannot open " + file.string() + ": give an existing file with --config"});
  }
  Json document = Json::parse(input, nullptr, false);
  if (document.is_discarded() || !document.is_object()) {
    throw ConfigError({file.string() + " is not a JSON object: fix its syntax"});
  }
  return document;
}

std::string read_string(const Json& document, const std::string& key, std::string_view meaning,
                        std::vector<std::string>& problems) {
  if (!document.contains(key) || !document[key].is_string()) {
    problems.push_back("give \"" + key + "\": " + std::string(meaning));
    return {};
  }
  std::string text = document[key].get<std::string>();
  // An empty serial_port would stop a working bridge and start one that exits at once (review of #401).
  if (text.empty()) {
    problems.push_back("\"" + key + "\" is empty: give " + std::string(meaning));
  }
  return text;
}

// A whole number from 0 to the largest int; the JSON parser keeps every number of 0 or more as unsigned.
int read_camera_index(const Json& document, std::vector<std::string>& problems) {
  const std::string key = "camera_index";
  if (!document.contains(key) || !document[key].is_number_unsigned() ||
      document[key].get<std::uint64_t>() > kMaxCameraIndex) {
    problems.push_back("give \"camera_index\": the USB camera of Vision, 0 or more");
    return 0;
  }
  return static_cast<int>(document[key].get<std::uint64_t>());
}

ProgramSetting read_program(const std::string& program, const Json& entry, std::vector<std::string>& problems) {
  ProgramSetting setting{program, RunMode::Off, {}};
  const std::string where = "programs." + program;
  if (!entry.is_object() || !entry.contains("mode") || !entry["mode"].is_string()) {
    problems.push_back(where + ": give \"mode\", one of " + std::string(kModeChoices));
    return setting;
  }
  const std::string mode_text = entry["mode"].get<std::string>();
  const std::optional<RunMode> mode = parse_mode(mode_text);
  if (!mode) {
    problems.push_back(where + ".mode \"" + mode_text + "\" is unknown: use " + std::string(kModeChoices));
    return setting;
  }
  setting.mode = *mode;
  if (setting.mode != RunMode::Stub) {
    return setting;
  }
  if (!entry.contains("stub_script") || !entry["stub_script"].is_string()) {
    problems.push_back(where + ": stub mode needs \"stub_script\", the Python script that stands in for " + program);
    return setting;
  }
  setting.stub_script = std::filesystem::u8path(entry["stub_script"].get<std::string>());
  return setting;
}

std::vector<ProgramSetting> read_programs(const Json& document, std::vector<std::string>& problems) {
  if (!document.contains("programs") || !document["programs"].is_object()) {
    problems.push_back("give \"programs\": the mode of every program (" + start_order_text() + ")");
    return {};
  }
  const Json& programs = document["programs"];
  for (const auto& item : programs.items()) {
    if (!is_in_start_order(item.key())) {
      problems.push_back("programs." + item.key() + " is not a program: use " + start_order_text());
    }
  }
  std::vector<ProgramSetting> settings;
  for (const auto program_id : start_order()) {
    const std::string program(program_id);
    if (!programs.contains(program)) {
      problems.push_back("programs." + program + " is missing: give its mode, one of " + std::string(kModeChoices));
      continue;
    }
    settings.push_back(read_program(program, programs[program], problems));
  }
  return settings;
}

}  // namespace

const std::vector<std::string_view>& start_order() {
  // The Recorder before the app, so that nobody can start a game before the Recorder listens (review of #390).
  static const std::vector<std::string_view> order = {"bridge", "vision", "auto_controller", "game_manager",
                                                       "recorder", "cs_app", "replay"};
  return order;
}

std::string_view mode_name(RunMode mode) {
  for (const auto& [known_mode, mode_text] : kModeNames) {
    if (known_mode == mode) {
      return mode_text;
    }
  }
  return {};
}

ConfigError::ConfigError(std::vector<std::string> problems)
    : std::runtime_error("the launcher configuration has problems"), problems_(std::move(problems)) {}

const std::vector<std::string>& ConfigError::problems() const { return problems_; }

LauncherConfig load_config(const std::filesystem::path& file) {
  const Json document = read_document(file);
  std::vector<std::string> problems;
  LauncherConfig config;
  config.cpp_folder = std::filesystem::u8path(read_string(
      document, "cpp_folder", "the folder of the C++ programs, e.g. build/windows-msvc/bin/Release", problems));
  config.serial_port = read_string(document, "serial_port", "the serial port of the ESP32, e.g. COM3 or /dev/ttyUSB0",
                                   problems);
  config.camera_index = read_camera_index(document, problems);
  config.programs = read_programs(document, problems);
  if (!problems.empty()) {
    throw ConfigError(std::move(problems));
  }
  return config;
}

}  // namespace ondos::launcher
