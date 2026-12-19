#include "station_paths.h"

#include <cstdlib>
#include <memory>
#include <vector>

namespace ondos::launcher {
namespace {

#ifdef _WIN32
constexpr char kPathSeparator = ';';
constexpr std::string_view kExecutableSuffix = ".exe";
constexpr std::string_view kVenvPython = ".venv/Scripts/python.exe";
// The Mosquitto installer does not add itself to PATH (as shared/cpp/CMakeLists.txt looks for it).
const std::vector<std::filesystem::path> kBrokerInstallFolders = {"C:/Program Files/mosquitto"};
#else
constexpr char kPathSeparator = ':';
constexpr std::string_view kExecutableSuffix = "";
constexpr std::string_view kVenvPython = ".venv/bin/python";
const std::vector<std::filesystem::path> kBrokerInstallFolders = {"/usr/sbin"};
#endif

std::string environment_variable(const char* name) {
#ifdef _WIN32
  char* value = nullptr;
  std::size_t size = 0;
  if (_dupenv_s(&value, &size, name) != 0 || value == nullptr) {  // MSVC deprecates std::getenv
    return {};
  }
  const std::unique_ptr<char, decltype(&std::free)> owned_value(value, &std::free);
  return value;
#else
  const char* value = std::getenv(name);
  return value == nullptr ? std::string{} : std::string(value);
#endif
}

std::vector<std::filesystem::path> path_folders() {
  const std::string path = environment_variable("PATH");
  std::vector<std::filesystem::path> folders;
  std::string_view rest(path);
  while (!rest.empty()) {
    const std::size_t end = rest.find(kPathSeparator);
    const std::string_view folder = rest.substr(0, end);
    if (!folder.empty()) {
      folders.emplace_back(folder);
    }
    rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
  }
  return folders;
}

std::filesystem::path find_executable(std::string_view name, const std::vector<std::filesystem::path>& folders) {
  const std::string file_name = executable_file_name(name);
  for (const auto& folder : folders) {
    const std::filesystem::path candidate = folder / file_name;
    if (std::filesystem::is_regular_file(candidate)) {
      return candidate;
    }
  }
  return {};
}

}  // namespace

std::string executable_file_name(std::string_view name) { return std::string(name) + std::string(kExecutableSuffix); }

StationPaths find_station_paths(const std::filesystem::path& repository) {
  std::vector<std::filesystem::path> broker_folders = path_folders();
  broker_folders.insert(broker_folders.end(), kBrokerInstallFolders.begin(), kBrokerInstallFolders.end());
  return StationPaths{repository, repository / kVenvPython, find_executable("node", path_folders()),
                      find_executable("mosquitto", broker_folders)};
}

}  // namespace ondos::launcher
