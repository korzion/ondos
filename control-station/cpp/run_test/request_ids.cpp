#include "run_test/request_ids.h"

#include <set>

namespace ondos::control_station::requirement_tests {

std::vector<std::string> repeated_request_ids(const std::vector<Json>& messages) {
  std::set<std::string> seen;
  std::set<std::string> repeated;
  for (const Json& message : messages) {
    const Json id = message.value("request_id", Json(nullptr));
    if (id.is_string() && !seen.insert(id.get<std::string>()).second) {
      repeated.insert(id.get<std::string>());
    }
  }
  return {repeated.begin(), repeated.end()};
}

}  // namespace ondos::control_station::requirement_tests
