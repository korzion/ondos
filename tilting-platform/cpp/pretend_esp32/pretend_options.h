// Command-line options of pretend_esp32 (matches tilting-platform/tools/pretend_esp32.py).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace ondos::pretend {

inline constexpr std::uint16_t kDefaultPort = 7000;
inline constexpr double kDefaultRateHz = 50.0;
inline constexpr double kDefaultGapEveryS = 0.0;
inline constexpr double kDefaultGapMs = 100.0;

struct PretendOptions {
  std::uint16_t port = kDefaultPort;          // --port (TCP port on 127.0.0.1)
  double rate_hz = kDefaultRateHz;            // --rate-hz (PlatformState / GloveDataFwd rate)
  bool is_glove_connected = false;            // --glove (send synthetic GloveDataFwd / GloveStatusFwd)
  double gap_every_s = kDefaultGapEveryS;     // --gap-every-s (0 = never go quiet)
  double gap_ms = kDefaultGapMs;              // --gap-ms (length of each quiet gap)
  bool is_verbose = false;                    // -v / --verbose (log every packet from the bridge)
  bool is_help_requested = false;             // -h / --help
};

// Parses arguments after argv[0]. Throws std::runtime_error on unknown options, missing values, or out-of-range values.
PretendOptions parse_options(const std::vector<std::string>& args);

std::string usage_text();

}  // namespace ondos::pretend
