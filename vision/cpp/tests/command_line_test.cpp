// Unit tests of the Vision command line (vision/tests/test_camera_option.py and the options of vision/__main__.py).
#include <gtest/gtest.h>

#include <stdexcept>
#include <string>
#include <vector>

#include "ondos/vision/command_line.h"

namespace ondos::vision {
namespace {

constexpr int kConfigCameraIndex = 1;

const CommandLineDefaults kDefaults{"vision/config/vision_config.json", "shared/mazes"};

CommandLine parse(const std::vector<std::string>& arguments) { return parse_command_line(arguments, kDefaults); }

TEST(CommandLine, WithoutOptionsTheDefaultsAreUsed) {
  const CommandLine command_line = parse({});
  EXPECT_EQ(command_line.config_file, kDefaults.config_file);
  EXPECT_EQ(command_line.maze_files_dir, kDefaults.maze_files_dir);
  EXPECT_FALSE(command_line.variables_file);
  EXPECT_FALSE(command_line.clip_dir);
  EXPECT_FALSE(command_line.record_dir);
  EXPECT_TRUE(command_line.host.empty());
  EXPECT_EQ(command_line.port, 0);
  EXPECT_FALSE(command_line.is_help);
}

TEST(CommandLine, WithoutTheOptionTheCameraOfTheConfigFileIsUsed) {
  EXPECT_EQ(camera_index_of(parse({}), kConfigCameraIndex), kConfigCameraIndex);
}

TEST(CommandLine, TheOptionReplacesTheCameraOfTheConfigFile) {
  EXPECT_EQ(camera_index_of(parse({"--camera", "3"}), kConfigCameraIndex), 3);
}

TEST(CommandLine, ACameraIndexThatIsNotAWholeNumberIsRefused) {
  for (const std::string text : {"-1", "1.5", "usb", "\xC2\xB2", "", " 1"}) {  // "\xC2\xB2" is "²"
    EXPECT_THROW(parse({"--camera", text}), std::invalid_argument) << text;
  }
}

TEST(CommandLine, EveryOptionIsRead) {
  const CommandLine command_line =
      parse({"--config", "c.json", "--variables-file", "v.json", "--clip", "clip", "--record", "rec", "--maze-files",
             "mazes", "--host", "10.0.0.2", "--port", "1884"});
  EXPECT_EQ(command_line.config_file, "c.json");
  EXPECT_EQ(command_line.variables_file, std::filesystem::path("v.json"));
  EXPECT_EQ(command_line.clip_dir, std::filesystem::path("clip"));
  EXPECT_EQ(command_line.record_dir, std::filesystem::path("rec"));
  EXPECT_EQ(command_line.maze_files_dir, "mazes");
  EXPECT_EQ(command_line.host, "10.0.0.2");
  EXPECT_EQ(command_line.port, 1884);
}

TEST(CommandLine, HelpIsRead) { EXPECT_TRUE(parse({"--help"}).is_help); }

TEST(CommandLine, WrongOptionsAreRefused) {
  EXPECT_THROW(parse({"--show"}), std::invalid_argument);  // with the overlay, #306
  EXPECT_THROW(parse({"--camera"}), std::invalid_argument);
  EXPECT_THROW(parse({"--port", "0"}), std::invalid_argument);
  EXPECT_THROW(parse({"--port", "65536"}), std::invalid_argument);
  EXPECT_THROW(parse({"--unknown", "x"}), std::invalid_argument);
}

}  // namespace
}  // namespace ondos::vision
