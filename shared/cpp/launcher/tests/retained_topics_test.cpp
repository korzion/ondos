#include "retained_topics.h"

#include <gtest/gtest.h>

#include <set>
#include <stdexcept>
#include <string>

#include "launcher_config.h"
#include "ondos/generated/topics.h"
#include "ondos/topic_info.h"

namespace ondos::launcher {
namespace {

std::set<std::string> retained_set(std::string_view program) {
  const std::vector<std::string> topics = retained_topics_of(program, ONDOS_INTERFACES_DIR);
  return {topics.begin(), topics.end()};
}

TEST(RetainedTopics, VisionOwnsItsRetainedTopicsOnly) {
  const std::set<std::string> expected = {
      std::string(topics::kVisionMaze),      std::string(topics::kPlanDistanceMap),
      std::string(topics::kVisionStatus),    std::string(topics::kVisionEditState),
      topics::variables_spec("vision"),      topics::sys_online("vision")};
  EXPECT_EQ(retained_set("vision"), expected);
}

TEST(RetainedTopics, TheControlStationAppOwnsEveryCsVariablesTopic) {
  const std::set<std::string> retained = retained_set("cs_app");
  for (const auto key : {"platform", "glove", "vision", "ai", "pid", "game", "cs"}) {
    EXPECT_EQ(retained.count(topics::cs_variables(key)), 1U) << key;
  }
  EXPECT_EQ(retained.count(topics::variables_spec("cs")), 1U);
  EXPECT_EQ(retained.count(topics::sys_online("cs_app")), 1U);
}

TEST(RetainedTopics, ReplayOwnsOnlyItsOnlineTopic) {
  EXPECT_EQ(retained_set("replay"), (std::set<std::string>{topics::sys_online("replay")}));
}

TEST(RetainedTopics, EveryTopicIsRetainedAndWrittenByItsProgram) {
  for (const auto program : start_order()) {
    for (const auto& topic : retained_topics_of(program, ONDOS_INTERFACES_DIR)) {
      const TopicInfo* info = find_topic(topic);
      ASSERT_NE(info, nullptr) << topic;
      EXPECT_TRUE(info->retained) << topic;
      EXPECT_EQ(info->writer, program) << topic;
    }
  }
}

std::set<std::string> cleared_set(std::string_view program) {
  const std::vector<std::string> topics = topics_cleared_on_exit(program, ONDOS_INTERFACES_DIR);
  return {topics.begin(), topics.end()};
}

TEST(TopicsClearedOnExit, KeepOnlyTheOnlineTopic) {
  const std::set<std::string> expected = {std::string(topics::kVisionMaze), std::string(topics::kPlanDistanceMap),
                                          std::string(topics::kVisionStatus), std::string(topics::kVisionEditState),
                                          topics::variables_spec("vision")};
  EXPECT_EQ(cleared_set("vision"), expected);
}

TEST(TopicsClearedOnExit, KeepTheGameStateForGameManagersRestart) {
  const std::set<std::string> cleared = cleared_set("game_manager");
  EXPECT_EQ(cleared.count(std::string(topics::kGameState)), 0U);
  EXPECT_EQ(cleared.count(topics::variables_spec("game")), 1U);
}

TEST(TopicsClearedOnExit, KeepTheCsVariablesTheModulesStillRead) {
  EXPECT_EQ(cleared_set("cs_app"), (std::set<std::string>{topics::variables_spec("cs")}));
}

TEST(TopicsClearedOnExit, ClearNothingOfReplay) { EXPECT_TRUE(cleared_set("replay").empty()); }

TEST(RetainedTopics, NamesAnInterfacesFolderItCannotRead) {
  EXPECT_THROW(retained_topics_of("vision", "no/such/folder"), std::runtime_error);
}

}  // namespace
}  // namespace ondos::launcher
