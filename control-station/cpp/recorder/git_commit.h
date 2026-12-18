// The commit of the checkout the Recorder runs in, for the IF-09 header.
#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace ondos::control_station {

// The commit id in a line printed by `git rev-parse HEAD`, or nothing if the line is not one (git missing, no
// repository). Checked so that an error message is never written into the header.
std::optional<std::string> parse_git_commit(std::string_view git_output);

// Asks git for HEAD of the checkout that contains folder (the folder of the program, so the commit is the one the
// program was built from, wherever it is started). Runs git once; call it before the event loop starts.
std::optional<std::string> read_git_commit(const std::filesystem::path& folder);

}  // namespace ondos::control_station
