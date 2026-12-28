#include "run_test/ui_log_reader.h"

#include <array>
#include <cstddef>
#include <fstream>
#include <map>
#include <stdexcept>
#include <string>

namespace ondos::control_station::requirement_tests {
namespace {

constexpr std::array<const char*, 2> kButtonPanels{"start_tab", "top_bar"};  // the panel names of app/ui_log.cpp

std::vector<std::string> read_lines(const std::filesystem::path& file) {
  std::ifstream input(file);
  std::vector<std::string> lines;
  std::string line;
  while (std::getline(input, line)) {
    if (!line.empty()) {
      lines.push_back(line);
    }
  }
  return lines;
}

}  // namespace

std::vector<Json> read_ui_log(const std::filesystem::path& file) {
  const std::vector<std::string> lines = read_lines(file);
  std::vector<Json> log;
  for (std::size_t i = 0; i < lines.size(); ++i) {
    Json line = Json::parse(lines[i], nullptr, false);
    if (!line.is_discarded()) {
      log.push_back(std::move(line));
    } else if (i + 1 < lines.size()) {
      throw std::runtime_error(file.u8string() + ": line " + std::to_string(i + 1) + " is not JSON");
    }
  }
  return log;
}

std::optional<ButtonSet> enabled_buttons_at(const std::vector<Json>& log, double moment_s) {
  std::map<std::string, ButtonSet> latest;
  for (const Json& line : log) {
    if (line.at("kind") == "buttons" && line.at("t_s").get<double>() <= moment_s) {
      latest[line.at("panel").get<std::string>()] = line.at("enabled").get<ButtonSet>();
    }
  }
  ButtonSet enabled;
  for (const char* panel : kButtonPanels) {
    const auto found = latest.find(panel);
    if (found == latest.end()) {
      return std::nullopt;
    }
    enabled.insert(found->second.begin(), found->second.end());
  }
  return enabled;
}

std::vector<Click> clicks_between(const std::vector<Json>& log, double start_s, double end_s) {
  std::vector<Click> clicks;
  for (const Json& line : log) {
    const double t_s = line.at("t_s").get<double>();
    if (line.at("kind") == "click" && t_s >= start_s && t_s <= end_s) {
      clicks.push_back({t_s, line.at("command").get<std::string>()});
    }
  }
  return clicks;
}

std::vector<BannerChange> banner_changes(const std::vector<Json>& log, const std::string& banner, double start_s,
                                         double end_s) {
  std::vector<BannerChange> changes;
  for (const Json& line : log) {
    const double t_s = line.at("t_s").get<double>();
    if (line.at("kind") == "banner" && line.at("banner") == banner && t_s >= start_s && t_s <= end_s) {
      changes.push_back({t_s, line.at("is_on").get<bool>()});
    }
  }
  return changes;
}

}  // namespace ondos::control_station::requirement_tests
