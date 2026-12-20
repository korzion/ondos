// Where the station's tools are on this laptop.
#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace ondos::launcher {

struct StationPaths {
  std::filesystem::path repository;
  std::filesystem::path python;     // the interpreter of the repository's .venv
  std::filesystem::path node;       // Node.js from PATH; empty if not found
  std::filesystem::path mosquitto;  // the broker, from PATH or its install folder; empty if not found
};

StationPaths find_station_paths(const std::filesystem::path& repository);

// name with the executable suffix of this system: "vision.exe" on Windows, "vision" on Linux.
std::string executable_file_name(std::string_view name);

}  // namespace ondos::launcher
