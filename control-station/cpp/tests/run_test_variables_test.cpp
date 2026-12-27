// The parts of E-T5 that need no broker and no window (#334): its input files and the rules for the Variables panel.
#include <gtest/gtest.h>

#include <algorithm>
#include <exception>
#include <string>
#include <vector>

#include "run_test/e_t5_variables.h"
#include "run_test_support.h"

namespace ondos::control_station::requirement_tests {
namespace {

using Names = std::vector<std::string>;

constexpr double kPublishedS = 100.0;
constexpr double kAppearMs = 1000.0;
constexpr double kSettleMs = 3000.0;
constexpr char kNumber[] = "vibration_intensity_pct";
constexpr char kSwitchName[] = "is_vibration_enabled";
constexpr char kChoiceName[] = "filter_strength";

VariableInputs fixture_inputs() { return load_variable_inputs(context_in(fixture_folder("E-T5"))); }

Json built_line(double t_s, const Variable& variable) {
  Json line{{"t_s", t_s},       {"kind", "variable_built"},      {"key", "glove"},
            {"name", variable.name}, {"control", control_of_variable(variable)}, {"min", nullptr},
            {"max", nullptr},   {"step", nullptr},               {"choices", nullptr},
            {"is_live", variable.is_live}, {"description", variable.description}};
  if (variable.min) {
    line["min"] = *variable.min;
    line["max"] = *variable.max;
    line["step"] = *variable.step;
  }
  if (variable.choices) {
    line["choices"] = *variable.choices;
  }
  return line;
}

Json value_line(double t_s, const std::string& name, const std::string& by, const Json& value) {
  return {{"t_s", t_s}, {"kind", "variable_value"}, {"key", "glove"}, {"name", name}, {"by", by}, {"value", value}};
}

// The log of an app that shows the spec as it should.
std::vector<Json> right_log(const Variables& spec, double at_s) {
  std::vector<Json> lines;
  for (const Variable& variable : spec) {
    lines.push_back(built_line(at_s, variable));
    lines.push_back(value_line(at_s, variable.name, "app", variable.value));
  }
  return lines;
}

Names failed(const std::vector<CheckResult>& results) {
  Names names;
  for (const CheckResult& result : results) {
    if (!result.is_ok) {
      names.push_back(result.name);
    }
  }
  return names;
}

Json change_message(const Json& values, const Json& request_id = "cs-1-0") {
  Json message{{"timestamp_s", kPublishedS}, {"seq", 0}, {"version", 1}, {"writer", "cs_app"}};
  message["request_id"] = request_id;
  message.update(values);
  return message;
}

class EditedVariables : public EditedFixture {
 protected:
  EditedVariables() : EditedFixture("E-T5") {}

  // What the test says about the files as they are now; empty when it can use them.
  std::string problem() {
    try {
      const Names problems = variable_input_problems(load_variable_inputs(context_in(folder_)), kSettleMs);
      return problems.empty() ? "" : problems.front();
    } catch (const std::exception& error) {
      return error.what();
    }
  }

  std::string problem_of_case(const std::string& variable_case) {
    write_text(folder_ / "cases.json", R"({"cases":[)" + variable_case + "]}");
    return problem();
  }

