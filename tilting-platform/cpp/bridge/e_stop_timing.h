// The delay that tells an old report of is_e_stop from the answer to a command (shared by the link and the replies).
#pragma once

#include <chrono>

namespace ondos::bridge {

// A report of is_e_stop younger than this, counted from the write of the e_stop, may have been sent before the
// command reached the board (the E-stop button is held, or an earlier e_stop), so it does not confirm the e_stop.
inline constexpr std::chrono::milliseconds kMinEStopReportDelay{100};

}  // namespace ondos::bridge
