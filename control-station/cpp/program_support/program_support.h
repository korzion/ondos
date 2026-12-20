// What the background programs of E (GameManager, Recorder) share in main(): the broker address on the command line
// and a clean stop on a signal.
#pragma once

#include <string_view>

#include "ondos/bus.h"
#include "ondos/event_loop.h"

namespace ondos::control_station {

// "program [mqtt://host:port]": the form the TypeScript programs took, so the E test runner can start either
// version. No argument means the station broker of shared/interfaces/constants.json (empty options).
// Throws std::invalid_argument for more than one argument or a port that is not a whole number of 1..65535.
BusOptions parse_broker_options(int argc, char** argv);

// A port is a whole number of 1..65535 and nothing else ("1884x" is not a port); std::invalid_argument otherwise.
int parse_port(std::string_view text);

// Ends loop.run() on SIGINT, SIGTERM and, on Windows, CTRL_BREAK_EVENT (what the test runners send). The signal
// handler only sets a flag; a timer of the loop sees it and stops the loop, so the program closes its files.
void stop_on_signal(EventLoop& loop);

}  // namespace ondos::control_station
