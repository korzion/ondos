// The small parts of the Recorder program: the commit for the header, the retained cache and the command line.
#include <gtest/gtest.h>

#include <stdexcept>
#include <string>
#include <vector>

#include "program_support/program_support.h"
#include "recorder/git_commit.h"
#include "recorder/retained_cache.h"

namespace ondos::control_station {
namespace {

constexpr char kSha1[] = "b06277004c48d3bea6bd7aa9836554fbfc755693";

TEST(GitCommit, AFortyDigitHexLineWithANewlineIsACommit) {
  EXPECT_EQ(parse_git_commit(std::string(kSha1) + "\n"), kSha1);
  EXPECT_EQ(parse_git_commit(std::string(kSha1) + "\r\n"), kSha1);
}

TEST(GitCommit, ASha256CommitIsAccepted) {
  const std::string sha256(64, 'a');
  EXPECT_EQ(parse_git_commit(sha256), sha256);
}

TEST(GitCommit, AnythingElseIsNotACommit) {
  EXPECT_FALSE(parse_git_commit("").has_value());
  EXPECT_FALSE(parse_git_commit("fatal: not a git repository\n").has_value());
  EXPECT_FALSE(parse_git_commit("'git' is not recognized as an internal or external command").has_value());
  EXPECT_FALSE(parse_git_commit("b06277004c48d3bea6bd7aa9836554fbfc75569").has_value());   // 39 digits
  EXPECT_FALSE(parse_git_commit("g06277004c48d3bea6bd7aa9836554fbfc755693").has_value());   // not hex
}

TEST(GitCommit, AFolderThatDoesNotExistGivesNoCommit) {
  EXPECT_FALSE(read_git_commit("this/folder/does/not/exist").has_value());
}

TEST(GitCommit, AFolderNameWithAQuoteIsNotPutIntoTheCommand) {
  EXPECT_FALSE(read_git_commit("evil\" & echo x & \"").has_value());
}

TEST(RetainedCache, TheNewestMessageOfATopicReplacesTheOlderAndKeepsItsPlace) {
  RetainedCache cache;
  cache.keep("platform/variables_spec", Json{{"v", 1}}, 10.0);
  cache.keep("glove/variables_spec", Json{{"v", 1}}, 10.0);
  cache.keep("platform/variables_spec", Json{{"v", 2}}, 10.0);

  const std::vector<RecordingLine> lines = cache.snapshot(std::nullopt);
  ASSERT_EQ(lines.size(), 2U);
  EXPECT_EQ(lines[0].topic, "platform/variables_spec");  // same time: the topic that came first stays first
  EXPECT_EQ(lines[0].message, (Json{{"v", 2}}));
  EXPECT_EQ(lines[1].topic, "glove/variables_spec");
}

TEST(RetainedCache, TheMazeAndItsDistanceMapComeBeforeTheRestWhateverTheTimes) {
  RetainedCache cache;
  cache.keep("platform/variables_spec", Json{{"v", 1}}, 1.0);
  cache.keep("plan/distance_map", Json{{"maze_id", "demo"}}, 2.0);
  cache.keep("vision/maze", Json{{"maze_id", "demo"}}, 3.0);

  std::vector<std::string> topics;
  for (const RecordingLine& line : cache.snapshot("demo")) {
    topics.push_back(line.topic);
  }
  EXPECT_EQ(topics, (std::vector<std::string>{"vision/maze", "plan/distance_map", "platform/variables_spec"}));
}

TEST(RetainedCache, AMazeWithoutAMatchingMazeIdIsLeftOut) {
  RetainedCache cache;
  cache.keep("vision/maze", Json{{"maze_id", "old"}}, 1.0);
  cache.keep("plan/distance_map", Json{{"rows", 2}}, 1.0);
  EXPECT_TRUE(cache.snapshot("demo").empty());
  EXPECT_TRUE(cache.snapshot(std::nullopt).empty());
}

TEST(RetainedCache, GameStateIsNeverInTheSnapshot) {
  RetainedCache cache;
  cache.keep("game/state", Json{{"state", "ready"}}, 1.0);
  EXPECT_TRUE(cache.snapshot("demo").empty());
}

BusOptions parse(std::vector<std::string> arguments) {
  std::vector<char*> pointers;
  for (std::string& argument : arguments) {
    pointers.push_back(argument.data());
  }
  return parse_broker_options(static_cast<int>(pointers.size()), pointers.data());
}

TEST(BrokerOptions, NoAddressMeansTheStationBroker) {
  const BusOptions options = parse({"recorder"});
  EXPECT_TRUE(options.host.empty());
  EXPECT_EQ(options.port, 0);
}

TEST(BrokerOptions, AnMqttAddressGivesHostAndPort) {
  const BusOptions options = parse({"recorder", "mqtt://127.0.0.1:1884"});
  EXPECT_EQ(options.host, "127.0.0.1");
  EXPECT_EQ(options.port, 1884);
}

TEST(BrokerOptions, AHostWithoutAPortKeepsTheDefaultPort) {
  const BusOptions options = parse({"recorder", "localhost"});
  EXPECT_EQ(options.host, "localhost");
  EXPECT_EQ(options.port, 0);
}

TEST(BrokerOptions, TooManyArgumentsAndAPortThatIsNotANumberAreRefused) {
  EXPECT_THROW(parse({"recorder", "mqtt://a:1", "extra"}), std::invalid_argument);
  EXPECT_THROW(parse({"recorder", "mqtt://a:port"}), std::invalid_argument);
}

TEST(BrokerOptions, APortMustBeAWholeNumberInRange) {
  EXPECT_THROW(parse({"recorder", "mqtt://a:1884x"}), std::invalid_argument);
  EXPECT_THROW(parse({"recorder", "mqtt://a:0"}), std::invalid_argument);
  EXPECT_THROW(parse({"recorder", "mqtt://a:65536"}), std::invalid_argument);
  EXPECT_THROW(parse({"recorder", "mqtt://a:"}), std::invalid_argument);
  EXPECT_EQ(parse({"recorder", "mqtt://a:65535"}).port, 65535);
}

}  // namespace
}  // namespace ondos::control_station
