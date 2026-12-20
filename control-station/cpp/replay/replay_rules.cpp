#include "replay/replay_rules.h"

#include <algorithm>
#include <array>

#include "ondos/generated/topics.h"

namespace ondos::control_station {
namespace {

constexpr std::array<double, 3> kSpeeds = {0.5, 1.0, 2.0};
constexpr std::string_view kRecordingExtension = ".jsonl";  // IF-09: <game_id>.jsonl
constexpr std::string_view kFolderCharacters = "/\\:";

constexpr std::array<std::string_view, 3> kNeverReplayed = {topics::kGameState, topics::kCsCommand,
                                                            topics::kVisionImage};
constexpr std::array<std::string_view, 3> kNeverReplayedFamilies = {topics::kCsVariablesAll, topics::kSysOnlineAll,
                                                                    topics::kSysReplyAll};

// The families end with the wildcard +, so a topic belongs to one when it starts with the text before it. Also for a
// program or key that is no longer in the interface.
bool is_in_family(std::string_view topic, std::string_view pattern) {
  const std::string_view prefix = pattern.substr(0, pattern.size() - 1);
  return topic.substr(0, prefix.size()) == prefix;
}

bool ends_with(std::string_view text, std::string_view end) {
  return text.size() >= end.size() && text.substr(text.size() - end.size()) == end;
}

}  // namespace

bool is_replay_speed(double speed) { return std::find(kSpeeds.begin(), kSpeeds.end(), speed) != kSpeeds.end(); }

bool is_replayable(std::string_view topic) {
  if (std::find(kNeverReplayed.begin(), kNeverReplayed.end(), topic) != kNeverReplayed.end()) {
    return false;
  }
  return std::none_of(kNeverReplayedFamilies.begin(), kNeverReplayedFamilies.end(),
                      [topic](std::string_view pattern) { return is_in_family(topic, pattern); });
}

std::optional<std::filesystem::path> recording_path(const std::filesystem::path& folder, const std::string& name) {
  const bool has_folder_part = name.find_first_of(kFolderCharacters) != std::string::npos;
  if (has_folder_part || name.empty() || name.front() == '.' || !ends_with(name, kRecordingExtension)) {
    return std::nullopt;
  }
  return folder / std::filesystem::u8path(name);
}

}  // namespace ondos::control_station
