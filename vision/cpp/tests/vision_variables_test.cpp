// Unit tests of VisionVariables (vision/tests/test_vision_variables.py, with the same cases, and the two places where
// C++ differs from Python on purpose).
#include <gtest/gtest.h>

#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#include "ondos/generated/topics.h"
#include "ondos/json.h"
#include "ondos/message.h"
#include "ondos/variable_rules.h"
#include "ondos/vision/vision_variables.h"

namespace ondos::vision::tests {
namespace {

const VariableRule& rule_of(const std::string& name) {
  for (const VariableRule& rule : variable_rules(kConfigKey)) {
    if (rule.name == name) {
      return rule;
    }
  }
  throw std::out_of_range(name);
}

Json spec_value(const VisionVariables& variables, const std::string& name) {
  for (const msg::VariableSpecEntry& entry : variables.to_spec().variables) {
    if (entry.name == name) {
      return entry.value;
    }
  }
  return nullptr;
}

TEST(VisionVariables, SpecHasEveryVariableOfTheKeyAtItsDefault) {
  const VisionVariables variables;
  const msg::VariablesSpec spec = variables.to_spec();
  ASSERT_EQ(spec.variables.size(), variable_rules(kConfigKey).size());
  for (const msg::VariableSpecEntry& entry : spec.variables) {
    EXPECT_EQ(entry.value, entry.default_value) << entry.name;
  }
}

TEST(VisionVariables, SpecIsAValidVariablesSpecMessage) {
  VisionVariables variables;
  variables.apply({{"lost_timeout_ms", 300}, {"edit_detection_enabled", false}});
  Json message = message_fields(variables.to_spec());
  message.update(Json{{"timestamp_s", 1.0}, {"seq", 0}, {"version", 1}, {"writer", "vision"}});
  CheckLog log;
  EXPECT_TRUE(check_message(topics::variables_spec(kConfigKey), message, log)) << log.rejection;
}

TEST(VisionVariables, ValueAboveMaxIsClamped) {
  VisionVariables variables;
  const double max = rule_of("lost_timeout_ms").max;
  const VariablesUpdate update = variables.apply({{"lost_timeout_ms", max + 1000}});
  EXPECT_EQ(update.changed, std::vector<std::string>{"lost_timeout_ms"});
  EXPECT_EQ(update.limited.size(), 1U);
  EXPECT_EQ(variables.get("lost_timeout_ms"), max);
  EXPECT_EQ(spec_value(variables, "lost_timeout_ms"), max);
}

TEST(VisionVariables, IntegerVariableStaysIntegerAndFloatVariableBecomesFloat) {
  VisionVariables variables;
  variables.apply({{"edit_enter_frames", 3.4}, {"edit_clear_time_s", 2}});
  EXPECT_TRUE(variables.get("edit_enter_frames").is_number_integer());
  EXPECT_EQ(variables.get("edit_enter_frames"), 3);
  EXPECT_TRUE(variables.get("edit_clear_time_s").is_number_float());
}

TEST(VisionVariables, NamesThatAreNotVisionVariablesAreSkipped) {
  VisionVariables variables;
  const Json before = variables.values();
  // camera_index is set at start since #270 and is no longer a control variable.
  const VariablesUpdate update =
      variables.apply({{"camera_index", 1}, {"no_such_variable", 1}, {"request_id", "r-1"}});
  EXPECT_FALSE(update.is_rejected());
  EXPECT_TRUE(update.changed.empty());
  EXPECT_EQ(variables.values(), before);
}

TEST(VisionVariables, UnchangedValueIsNotReportedAsChanged) {
  VisionVariables variables;
  EXPECT_TRUE(variables.apply({{"gain", variables.get("gain")}}).changed.empty());
}

// Python ignored only the wrong value and applied the others; the shared Checks rule of the C++ version rejects the
// whole message, so a reply can say what was wrong (bus fix 2).
TEST(VisionVariables, ValueOfTheWrongTypeRejectsTheWholeMessage) {
  const std::vector<Json> wrong_values = {
      {{"edit_detection_enabled", 1}},                     // a bool variable needs a bool
      {{"lost_timeout_ms", true}},                         // a number variable never takes a bool
      {{"lost_timeout_ms", "300"}},
      {{"lost_timeout_ms", std::numeric_limits<double>::quiet_NaN()}},
      {{"lost_timeout_ms", std::numeric_limits<double>::infinity()}},
      {{"gain", 3}, {"lost_timeout_ms", nullptr}},          // gain is not applied either
  };
  for (const Json& changes : wrong_values) {
    VisionVariables variables;
    const Json before = variables.values();
    const VariablesUpdate update = variables.apply(changes);
    EXPECT_TRUE(update.is_rejected()) << changes.dump();
    EXPECT_TRUE(update.changed.empty()) << changes.dump();
    EXPECT_EQ(variables.values(), before) << changes.dump();
  }
}

// Python's round() rounds half to even (2.5 -> 2); the shared rules round half away from zero (2.5 -> 3).
TEST(VisionVariables, WholeNumberVariableRoundsHalfAwayFromZero) {
  VisionVariables variables;
  variables.apply({{"edit_enter_frames", 2.5}});
  EXPECT_EQ(variables.get("edit_enter_frames"), 3);
}

TEST(VisionVariables, ChangedNamesFollowTheOrderOfTheVariables) {
  VisionVariables variables;
  const VariablesUpdate update = variables.apply({{"gain", 3}, {"ball_h_min", 170}});
  EXPECT_EQ(update.changed, (std::vector<std::string>{"ball_h_min", "gain"}));
}

TEST(VisionVariables, UnknownNameInGetThrows) {
  const VisionVariables variables;
  EXPECT_THROW((void)variables.get("camera_index"), std::out_of_range);
}

}  // namespace
}  // namespace ondos::vision::tests
