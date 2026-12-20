// What the replay mode of the playback tool may play (IF-09) and which file a cs/command replay may name (IF-07).
#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace ondos::control_station {

// Speeds of IF-07: the recorded gaps are divided by the speed.
bool is_replay_speed(double speed);

// False for game/state (GameManager keeps running), cs/command and cs/variables/<key> (never executed again),
// sys/online/<program>, sys/reply/<program> (an old reply must not answer a live command) and vision/image.
bool is_replayable(std::string_view topic);

// The file in the recordings folder that cs/command replay names. No value unless the name is a plain recording file
// name: no folder part, not hidden, ends with .jsonl. "/", "\" and ":" (a Windows drive) are refused on every system.
std::optional<std::filesystem::path> recording_path(const std::filesystem::path& folder, const std::string& name);

}  // namespace ondos::control_station
