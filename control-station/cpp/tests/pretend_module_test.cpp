// PretendModule publishes its spec and answers cs/variables/<key> as the test sets (fakes, virtual time, no broker).
#include "fixtures/pretend_module.h"

#include <gtest/gtest.h>

#include <chrono>
#include <string>
#include <vector>

#include "ondos/fakes/fakes.h"
#include "ondos/generated/topics.h"
#include "tests/platform_test_support.h"

namespace ondos::control_station {
namespace {

using std::chrono::milliseconds;
using test_support::run_for;

constexpr char kKey[] = "glove";
constexpr char kNumber[] = "vibration_intensity_pct";
constexpr char kChoice[] = "filter_strength";
constexpr milliseconds kShortTime{50};
constexpr milliseconds kDelay{1500};

msg::VariableSpecEntry number_variable() {
  msg::VariableSpecEntry variable;
  variable.name = kNumber;
  variable.value = 30;
  variable.default_value = 50;
  variable.min = 0.0;
  variable.max = 100.0;
  return variable;
}

msg::VariableSpecEntry choice_variable() {
  msg::VariableSpecEntry variable;
  variable.name = kChoice;
  variable.value = "medium";
  variable.default_value = "medium";
  variable.choices = std::vector<Json>{"low", "medium"};
  return variable;
}

std::vector<std::string> published_topics() {
  std::vector<std::string> topics;
  for (const auto& published : fakes::published()) {
    if (published.topic == topics::variables_spec(kKey) || published.topic == topics::sys_reply("bridge")) {
      topics.push_back(published.topic);
    }
  }
  return topics;
}

Json last_reply() {
  Json reply;
  for (const auto& published : fakes::published()) {
    if (published.topic == topics::sys_reply("bridge")) {
      reply = published.message;
    }
  }
  return reply;
}

TEST(CheckValue, LimitsANumberAndRejectsWhatDoesNotFit) {
  EXPECT_EQ(check_value(number_variable(), 80).value, 80);
  EXPECT_FALSE(check_value(number_variable(), 80).reason);
  EXPECT_EQ(check_value(number_variable(), 120).value, 100);
  EXPECT_EQ(check_value(number_variable(), 120).result, msg::ReplyResult::kDone);
  EXPECT_TRUE(check_value(number_variable(), 120).reason);
  EXPECT_EQ(check_value(number_variable(), "low").value, 30);
  EXPECT_EQ(check_value(number_variable(), "low").result, msg::ReplyResult::kRejected);
  EXPECT_EQ(check_value(choice_variable(), "low").value, "low");
  EXPECT_EQ(check_value(choice_variable(), "high").value, "medium");
}

class PretendModuleTest : public ::testing::Test {
 protected:
  void SetUp() override {
    fakes::reset();
    module_.start();
    app_.connect();
    run_for(loop_, kShortTime);
    module_.publish_spec({number_variable(), choice_variable()});
  }

  void change(const std::string& name, const Json& value) {
    app_.publish(topics::cs_variables(kKey), {{name, value}, {"request_id", "cs-1-0"}});
    run_for(loop_, kShortTime);
  }

  EventLoop loop_;
  PretendModule module_{loop_, BusOptions{}, kKey};
  Bus app_{loop_, "cs_app"};
};

TEST_F(PretendModuleTest, AppliesAChangeAndPublishesTheSpecBeforeTheReply) {
  change(kNumber, 80);
  EXPECT_EQ(module_.value(kNumber), 80);
  EXPECT_EQ(published_topics(), (std::vector<std::string>{topics::variables_spec(kKey), topics::variables_spec(kKey),
                                                          topics::sys_reply("bridge")}));
  EXPECT_EQ(last_reply().at("request_id"), "cs-1-0");
  EXPECT_EQ(last_reply().at("result"), "done");
  ASSERT_EQ(module_.changes().size(), 1U);
  EXPECT_EQ(module_.changes().front().message.at(kNumber), 80);
}

TEST_F(PretendModuleTest, AnswersWithItsOwnValue) {
  module_.set_answer(kNumber, {ModuleAnswer::Kind::kFixed, 25, milliseconds(0)});
  change(kNumber, 80);
  EXPECT_EQ(module_.value(kNumber), 25);
  EXPECT_EQ(last_reply().at("result"), "done");
}

TEST_F(PretendModuleTest, AnswersLateOrNotAtAll) {
  module_.set_answer(kChoice, {ModuleAnswer::Kind::kApply, nullptr, kDelay});
  change(kChoice, "low");
  EXPECT_EQ(module_.value(kChoice), "medium");
  run_for(loop_, kDelay);
  EXPECT_EQ(module_.value(kChoice), "low");

  module_.set_answer(kNumber, {ModuleAnswer::Kind::kNone, nullptr, milliseconds(0)});
  const std::size_t published_before = published_topics().size();
  change(kNumber, 80);
  EXPECT_EQ(module_.value(kNumber), 30);
  EXPECT_EQ(published_topics().size(), published_before);
}

TEST_F(PretendModuleTest, ANewSpecEndsTheSpecialAnswers) {
  module_.set_answer(kNumber, {ModuleAnswer::Kind::kNone, nullptr, milliseconds(0)});
  module_.publish_spec({number_variable()});
  change(kNumber, 80);
  EXPECT_EQ(module_.value(kNumber), 80);
}

}  // namespace
}  // namespace ondos::control_station
