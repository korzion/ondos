// Log lines of the bridge, on std::clog like the Bus.
#pragma once

#include <iostream>
#include <string_view>

namespace ondos::bridge {

inline void log_info(std::string_view text) { std::clog << "ondos bridge: " << text << '\n'; }

inline void log_warning(std::string_view text) { std::clog << "ondos bridge: warning: " << text << '\n'; }

}  // namespace ondos::bridge
