// VariablesPanel on the fake broker: rows built from the specs alone (E-R3), bad variables skipped (E.8), one change
// per cs/variables/<key> message with a request_id (bus fixes 2 and 3), what a row shows while it waits and after each
// kind of reply, and the E-T5 lines of the UI log.
#include "app/variables_panel.h"

#include <gtest/gtest.h>

#include <string>
#include <string_view>
#include <vector>

#include "cs_app_test_support.h"

namespace ondos::control_station {
namespace {

using std::chrono::milliseconds;
using Names = std::vector<std::string>;

constexpr milliseconds kPastReplyTimeout{constants::kCommandReplyTimeoutMs + 100};
constexpr milliseconds kReplyCheckPeriod{50};  // the app's timer
constexpr char kPlatform[] = "platform";
constexpr char kBridge[] = "bridge";

// One variable of a spec in the IF-07 format; min, max and choices are null unless given.
Json variable(std::string_view name, Json value, Json min = nullptr, Json max = nullptr, Json choices = nullptr,
              bool is_live = true) {
  return Json{{"name", name},       {"value", value},     {"default", value},
              {"min", min},         {"max", max},         {"choices", choices},
              {"is_live", is_live}, {"description", std::string(name) + " text"}};
}

// The platform key with one control of every kind (made-up types, as E-T5 does): a slider, a number input, a switch
// and a choice that is not live.
Json platform_variables(double max_tilt_deg = 10.0, double max_tilt_max = 15.0) {
  Json slider = variable("max_tilt_deg", max_tilt_deg, 0.0, max_tilt_max);
  slider["step"] = 0.5;
  return Json::array({slider, variable("max_tilt_speed_deg_s", 30.0), variable("glove_gain", true),
                      variable("glove_deadzone_deg", 2, nullptr, nullptr, Json::array({1, 2, 3}), false)});
}

class VariablesPanelTest : public CsAppTest {
 protected:
  void publish_spec(Bus& writer, std::string_view key, const Json& variables) {
    writer.publish(topics::variables_spec(key), Json{{"variables", variables}});
    run_for(loop_, kSettle);
  }

  // The bridge as the owner of platform: applies the value, republishes its spec and replies.
  void answer(const std::string& request_id, double max_tilt_deg, msg::ReplyResult result,
              std::optional<std::string> reason = std::nullopt) {
    publish_spec(bridge_, kPlatform, platform_variables(max_tilt_deg));
    publish_reply(bridge_, kBridge, request_id, result, std::move(reason));
  }

  void apply(std::string_view name, const Json& value) {
    panel_.apply(kPlatform, std::string(name), value);
    run_for(loop_, kSettle);
  }

  void run_past_reply_timeout() {
    loop_.call_every(kReplyCheckPeriod, [this] { sender_.check_timeouts(); });
    run_for(loop_, kPastReplyTimeout);
  }

  // The cs/variables/<key> messages the app published, oldest first, without the envelope.
  static std::vector<Json> published_changes(std::string_view key) {
    std::vector<Json> changes;
    for (const fakes::PublishedMessage& published : fakes::published()) {
      if (published.topic != topics::cs_variables(key)) {
        continue;
      }
      Json fields = published.message;
      for (const char* envelope : {"timestamp_s", "seq", "version", "writer"}) {
        fields.erase(envelope);
      }
      changes.push_back(fields);
    }
    return changes;
  }

  static std::string last_request_id(std::string_view key) {
    return published_changes(key).back().at("request_id").get<std::string>();
  }

  // The UI log lines of one kind, oldest first, without t_s and kind.
  [[nodiscard]] std::vector<Json> log_lines(std::string_view kind) const {
    std::vector<Json> lines;
    for (Json line : log_file_.json_lines()) {
      if (line.at("kind").get<std::string>() == kind) {
        line.erase("t_s");
        line.erase("kind");
        lines.push_back(line);
      }
    }
    return lines;
  }

  [[nodiscard]] Json shown(std::string_view name) const { return panel_.shown_value(kPlatform, name).value_or(Json()); }

