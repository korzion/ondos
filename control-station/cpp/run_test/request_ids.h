// The request_id of the app's commands and variable changes (IF-07).
#pragma once

#include <string>
#include <vector>

#include "ondos/json.h"

namespace ondos::control_station::requirement_tests {

// The request_ids that more than one message carries. The app could not tell the replies to them apart.
std::vector<std::string> repeated_request_ids(const std::vector<Json>& messages);

}  // namespace ondos::control_station::requirement_tests
