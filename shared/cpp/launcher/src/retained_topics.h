// The retained topics a program is the writer of, which the launcher clears when the station stops (bus fix 4).
// Topic names come from shared/interfaces/topics.json (with the keys of variables.json for the topic families);
// writer and retained flag come from the generated topic table.
#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace ondos::launcher {

// interfaces_folder is shared/interfaces/. Throws std::runtime_error if its files cannot be read.
std::vector<std::string> retained_topics_of(std::string_view program, const std::filesystem::path& interfaces_folder);

}  // namespace ondos::launcher
