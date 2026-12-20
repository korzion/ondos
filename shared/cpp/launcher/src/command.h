// A program to start: its executable, its arguments and the folder it runs in. Started directly, never through a
// shell.
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace ondos::launcher {

struct Command {
  std::filesystem::path executable;
  std::vector<std::string> arguments;  // without the executable
  std::filesystem::path working_folder;
};

inline bool operator==(const Command& left, const Command& right) {
  return left.executable == right.executable && left.arguments == right.arguments &&
         left.working_folder == right.working_folder;
}

inline bool operator!=(const Command& left, const Command& right) { return !(left == right); }

}  // namespace ondos::launcher
