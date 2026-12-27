// The checks of A-T4 on the messages of one topic: IF-02 fields, rate and gaps. Plain functions without a bus, so the
// unit tests run them on made-up arrivals.
#pragma once

#include <string>
#include <vector>

#include "check_result.h"
#include "ondos/test_suite.h"

namespace ondos::tilting_platform::requirement_tests {

// The time the test watched the topics, on the clock of ObservedMessage::t_recv_s (now_s()).
struct Window {
  double start_s = 0.0;
  double end_s = 0.0;
};

using Arrivals = std::vector<ObservedMessage>;

// The messages of one topic that arrived inside the window, in the order of arrival.
Arrivals arrivals_between(const std::vector<ObservedMessage>& messages, const std::string& topic, const Window& window);

// Every message passes the topic's checks (envelope included) and comes from the topic's writer. No message is a FAIL.
CheckResult check_fields(const std::string& topic, const Arrivals& arrivals);

// Messages per second over the whole window, so a topic that stops early counts as slow.
CheckResult check_rate(const std::string& topic, const Arrivals& arrivals, const Window& window, double min_rate_hz);

// No gap above max_gap_ms between two arrivals, counting from the start and up to the end of the window.
// The detail also says where a gap came from: a gap as large in timestamp_s was made by the bridge (or by the board,
// before it); missing seq numbers are messages lost between the bridge and the test.
CheckResult check_gaps(const std::string& topic, const Arrivals& arrivals, const Window& window, double max_gap_ms);

}  // namespace ondos::tilting_platform::requirement_tests
