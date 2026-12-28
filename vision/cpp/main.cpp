// The Vision program of C · Vision (vision/__main__.py): reads the configuration, builds VisionNode and runs the event
// loop until Ctrl+C or the end of a clip. Exit code 0, 1 for an error at start, 2 for a wrong option.
#include <chrono>
#include <csignal>
#include <cstdint>
#include <exception>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "ondos/bus.h"
#include "ondos/event_loop.h"
#include "ondos/generated/topics.h"
#include "ondos/json.h"
#include "ondos/vision/command_line.h"
#include "ondos/vision/variables_file.h"
#include "ondos/vision/vision_config.h"
#include "ondos/vision/vision_node.h"
#include "ondos/vision/vision_variables.h"

namespace {

constexpr int kExitOk = 0;
constexpr int kExitFailure = 1;
constexpr int kExitBadOptions = 2;
constexpr auto kStopPollPeriod = std::chrono::milliseconds(50);

volatile std::sig_atomic_t g_is_stop_requested = 0;

void request_stop(int /*signal*/) { g_is_stop_requested = 1; }

int run(const ondos::vision::CommandLine& command_line) {
  namespace vision = ondos::vision;
  const vision::VisionConfig config = vision::load_vision_config(command_line.config_file);
  vision::VisionVariables variables;
  if (command_line.variables_file) {
    if (const std::optional<std::string> warning = vision::load_variables_file(*command_line.variables_file, variables)) {
      std::cerr << "vision: " << *warning << '\n';
    }
  }
  ondos::EventLoop loop;
  ondos::BusOptions bus_options;
  bus_options.host = command_line.host;
  bus_options.port = command_line.port;
  ondos::Bus bus(loop, std::string(vision::kProgramId), bus_options);

  vision::VisionNodeOptions options;
  options.camera_index = vision::camera_index_of(command_line, config.camera_index);
  options.clip_dir = command_line.clip_dir;
  options.record_dir = command_line.record_dir;
  options.maze_files_dir = command_line.maze_files_dir;
  options.variables_file = command_line.variables_file;
  options.publish_image = [&bus](std::vector<std::uint8_t> jpeg) {
    bus.publish_jpeg(ondos::topics::kVisionImage, std::move(jpeg));
  };
  vision::VisionNode node(
      loop, config, variables,
      [&bus](std::string_view topic, const ondos::Json& fields) { return bus.publish(topic, fields); }, options);
  vision::subscribe_inputs(bus, node);

  bus.connect();
  node.start();
  loop.call_every(kStopPollPeriod, [&loop] {
    if (g_is_stop_requested != 0) {
      std::clog << "vision: stopped by the user\n";
      loop.stop();
    }
  });
  loop.run();
  node.stop();
  bus.close();
  return kExitOk;
}

}  // namespace

int main(int argc, char** argv) {
  ondos::vision::CommandLine command_line;
  try {
    command_line = ondos::vision::parse_command_line(std::vector<std::string>(argv + 1, argv + argc),
                                                     {ONDOS_VISION_DEFAULT_CONFIG, ONDOS_DEFAULT_MAZE_FILES_DIR});
  } catch (const std::invalid_argument& error) {
    std::cerr << "vision: " << error.what() << '\n' << ondos::vision::usage_text();
    return kExitBadOptions;
  }
  if (command_line.is_help) {
    std::cout << ondos::vision::usage_text();
    return kExitOk;
  }
  std::signal(SIGINT, request_stop);
  std::signal(SIGTERM, request_stop);
#ifdef _WIN32
  std::signal(SIGBREAK, request_stop);
#endif
  try {
    return run(command_line);
  } catch (const std::exception& error) {
    std::cerr << "vision: " << error.what() << '\n';
    return kExitFailure;
  }
}
