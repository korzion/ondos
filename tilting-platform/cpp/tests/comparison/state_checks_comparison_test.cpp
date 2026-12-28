// The A-T4 checks give the same results as the Python runner's on the arrivals of python_state_checks_golden.json
// (written by make_state_checks_golden.py, issue #293).
#include <gtest/gtest.h>

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "ondos/json.h"
#include "state_checks.h"

namespace ondos::tilting_platform::requirement_tests {
namespace {

Json read_golden() {
  std::ifstream file(std::filesystem::u8path(ONDOS_STATE_CHECKS_GOLDEN_FILE));
  if (!file) {
    throw std::runtime_error("cannot read " ONDOS_STATE_CHECKS_GOLDEN_FILE);
  }
  return Json::parse(file);
}

Arrivals arrivals_from(const Json& golden_case, const Json& not_json) {
  Arrivals arrivals;
  for (const Json& arrival : golden_case.at("arrivals")) {
    const Json& message = arrival.at(1);
    arrivals.push_back({golden_case.at("topic").get<std::string>(),
                        message == not_json ? Json::binary({'{'}) : message, arrival.at(0).get<double>()});
  }
  return arrivals;
}

// Without the text of the first wrong message, which Python words differently.
std::string comparable(const std::string& detail) { return detail.substr(0, detail.find("; first:")); }

TEST(StateChecksComparison, SameResultsAsPython) {
  const Json golden = read_golden();
  const Window window{golden.at("window").at(0).get<double>(), golden.at("window").at(1).get<double>()};
  ASSERT_FALSE(golden.at("cases").empty());
  for (const Json& golden_case : golden.at("cases")) {
    SCOPED_TRACE(golden_case.at("name").get<std::string>());
    const std::string topic = golden_case.at("topic").get<std::string>();
    const Arrivals arrivals = arrivals_from(golden_case, golden.at("not_json"));
    const std::vector<CheckResult> results{
        check_fields(topic, arrivals),
        check_rate(topic, arrivals, window, golden.at("min_rate_hz").get<double>()),
        check_gaps(topic, arrivals, window, golden.at("max_gap_ms").get<double>()),
    };
    const Json& expected = golden_case.at("checks");
    ASSERT_EQ(results.size(), expected.size());
    for (std::size_t i = 0; i < results.size(); ++i) {
      EXPECT_EQ(results[i].name, expected[i].at("name").get<std::string>());
      EXPECT_EQ(results[i].ok, expected[i].at("ok").get<bool>()) << results[i].detail;
      EXPECT_EQ(comparable(results[i].detail), comparable(expected[i].at("detail").get<std::string>()));
    }
  }
}

}  // namespace
}  // namespace ondos::tilting_platform::requirement_tests
