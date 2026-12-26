#include "ondos/vision/command_line.h"

#include <charconv>
#include <cstddef>
#include <set>
#include <stdexcept>
#include <string_view>
#include <system_error>

namespace ondos::vision {
namespace {

constexpr int kMinTcpPort = 1;
constexpr int kMaxTcpPort = 65535;
const std::set<std::string> kValueOptions = {"--config", "--variables-file", "--camera", "--clip",
                                             "--record", "--maze-files",       "--host",   "--port"};

// A whole number written only with the digits 0-9: no sign, no point, no other script ("²" is no camera index).
std::optional<int> whole_number(std::string_view text) {
  if (text.empty()) {
    return std::nullopt;
  }
  for (const char character : text) {
    if (character < '0' || character > '9') {
      return std::nullopt;
    }
  }
  int value = 0;
  const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
  if (error != std::errc{} || end != text.data() + text.size()) {
    return std::nullopt;
  }
  return value;
}

int camera_index_from(const std::string& text) {
  const std::optional<int> index = whole_number(text);
  if (!index) {
    throw std::invalid_argument("camera index must be a whole number, 0 or more, got '" + text + "'");
  }
  return *index;
}

int port_from(const std::string& text) {
  const std::optional<int> port = whole_number(text);
  if (!port || *port < kMinTcpPort || *port > kMaxTcpPort) {
    throw std::invalid_argument("port must be a whole number from 1 to 65535, got '" + text + "'");
  }
  return *port;
}

}  // namespace

CommandLine parse_command_line(const std::vector<std::string>& arguments, const CommandLineDefaults& defaults) {
  CommandLine command_line;
  command_line.config_file = defaults.config_file;
  command_line.maze_files_dir = defaults.maze_files_dir;
  for (std::size_t i = 0; i < arguments.size(); ++i) {
    const std::string& option = arguments[i];
    if (option == "--help" || option == "-h") {
      command_line.is_help = true;
      continue;
    }
    if (kValueOptions.count(option) == 0) {
      throw std::invalid_argument("unknown option: " + option);
    }
    if (i + 1 >= arguments.size()) {
      throw std::invalid_argument(option + " needs a value");
    }
    const std::string& value = arguments[++i];
    if (option == "--config") {
      command_line.config_file = value;
    } else if (option == "--variables-file") {
      command_line.variables_file = std::filesystem::path(value);
    } else if (option == "--camera") {
      command_line.camera_index = camera_index_from(value);
    } else if (option == "--clip") {
      command_line.clip_dir = std::filesystem::path(value);
    } else if (option == "--record") {
      command_line.record_dir = std::filesystem::path(value);
    } else if (option == "--maze-files") {
      command_line.maze_files_dir = value;
    } else if (option == "--host") {
      command_line.host = value;
    } else {
      command_line.port = port_from(value);
    }
  }
  return command_line;
}

int camera_index_of(const CommandLine& command_line, int config_camera_index) {
  return command_line.camera_index.value_or(config_camera_index);
}

std::string usage_text() {
  return "Usage: vision [--config FILE] [--variables-file FILE] [--camera N] [--clip DIR] [--record DIR]\n"
         "              [--maze-files DIR] [--host HOST] [--port PORT]\n"
         "  --config FILE          Vision configuration file (default: vision/config/vision_config.json)\n"
         "  --variables-file FILE  Vision's variable values; loaded at start, saved after every change\n"
         "                         (default: none, the defaults are used and nothing is saved)\n"
         "  --camera N             USB camera index (default: camera_index of --config)\n"
         "  --clip DIR             play this recorded clip folder instead of the camera\n"
         "  --record DIR           record every frame and its arrival time to this folder\n"
         "  --maze-files DIR       the maze files a scan is matched with (default: shared/mazes)\n"
         "  --host HOST, --port N  MQTT broker (default: the station broker)\n";
}

}  // namespace ondos::vision
