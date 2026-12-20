// Playback tool (IF-09): shows a recorded game on the live broker, or feeds a module under test with a fixture.
//
//   replay [listen] [--recordings FOLDER]      waits for cs/command replay (default folder: recordings)
//   replay replay FILE [--speed 0.5|1|2]       plays a recording and ends
//   replay fixture FILE                        plays a fixture file on a local test broker and ends
//
// --host and --port name another broker than the station broker of shared/interfaces/constants.json.
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include "ondos/event_loop.h"
#include "ondos/fixture_player.h"
#include "program_support/program_support.h"
#include "replay/replay_commands.h"
#include "replay/replay_options.h"

namespace ondos::control_station {
namespace {

constexpr int kExitError = 1;
constexpr int kExitUsage = 2;

void run_listen(EventLoop& loop, const ReplayOptions& options) {
  ReplayCommands commands(loop, options.bus);
  commands.listen(options.recordings);
  std::cout << "waiting for cs/command replay (recordings: "
            << std::filesystem::absolute(options.recordings).u8string() << ")" << std::endl;
  loop.run();
  commands.close();
}

// Returns the exit code.
int run_replay(EventLoop& loop, const ReplayOptions& options) {
  ReplayCommands commands(loop, options.bus);
  // Posted: a recording without a line to play is finished before the loop runs.
  commands.play(options.file, options.speed, [&loop] { loop.post([&loop] { loop.stop(); }); });
  loop.run();
  commands.close();
  return commands.failure() ? kExitError : 0;  // the reason is printed already
}

void run_fixture(EventLoop& loop, const ReplayOptions& options) {
  FixturePlayer player(loop, options.file, options.bus);
  std::cout << "sent " << player.play() << " messages" << std::endl;
}

// Returns the exit code.
int run(const ReplayOptions& options) {
  EventLoop loop;
  stop_on_signal(loop);
  switch (options.mode) {
    case ReplayMode::kListen:
      run_listen(loop, options);
      break;
    case ReplayMode::kReplay:
      return run_replay(loop, options);
    case ReplayMode::kFixture:
      run_fixture(loop, options);
      break;
  }
  return 0;
}

}  // namespace
}  // namespace ondos::control_station

int main(int argc, char** argv) {
  using namespace ondos::control_station;
  ReplayOptions options;
  try {
    options = parse_replay_options(std::vector<std::string>(argv + 1, argv + argc));
  } catch (const std::invalid_argument& error) {
    std::cerr << "replay: " << error.what() << '\n' << kReplayUsage << std::endl;
    return kExitUsage;
  }
  try {
    return run(options);
  } catch (const std::exception& error) {
    std::cerr << "replay: " << error.what() << std::endl;
    return kExitError;
  }
}
