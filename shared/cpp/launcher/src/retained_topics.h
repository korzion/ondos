// The retained topics a program is the writer of, and the ones the launcher clears when it exits on its own
// (bus fix 4).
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

// retained_topics_of() without the topics that must outlive the program (review of #390):
// - game/state: GameManager restores its game from it after a restart (5.4, #323)
// - cs/variables/<key>: the Python modules read their values from it, as long as it is retained
// - sys/online/<program>: its Last Will has already set it to false
std::vector<std::string> topics_cleared_on_exit(std::string_view program,
                                                const std::filesystem::path& interfaces_folder);

}  // namespace ondos::launcher