  // The problem after one field of the first spec's variable is changed.
  std::string problem_of_spec(const std::string& name, const std::string& field, const Json& value) {
    Json spec = context_in(fixture_folder("E-T5")).load_json("spec.json");
    for (Json& variable : spec.at("variables")) {
      if (variable.at("name") == name) {
        variable[field] = value;
      }
    }
    write_text(folder_ / "spec.json", spec.dump());
    return problem();
  }
};

TEST(VariableFiles, OfTheFixtureCanBeUsed) {
  const VariableInputs inputs = fixture_inputs();
  EXPECT_EQ(inputs.cases.size(), 5U);
  EXPECT_EQ(variable_input_problems(inputs, kSettleMs), Names{});
  EXPECT_EQ(variable_to_change_after(inputs.spec, inputs.changed_spec)->name, kNumber);
}

TEST(VariableFiles, NeedTimeForTheReply) {
  VariableInputs inputs = fixture_inputs();
  inputs.cases.clear();
  EXPECT_EQ(variable_input_problems(inputs, 1500.0), Names{});
  EXPECT_EQ(variable_input_problems(inputs, 1400.0).size(), 1U);
}

TEST_F(EditedVariables, SayWhatIsWrongWithACase) {
  EXPECT_EQ(problem_of_case(R"({"variable":"filter_strength","answer":"low"})"), "");
  EXPECT_NE(problem_of_case(R"({"variable":"nothing","answer":"apply"})").find("not in spec.json"), std::string::npos);
  EXPECT_NE(problem_of_case(R"({"variable":"filter_strength"})").find("answer"), std::string::npos);
  EXPECT_NE(problem_of_case(R"({"variable":"filter_strength","answer":"loud"})").find("choices"), std::string::npos);
  EXPECT_NE(problem_of_case(R"({"variable":"vibration_intensity_pct","answer":27})").find("steps"), std::string::npos);
  EXPECT_NE(problem_of_case(R"({"variable":"filter_strength","answer":"apply","answer_after_ms":2600})")
                .find("answer_after_ms"),
            std::string::npos);
}

TEST_F(EditedVariables, SayWhatIsWrongWithASpec) {
  EXPECT_EQ(problem_of_spec(kNumber, "max", 95), "");
  EXPECT_NE(problem_of_spec(kNumber, "value", 33).find("steps"), std::string::npos);
  EXPECT_NE(problem_of_spec(kNumber, "value", 130).find("outside 0..100"), std::string::npos);
  EXPECT_NE(problem_of_spec(kNumber, "max", nullptr).find("min and max"), std::string::npos);
  EXPECT_NE(problem_of_spec(kNumber, "name", "made_up").find("made_up"), std::string::npos);
  EXPECT_NE(problem_of_spec(kChoiceName, "value", "loud").find("choices"), std::string::npos);
  EXPECT_NE(problem_of_spec(kNumber, "name", kSwitchName).find("listed twice"), std::string::npos);
}

TEST(SpecShown, PassesForEveryVariableAsTheSpecSays) {
  const Variables spec = fixture_inputs().spec;
  const auto results = check_spec_shown(right_log(spec, kPublishedS + 0.01), spec, {}, kPublishedS, kAppearMs);
  EXPECT_EQ(results.size(), 9U);
  EXPECT_EQ(failed(results), Names{});
  // An app clock that is a few ms behind (#183 review).
  EXPECT_EQ(failed(check_spec_shown(right_log(spec, kPublishedS - 0.003), spec, {}, kPublishedS, kAppearMs)), Names{});
}

TEST(SpecShown, FailsForAWrongLateOrMissingRow) {
  const Variables spec{*find_variable(fixture_inputs().spec, kNumber)};
  std::vector<Json> log = right_log(spec, kPublishedS + 0.01);
  log[0]["max"] = 90;
  EXPECT_EQ(failed(check_spec_shown(log, spec, {}, kPublishedS, kAppearMs)),
            Names{std::string(kNumber) + " offers what the spec says"});
  log = right_log(spec, kPublishedS + 0.01);
  log[0]["control"] = "number";
  EXPECT_EQ(failed(check_spec_shown(log, spec, {}, kPublishedS, kAppearMs)),
            Names{std::string(kNumber) + " appears as a slider"});
  EXPECT_EQ(failed(check_spec_shown(right_log(spec, kPublishedS + 1.1), spec, {}, kPublishedS, kAppearMs)).size(), 2U);
  EXPECT_EQ(failed(check_spec_shown({}, spec, {}, kPublishedS, kAppearMs)).size(), 2U);
}

TEST(SpecShown, FollowsAChangedSpec) {
  const VariableInputs inputs = fixture_inputs();
  std::vector<Json> log = right_log(inputs.spec, kPublishedS - 10.0);
  for (const Json& line : right_log(inputs.changed_spec, kPublishedS + 0.01)) {
    log.push_back(line);
  }
  EXPECT_EQ(failed(check_spec_shown(log, inputs.changed_spec, inputs.spec, kPublishedS, kAppearMs)),
            Names{std::string(kSwitchName) + " (not in the spec) has no row"});
  log.push_back({{"t_s", kPublishedS + 0.01}, {"kind", "variable_removed"}, {"key", "glove"}, {"name", kSwitchName}});
  EXPECT_EQ(failed(check_spec_shown(log, inputs.changed_spec, inputs.spec, kPublishedS, kAppearMs)), Names{});
}

TEST(SpecShown, KeepsTheRowWhenOnlyTheValueChanged) {
  const Variables old{*find_variable(fixture_inputs().spec, kNumber)};
  Variables spec = old;
  spec[0].value = 60;
  std::vector<Json> log = right_log(old, kPublishedS - 10.0);
  log.push_back(value_line(kPublishedS + 0.01, kNumber, "app", 60));
  EXPECT_EQ(failed(check_spec_shown(log, spec, old, kPublishedS, kAppearMs)), Names{});
  log.push_back(built_line(kPublishedS + 0.01, spec[0]));
  log.push_back(value_line(kPublishedS + 0.01, kNumber, "app", 60));
  EXPECT_EQ(failed(check_spec_shown(log, spec, old, kPublishedS, kAppearMs)),
            Names{std::string(kNumber) + " keeps its row (same layout)"});
}

TEST(ModuleValue, MustBeShownByTheApp) {
  const ShownValue change{kPublishedS, kNumber, true, 80};
  const Json by_person = value_line(kPublishedS, kNumber, "user", 80);
  const Json by_app = value_line(kPublishedS + 0.1, kNumber, "app", 25);
  EXPECT_TRUE(check_module_value_shown({by_person, by_app}, change, 25).is_ok);
  EXPECT_FALSE(check_module_value_shown({by_person, by_app}, change, 30).is_ok);
  EXPECT_FALSE(check_module_value_shown({by_person}, change, 80).is_ok);  // only the person's own value on screen
}

TEST(SameValue, KnowsHowEachControlShowsIt) {
  EXPECT_TRUE(is_same_value(25, 25.0));
  EXPECT_TRUE(is_same_value("1", 1.0));
  EXPECT_TRUE(is_same_value("low", "low"));
  EXPECT_FALSE(is_same_value(true, 1));
  EXPECT_FALSE(is_same_value(nullptr, "null"));
}

TEST(Changes, AreOnePerMessageWithTheirOwnRequestId) {
  const Json first = change_message({{kNumber, 80}});
  const Json second = change_message({{kNumber, 85}}, "cs-1-1");
  EXPECT_EQ(change_problems("glove", {first, second}), Names{});
  EXPECT_EQ(change_problems("glove", {first, first}), Names{"request_id cs-1-0 used twice"});
  EXPECT_EQ(change_problems("glove", {change_message({{kNumber, 80}, {kSwitchName, true}})}).size(), 1U);
  EXPECT_EQ(change_problems("glove", {change_message({{kNumber, 80}}, nullptr)}).size(), 1U);
}

TEST(StaleValues, AreThoseTheChangedSpecDoesNotAllow) {
  const Variables changed = fixture_inputs().changed_spec;
  EXPECT_EQ(stale_values(changed, {change_message({{kNumber, 75}})}), Names{});  // steps are the module's check
  EXPECT_EQ(stale_values(changed, {change_message({{kNumber, 90}})}).size(), 1U);
  EXPECT_EQ(stale_values(changed, {change_message({{kChoiceName, "low"}})}).size(), 1U);
  EXPECT_EQ(stale_values(changed, {change_message({{kSwitchName, true}})}).size(), 1U);
}

TEST(ChangeRequest, AsksForAnotherValueThanTheFixedAnswer) {
  const Variables spec = fixture_inputs().spec;
  const Variable& is_enabled = *find_variable(spec, kSwitchName);
  const ModuleAnswer answers_true{ModuleAnswer::Kind::kFixed, true, std::chrono::milliseconds(0)};
  EXPECT_EQ(change_request(is_enabled, false, {}), "switch is_vibration_enabled on");
  EXPECT_EQ(change_request(is_enabled, false, answers_true), "switch is_vibration_enabled on and back off");
  EXPECT_EQ(change_request(is_enabled, true, answers_true), "switch is_vibration_enabled off");
  EXPECT_EQ(change_request(*find_variable(spec, kChoiceName), "low", {}), "pick another filter_strength (now low)");
}

}  // namespace
}  // namespace ondos::control_station::requirement_tests
