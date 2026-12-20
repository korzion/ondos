// Comparison test of VisionVariables (#300, CONTRIBUTING, C++ port).
//
// One Python VisionVariables got the changes of golden/vision_variables/python_variables_golden.json in order and saved
// the names it reported as changed and every value after each step, and the whole vision/variables_spec before the
// first and after the last step (see the README next to it). One C++ VisionVariables gets the same changes and must
// report the same names and hold the same values, with the same type (a whole number stays a whole number).
#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <fstream>
#include <string>
#include <vector>

#include "ondos/json.h"
#include "ondos/message.h"
#include "ondos/vision/vision_variables.h"

namespace ondos::vision::tests {
namespace {

constexpr std::size_t kStepCount = 21;  // as in the README: a golden file cut short must not pass

const Json& golden() {
  static const Json data = [] {
    std::ifstream input(std::string(ONDOS_VISION_GOLDEN_DIR) + "/vision_variables/python_variables_golden.json");
    return Json::parse(input);
  }();
  return data;
}

// The C++ spec leaves out a field that has no value (min, max and step of a switch, choices); Python writes null.
Json field_or_null(const Json& entry, const char* field) { return entry.contains(field) ? entry.at(field) : Json(); }

// Same number, and both whole numbers or both not: 3 and 3.0 are equal for Json, but not the same value here.
void expect_same_value(const Json& cpp, const Json& python, const std::string& where) {
  EXPECT_EQ(cpp, python) << where;
  EXPECT_EQ(cpp.is_number_integer(), python.is_number_integer()) << where << ": " << cpp << " against " << python;
}

void expect_same_spec(const msg::VariablesSpec& spec, const Json& python_spec, const std::string& when) {
  const Json cpp = message_fields(spec).at("variables");
  const Json& python = python_spec.at("variables");
  ASSERT_EQ(cpp.size(), python.size()) << when;
  for (std::size_t i = 0; i < cpp.size(); ++i) {
    const std::string where = when + ", " + python[i].at("name").get<std::string>();
    for (const char* field : {"name", "default", "min", "max", "step", "choices", "is_live", "description"}) {
      EXPECT_EQ(field_or_null(cpp[i], field), python[i].at(field)) << where << ", " << field;
    }
    expect_same_value(cpp[i].at("value"), python[i].at("value"), where + ", value");
    expect_same_value(cpp[i].at("default"), python[i].at("default"), where + ", default");
  }
}

TEST(VisionVariablesComparison, SameSpecAtTheStart) {
  expect_same_spec(VisionVariables().to_spec(), golden().at("first_spec"), "first spec");
}

TEST(VisionVariablesComparison, SameChangesAndValuesAsPythonAfterEveryStep) {
  const Json& steps = golden().at("steps");
  ASSERT_EQ(steps.size(), kStepCount);
  VisionVariables variables;
  for (std::size_t i = 0; i < steps.size(); ++i) {
    const std::string where = "step " + std::to_string(i) + " " + steps[i].at("changes").dump();
    std::vector<std::string> changed = variables.apply(steps[i].at("changes")).changed;
    std::sort(changed.begin(), changed.end());
    EXPECT_EQ(changed, steps[i].at("changed").get<std::vector<std::string>>()) << where;
    for (const auto& item : steps[i].at("values").items()) {
      expect_same_value(variables.get(item.key()), item.value(), where + ", " + item.key());
    }
  }
  expect_same_spec(variables.to_spec(), golden().at("last_spec"), "last spec");
}

}  // namespace
}  // namespace ondos::vision::tests
