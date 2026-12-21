// The rules of one VariablesPanel row: the control a spec gets (IF-07, E-R3), the variables it skips (E.8), when a
// row is built again, the slider's step, and the texts and values the E-T5 lines carry.
#include "app/variable_row.h"

#include <gtest/gtest.h>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace ondos::control_station {
namespace {

// A spec entry of the platform key; the tests change the fields they need.
msg::VariableSpecEntry entry(const std::string& name, Json value) {
  msg::VariableSpecEntry spec;
  spec.name = name;
  spec.value = value;
  spec.default_value = value;
  spec.is_live = true;
  spec.description = "a variable";
  return spec;
}

msg::VariableSpecEntry slider(double value, double min, double max, std::optional<double> step = std::nullopt) {
  msg::VariableSpecEntry spec = entry("max_tilt_deg", value);
  spec.min = min;
  spec.max = max;
  spec.step = step;
  return spec;
}

msg::VariableSpecEntry choice(Json value, std::vector<Json> choices) {
  msg::VariableSpecEntry spec = entry("glove_gain", std::move(value));
  spec.choices = std::move(choices);
  return spec;
}

TEST(VariableRowTest, EachSpecGetsTheControlIf07AsksFor) {
  EXPECT_EQ(control_of(entry("glove_gain", true)), VariableControl::kSwitch);
  EXPECT_EQ(control_of(slider(10.0, 0.0, 15.0)), VariableControl::kSlider);
  EXPECT_EQ(control_of(entry("glove_gain", 1.5)), VariableControl::kNumber);  // a number without a range
  EXPECT_EQ(control_of(entry("glove_gain", "fast")), VariableControl::kText);
  EXPECT_EQ(control_of(choice(2, {1, 2, 3})), VariableControl::kChoice);
  EXPECT_EQ(control_of(choice("b", {"a", "b"})), VariableControl::kChoice);
}

TEST(VariableRowTest, OnlyWhatTheSchemaCannotCheckIsAProblem) {
  EXPECT_EQ(find_spec_problem(slider(10.0, 0.0, 15.0)), std::nullopt);
  EXPECT_NE(find_spec_problem(choice(4, {1, 2, 3})), std::nullopt);
  EXPECT_NE(find_spec_problem(choice(1, {})), std::nullopt);
  EXPECT_EQ(find_spec_problem(choice(2.0, {1, 2, 3})), std::nullopt);  // 2.0 is the choice 2
}

TEST(VariableRowTest, OnlyTheValueKeepsTheLayout) {
  const msg::VariableSpecEntry spec = slider(10.0, 0.0, 15.0, 0.5);
  msg::VariableSpecEntry other = spec;
  other.value = 12.0;
  EXPECT_TRUE(is_same_layout(spec, other));
  for (const auto& change : std::vector<std::function<void(msg::VariableSpecEntry&)>>{
           [](msg::VariableSpecEntry& s) { s.max = 20.0; },
           [](msg::VariableSpecEntry& s) { s.min = std::nullopt; },
           [](msg::VariableSpecEntry& s) { s.step = std::nullopt; },
           [](msg::VariableSpecEntry& s) { s.is_live = false; },
           [](msg::VariableSpecEntry& s) { s.description = "another"; },
           [](msg::VariableSpecEntry& s) { s.value = true; },
       }) {
    other = spec;
    change(other);
    EXPECT_FALSE(is_same_layout(spec, other));
  }
  EXPECT_FALSE(is_same_layout(choice(1, {1, 2}), choice(1, {1, 2, 3})));
}

TEST(VariableRowTest, TheStepDecidesTheDecimals) {
  EXPECT_EQ(step_of(slider(1.0, 0.0, 2.0)), kDefaultStep);
  EXPECT_EQ(step_of(slider(1.0, 0.0, 2.0, 0.25)), 0.25);
  EXPECT_EQ(decimals_of(1.0), 0);
  EXPECT_EQ(decimals_of(5.0), 0);
  EXPECT_EQ(decimals_of(0.5), 1);
  EXPECT_EQ(decimals_of(0.1), 1);
  EXPECT_EQ(decimals_of(0.05), 2);
  EXPECT_EQ(decimals_of(0.001), 3);
}

TEST(VariableRowTest, SliderValuesSnapToTheStepFromMin) {
  EXPECT_EQ(snap_to_step(7.3, 0.0, 15.0, 1.0), 7.0);
  EXPECT_EQ(snap_to_step(7.6, 0.0, 15.0, 1.0), 8.0);
  EXPECT_EQ(snap_to_step(0.31, 0.0, 1.0, 0.1), 0.3);  // not 0.30000000000000004
  EXPECT_EQ(snap_to_step(4.0, 1.0, 10.0, 2.0), 5.0);   // 1, 3, 5, ...
  EXPECT_EQ(snap_to_step(14.9, 0.0, 15.0, 2.0), 14.0);
  EXPECT_EQ(snap_to_step(20.0, 0.0, 15.0, 1.0), 15.0);
  EXPECT_EQ(snap_to_step(15.0, 0.0, 15.0, 2.0), 14.0);  // 15 is not on a step
}

TEST(VariableRowTest, WholeNumbersAreSentWithoutDecimals) {
  EXPECT_TRUE(number_value(12.0, 0).is_number_integer());
  EXPECT_EQ(number_value(12.0, 0), 12);
  EXPECT_TRUE(number_value(0.5, 1).is_number_float());
  EXPECT_EQ(number_value(0.5, 1), 0.5);
}

TEST(VariableRowTest, ChoicesAreWrittenAsJavaScriptWritesThem) {
  EXPECT_EQ(choice_text("v1"), "v1");
  EXPECT_EQ(choice_text(2), "2");
  EXPECT_EQ(choice_text(2.0), "2");
  EXPECT_EQ(choice_text(1.5), "1.5");
  EXPECT_EQ(choice_text(0.1), "0.1");
  EXPECT_EQ(choice_text(-3), "-3");
}

TEST(VariableRowTest, TheBuiltLineHasWhatTheControlOffers) {
  const BuiltVariable built_slider = built_variable("platform", slider(10.0, 0.0, 15.0));
  EXPECT_EQ(built_slider.control, VariableControl::kSlider);
  EXPECT_EQ(built_slider.min, 0.0);
  EXPECT_EQ(built_slider.max, 15.0);
  EXPECT_EQ(built_slider.step, kDefaultStep);  // the step the slider uses, as the TypeScript app read it
  EXPECT_EQ(built_slider.choices, std::nullopt);

  const BuiltVariable built_number = built_variable("platform", entry("glove_gain", 1.5));
  EXPECT_EQ(built_number.min, std::nullopt);
  EXPECT_EQ(built_number.step, kDefaultStep);

  msg::VariableSpecEntry not_live = choice(2, {1, 2.5, "x"});
  not_live.is_live = false;
  const BuiltVariable built_choice = built_variable("platform", not_live);
  EXPECT_EQ(built_choice.choices, (std::vector<std::string>{"1", "2.5", "x"}));
  EXPECT_EQ(built_choice.step, std::nullopt);
  EXPECT_FALSE(built_choice.is_live);
  EXPECT_EQ(built_choice.description, "a variable");

  const BuiltVariable built_switch = built_variable("platform", entry("glove_gain", true));
  EXPECT_EQ(built_switch.min, std::nullopt);
  EXPECT_EQ(built_switch.step, std::nullopt);
}

TEST(VariableRowTest, AChoiceIsLoggedAsItsText) {
  EXPECT_EQ(logged_value(choice(2, {1, 2}), 2), "2");
  EXPECT_EQ(logged_value(slider(1.0, 0.0, 2.0), 1.5), 1.5);
  EXPECT_EQ(logged_value(entry("glove_gain", true), false), false);
}

}  // namespace
}  // namespace ondos::control_station
