#include <gtest/gtest.h>

#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

#include "bridge_options.h"

namespace ondos::bridge {
namespace {

using Args = std::vector<std::string>;

TEST(BridgeOptions, OnlyThePortIsRequired) {
  const BridgeOptions options = parse_options({"--port", "COM5"});
  EXPECT_EQ(options.port_name, "COM5");
  EXPECT_EQ(options.variables_file, std::filesystem::u8path(ONDOS_BRIDGE_DEFAULT_CONFIG));
  EXPECT_TRUE(options.broker_host.empty());  // the Bus then uses the station broker host
  EXPECT_EQ(options.broker_port, 0);
  EXPECT_FALSE(options.inject_file.has_value());
  EXPECT_FALSE(options.is_help_requested);
}

TEST(BridgeOptions, TheDefaultConfigFileIsInTheCppFolderOfThePlatform) {
  const std::string path = std::filesystem::u8path(ONDOS_BRIDGE_DEFAULT_CONFIG).generic_string();
  EXPECT_NE(path.find("tilting-platform/cpp/config/bridge_config.json"), std::string::npos);
}

TEST(BridgeOptions, EveryOptionIsRead) {
  const BridgeOptions options = parse_options({"--port", "/dev/ttyUSB0", "--config", "values.json", "--broker-host",
                                               "192.168.1.5", "--broker-port", "1884", "--inject", "glove_data.json"});
  EXPECT_EQ(options.port_name, "/dev/ttyUSB0");
  EXPECT_EQ(options.variables_file, std::filesystem::path("values.json"));
  EXPECT_EQ(options.broker_host, "192.168.1.5");
  EXPECT_EQ(options.broker_port, 1884);
  EXPECT_EQ(options.inject_file, std::filesystem::path("glove_data.json"));
}

TEST(BridgeOptions, HelpNeedsNoPort) {
  EXPECT_TRUE(parse_options({"--help"}).is_help_requested);
  EXPECT_FALSE(usage_text().empty());
}

TEST(BridgeOptions, ErrorsAreRuntimeErrorsWithAClearText) {
  const std::vector<Args> bad = {{},                                  // no --port
                                 {"--port"},                          // no value
                                 {"--port", "COM5", "--config"},      // no value at the end
                                 {"--port", "COM5", "--verbose"},     // unknown option
                                 {"COM5"},                            // not an option
                                 {"--port", "COM5", "--broker-port", "abc"},
                                 {"--port", "COM5", "--broker-port", "0"},
                                 {"--port", "COM5", "--broker-port", "70000"},
                                 {"--port", "COM5", "--broker-port", "18x"},
                                 {"--port", "COM5", "--broker-port", ""}};
  for (const Args& args : bad) {
    try {
      parse_options(args);
      ADD_FAILURE() << "no error for " << (args.empty() ? std::string("no arguments") : args.back());
    } catch (const std::runtime_error& error) {
      EXPECT_GT(std::string(error.what()).size(), 10U);
    }
  }
}

TEST(BridgeOptions, TheTextNamesTheOptionThatIsWrong) {
  try {
    parse_options({"--port", "COM5", "--verbose"});
    FAIL();
  } catch (const std::runtime_error& error) {
    EXPECT_NE(std::string(error.what()).find("--verbose"), std::string::npos);
  }
  try {
    parse_options({"--port", "COM5", "--broker-port", "abc"});
    FAIL();
  } catch (const std::runtime_error& error) {
    EXPECT_NE(std::string(error.what()).find("--broker-port"), std::string::npos);
  }
}

}  // namespace
}  // namespace ondos::bridge