  TemporaryFile log_file_{"ui_log.jsonl"};
  UiLog log_{TestLog(log_file_.path())};
  VariablesPanel panel_{app_bus_, sender_, log_};
};

TEST_F(VariablesPanelTest, NoSpecNoRows) {
  EXPECT_TRUE(panel_.names(kPlatform).empty());
  EXPECT_TRUE(panel_.controls().empty());  // E-T16: the rows come later with the specs
}

TEST_F(VariablesPanelTest, RowsAreBuiltFromTheSpecAlone) {
  publish_spec(bridge_, kPlatform, platform_variables());
  EXPECT_EQ(panel_.names(kPlatform),
            (Names{"max_tilt_deg", "max_tilt_speed_deg_s", "glove_gain", "glove_deadzone_deg"}));
  EXPECT_EQ(shown("max_tilt_deg"), 10.0);
  EXPECT_EQ(shown("glove_gain"), true);
  EXPECT_EQ(shown("glove_deadzone_deg"), 2);

  const std::vector<Json> built = log_lines("variable_built");
  ASSERT_EQ(built.size(), 4U);
  EXPECT_EQ(built[0], (Json{{"key", "platform"},
                            {"name", "max_tilt_deg"},
                            {"control", "slider"},
                            {"min", 0.0},
                            {"max", 15.0},
                            {"step", 0.5},
                            {"choices", nullptr},
                            {"is_live", true},
                            {"description", "max_tilt_deg text"}}));
  EXPECT_EQ(built[1].at("control"), "number");
  EXPECT_EQ(built[2].at("control"), "switch");
  EXPECT_EQ(built[3].at("control"), "choice");
  EXPECT_EQ(built[3].at("choices"), (Json{"1", "2", "3"}));
  EXPECT_EQ(built[3].at("is_live"), false);

  const std::vector<Json> values = log_lines("variable_value");
  ASSERT_EQ(values.size(), 4U);
  EXPECT_EQ(values[3], (Json{{"key", "platform"}, {"name", "glove_deadzone_deg"}, {"by", "app"}, {"value", "2"}}));
}

TEST_F(VariablesPanelTest, ABadVariableIsSkippedAndTheOthersAreShown) {
  Json variables = platform_variables();
  variables[3]["value"] = 4;                           // not one of the choices
  variables.push_back(variable("glove_gain", false));  // listed twice: the first one counts
  publish_spec(bridge_, kPlatform, variables);
  EXPECT_EQ(panel_.names(kPlatform), (Names{"max_tilt_deg", "max_tilt_speed_deg_s", "glove_gain"}));
  EXPECT_EQ(shown("glove_gain"), true);
}

TEST_F(VariablesPanelTest, ASpecWithANameTheKeyDoesNotHaveIsDroppedByTheBus) {
  // The Bus checks the names on publish and on receive, so the panel does not (a redundant guard).
  Json variables = platform_variables();
  variables.push_back(variable("ball_h_min", 1.0));  // a vision variable
  EXPECT_ANY_THROW(bridge_.publish(topics::variables_spec(kPlatform), Json{{"variables", variables}}));
}

TEST_F(VariablesPanelTest, AVariableLeftOutOfANewSpecLosesItsRow) {
  publish_spec(bridge_, kPlatform, platform_variables());
  Json variables = platform_variables();
  variables.erase(2);  // glove_gain
  publish_spec(bridge_, kPlatform, variables);
  EXPECT_EQ(panel_.names(kPlatform), (Names{"max_tilt_deg", "max_tilt_speed_deg_s", "glove_deadzone_deg"}));
  EXPECT_EQ(log_lines("variable_removed"), (std::vector<Json>{{{"key", "platform"}, {"name", "glove_gain"}}}));
  EXPECT_EQ(log_lines("variable_built").size(), 4U);  // the other rows kept their controls
}

TEST_F(VariablesPanelTest, ANewValueKeepsTheRowAndShowsTheValue) {
  publish_spec(bridge_, kPlatform, platform_variables());
  publish_spec(bridge_, kPlatform, platform_variables(12.0));
  EXPECT_EQ(shown("max_tilt_deg"), 12.0);
  EXPECT_EQ(log_lines("variable_built").size(), 4U);
  EXPECT_EQ(log_lines("variable_value").back(),
            (Json{{"key", "platform"}, {"name", "max_tilt_deg"}, {"by", "app"}, {"value", 12.0}}));
}

TEST_F(VariablesPanelTest, AChangeIsSentAloneWithARequestId) {
  publish_spec(bridge_, kPlatform, platform_variables());
  apply("max_tilt_deg", 12.0);
  const std::vector<Json> changes = published_changes(kPlatform);
  ASSERT_EQ(changes.size(), 1U);
  EXPECT_EQ(changes[0].size(), 2U);  // no other value goes with it (bus fix 3)
  EXPECT_EQ(changes[0].at("max_tilt_deg"), 12.0);
  EXPECT_TRUE(changes[0].at("request_id").is_string());
  EXPECT_EQ(log_lines("variable_value").back(),
            (Json{{"key", "platform"}, {"name", "max_tilt_deg"}, {"by", "user"}, {"value", 12.0}}));
}

TEST_F(VariablesPanelTest, TheSentValueIsShownUntilTheLastReply) {
  publish_spec(bridge_, kPlatform, platform_variables());
  apply("max_tilt_deg", 12.0);
  EXPECT_EQ(shown("max_tilt_deg"), 12.0);
  EXPECT_EQ(panel_.status(kPlatform, "max_tilt_deg"), "bridge: waiting");

  answer(last_request_id(kPlatform), 12.0, msg::ReplyResult::kDone);
  panel_.update();
  EXPECT_EQ(shown("max_tilt_deg"), 12.0);
  EXPECT_EQ(panel_.status(kPlatform, "max_tilt_deg"), "");  // a plain done shows only in the value
}

TEST_F(VariablesPanelTest, ASpecWithAnotherValueWhileWaitingDoesNotEndTheWait) {
  publish_spec(bridge_, kPlatform, platform_variables());
  apply("max_tilt_deg", 12.0);
  publish_spec(bridge_, kPlatform, platform_variables(11.0));  // the answer to another change, or another app
  EXPECT_EQ(shown("max_tilt_deg"), 12.0);
  publish_reply(bridge_, kBridge, last_request_id(kPlatform), msg::ReplyResult::kDone);
  panel_.update();
  EXPECT_EQ(shown("max_tilt_deg"), 11.0);  // the module's value, never the app's guess
}

TEST_F(VariablesPanelTest, ALimitedValueShowsTheModulesValueAndTheReason) {
  publish_spec(bridge_, kPlatform, platform_variables());
  apply("max_tilt_deg", 20.0);
  answer(last_request_id(kPlatform), 15.0, msg::ReplyResult::kDone, "max_tilt_deg limited to 15");
  panel_.update();
  EXPECT_EQ(shown("max_tilt_deg"), 15.0);
  EXPECT_EQ(panel_.status(kPlatform, "max_tilt_deg"), "bridge: done (max_tilt_deg limited to 15)");
  EXPECT_EQ(log_lines("variable_value").back(),
            (Json{{"key", "platform"}, {"name", "max_tilt_deg"}, {"by", "app"}, {"value", 15.0}}));
}

TEST_F(VariablesPanelTest, ARejectedChangeShowsTheSpecAgain) {
  publish_spec(bridge_, kPlatform, platform_variables());
  apply("max_tilt_deg", 12.0);
  publish_reply(bridge_, kBridge, last_request_id(kPlatform), msg::ReplyResult::kRejected,
                "max_tilt_deg: not a number");
  panel_.update();
  EXPECT_EQ(shown("max_tilt_deg"), 10.0);
  EXPECT_EQ(panel_.status(kPlatform, "max_tilt_deg"), "bridge: rejected (max_tilt_deg: not a number)");
  EXPECT_EQ(log_lines("variable_value").back(),
            (Json{{"key", "platform"}, {"name", "max_tilt_deg"}, {"by", "app"}, {"value", 10.0}}));
}

TEST_F(VariablesPanelTest, NoReplyShowsTheSpecAgain) {
  publish_spec(bridge_, kPlatform, platform_variables());
  apply("glove_gain", false);
  run_past_reply_timeout();
  panel_.update();
  EXPECT_EQ(shown("glove_gain"), true);
  EXPECT_EQ(panel_.status(kPlatform, "glove_gain"), "bridge: no reply");
}

TEST_F(VariablesPanelTest, AnOwnerThatGoesOfflineBeforeItAnswersIsShownAsNoReply) {
  publish_spec(bridge_, kPlatform, platform_variables());
  apply("glove_gain", false);
  bridge_.close();
  run_for(loop_, kSettle);
  EXPECT_EQ(shown("glove_gain"), false);
  EXPECT_EQ(panel_.status(kPlatform, "glove_gain"), "bridge: waiting");
  run_past_reply_timeout();
  EXPECT_EQ(shown("glove_gain"), true);
  EXPECT_EQ(panel_.status(kPlatform, "glove_gain"), "bridge: no reply");
}

TEST_F(VariablesPanelTest, AnOwnerThatGoesOfflineAfterAcceptedEndsTheWait) {
  publish_spec(bridge_, kPlatform, platform_variables());
  apply("glove_gain", false);
  publish_reply(bridge_, kBridge, last_request_id(kPlatform), msg::ReplyResult::kAccepted);
  EXPECT_EQ(shown("glove_gain"), false);
  EXPECT_EQ(panel_.status(kPlatform, "glove_gain"), "bridge: in progress");
  bridge_.close();
  run_for(loop_, kSettle);
  EXPECT_EQ(shown("glove_gain"), true);
  EXPECT_EQ(panel_.status(kPlatform, "glove_gain"), "bridge: went offline");
}

TEST_F(VariablesPanelTest, OnlyTheRowsLatestChangeDecidesWhatItShows) {
  publish_spec(bridge_, kPlatform, platform_variables());
  apply("max_tilt_deg", 11.0);
  const std::string first = last_request_id(kPlatform);
  apply("max_tilt_deg", 12.0);
  answer(first, 11.0, msg::ReplyResult::kDone);
  panel_.update();
  EXPECT_EQ(shown("max_tilt_deg"), 12.0);  // still waiting for the second change
  EXPECT_EQ(panel_.status(kPlatform, "max_tilt_deg"), "bridge: waiting");
}

TEST_F(VariablesPanelTest, ANewLayoutBuildsTheRowAgainAndDropsItsChange) {
  publish_spec(bridge_, kPlatform, platform_variables());
  apply("max_tilt_deg", 12.0);
  publish_spec(bridge_, kPlatform, platform_variables(10.0, 20.0));  // another max
  EXPECT_EQ(shown("max_tilt_deg"), 10.0);
  EXPECT_EQ(panel_.status(kPlatform, "max_tilt_deg"), "");
  const std::vector<Json> built = log_lines("variable_built");
  ASSERT_EQ(built.size(), 5U);
  EXPECT_EQ(built.back().at("max"), 20.0);
}

TEST_F(VariablesPanelTest, NothingIsSentWhileTheBusIsNotConnected) {
  publish_spec(bridge_, kPlatform, platform_variables());
  fakes::set_broker_up(false);
  run_for(loop_, kSettle);
  apply("max_tilt_deg", 12.0);
  EXPECT_TRUE(published_changes(kPlatform).empty());
  EXPECT_EQ(shown("max_tilt_deg"), 10.0);
  EXPECT_EQ(panel_.status(kPlatform, "max_tilt_deg"), "not sent, bus not connected");
}

TEST_F(VariablesPanelTest, EveryKeyWaitsForItsOwnOwner) {
  publish_spec(vision_, "vision", Json::array({variable("exposure", 5.0, 0.0, 10.0)}));
  panel_.apply("vision", "exposure", 6.0);
  run_for(loop_, kSettle);
  EXPECT_EQ(panel_.status("vision", "exposure"), "vision: waiting");
  EXPECT_EQ(published_changes("vision").size(), 1U);
}

TEST_F(VariablesPanelTest, AVariableWithoutARowIsNotSent) {
  apply("max_tilt_deg", 12.0);
  EXPECT_TRUE(published_changes(kPlatform).empty());
}

}  // namespace
}  // namespace ondos::control_station
