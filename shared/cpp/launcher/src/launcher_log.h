// The launcher's own messages, on its console. The programs write to their log files.
#pragma once

#include <iostream>
#include <string_view>

namespace ondos::launcher {

inline void log_line(std::string_view text) { std::cout << "[launcher] " << text << std::endl; }

}  // namespace ondos::launcher
