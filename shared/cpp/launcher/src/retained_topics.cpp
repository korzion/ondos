#include "retained_topics.h"

#include <algorithm>
#include <fstream>
#include <stdexcept>

#include "ondos/generated/topics.h"
#include "ondos/json.h"
#include "ondos/topic_info.h"

namespace ondos::launcher {
namespace {

constexpr std::string_view kTopicsFile = "topics.json";
constexpr std::string_view kVariablesFile = "variables.json";
// The placeholders of the topic families in topics.json.
constexpr std::string_view kKeyPlaceholder = "{key}";
constexpr std::string_view kProgramPlaceholder = "{program}";

Json read_interface_file(const std::filesystem::path& file) {
  std::ifstream input(file);
  Json document = input ? Json::parse(input, nullptr, false) : Json(nullptr);
  if (!document.is_object()) {
    throw std::runtime_error("cannot read " + file.string());
  }
  return document;
}

std::vector<std::string> config_keys(const std::filesystem::path& interfaces_folder) {
  const Json variables = read_interface_file(interfaces_folder / kVariablesFile);
  std::vector<std::string> keys;
  for (const auto& item : variables.at("keys").items()) {
    keys.push_back(item.key());
  }
  return keys;
}

std::string replaced(std::string name, std::string_view placeholder, std::string_view value) {
  return name.replace(name.find(placeholder), placeholder.size(), value);
}

// The concrete topics of one topics.json entry that the program could write.
std::vector<std::string> concrete_names(const std::string& name, const std::vector<std::string>& keys,
                                        std::string_view program) {
  if (name.find(kKeyPlaceholder) != std::string::npos) {
    std::vector<std::string> names;
    for (const auto& key : keys) {
      names.push_back(replaced(name, kKeyPlaceholder, key));
    }
    return names;
  }
  if (name.find(kProgramPlaceholder) != std::string::npos) {
    return {replaced(name, kProgramPlaceholder, program)};
  }
  return {name};
}

// The fixed part of a topic family, from its subscription pattern: "cs/variables/+" gives "cs/variables/".
std::string_view family_prefix(std::string_view pattern) { return pattern.substr(0, pattern.find('+')); }

bool starts_with(std::string_view text, std::string_view prefix) { return text.substr(0, prefix.size()) == prefix; }

bool is_kept_after_exit(std::string_view topic) {
  return topic == topics::kGameState || starts_with(topic, family_prefix(topics::kCsVariablesAll)) ||
         starts_with(topic, family_prefix(topics::kSysOnlineAll));
}

}  // namespace

std::vector<std::string> retained_topics_of(std::string_view program, const std::filesystem::path& interfaces_folder) {
  const Json topics = read_interface_file(interfaces_folder / kTopicsFile).at("topics");
  const std::vector<std::string> keys = config_keys(interfaces_folder);
  std::vector<std::string> retained;
  for (const auto& topic : topics) {
    for (const auto& name : concrete_names(topic.at("name").get<std::string>(), keys, program)) {
      const TopicInfo* info = find_topic(name);
      if (info != nullptr && info->retained && info->writer == program) {
        retained.push_back(name);
      }
    }
  }
  return retained;
}

std::vector<std::string> topics_cleared_on_exit(std::string_view program,
                                                const std::filesystem::path& interfaces_folder) {
  std::vector<std::string> cleared = retained_topics_of(program, interfaces_folder);
  cleared.erase(std::remove_if(cleared.begin(), cleared.end(), is_kept_after_exit), cleared.end());
  return cleared;
}

}  // namespace ondos::launcher
