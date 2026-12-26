// The command line of the game_manager program: the broker address and --config.
#include "game_manager/game_manager_options.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

namespace ondos::control_station {
namespace {

// argv as main() gets it, with the program name first.
GameManagerOptions parse(std::vector<std::string> args) {
  args.insert(args.begin(), "game_manager");
  std::vector<char*> argv;
  for (std::string& arg : args) {
    argv.push_back(arg.data());
  }
  return parse_game_manager_options(static_cast<int>(argv.size()), argv.data());
}

TEST(GameManagerOptions, NoArgumentsGiveTheStationBrokerAndTheDefaultFile) {
  const GameManagerOptions options = parse({});
  EXPECT_TRUE(options.broker.host.empty());
  EXPECT_EQ(options.broker.port, 0);
  EXPECT_EQ(options.variables_file, std::filesystem::u8path(ONDOS_GAME_MANAGER_DEFAULT_CONFIG));
}

TEST(GameManagerOptions, TheBrokerAndTheFileCanComeInEitherOrder) {
  for (const auto& args : {std::vector<std::string>{"mqtt://localhost:1884", "--config", "values.json"},
                           std::vector<std::string>{"--config", "values.json", "mqtt://localhost:1884"}}) {
    const GameManagerOptions options = parse(args);
    EXPECT_EQ(options.broker.host, "localhost");
    EXPECT_EQ(options.broker.port, 1884);
    EXPECT_EQ(options.variables_file, std::filesystem::path("values.json"));
  }
}

TEST(GameManagerOptions, BadCommandLinesAreRefused) {
  EXPECT_THROW(parse({"--config"}), std::invalid_argument);  // no file after it
  EXPECT_THROW(parse({"mqtt://a:1884", "mqtt://b:1884"}), std::invalid_argument);
  EXPECT_THROW(parse({"mqtt://localhost:port"}), std::invalid_argument);
}

}  // namespace
}  // namespace ondos::control_station
