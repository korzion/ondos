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

}  // namespace ondos::launcher
