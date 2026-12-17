// Recorder background process (E.5, IF-09): subscribes to every topic except vision/image and writes one file per game.
//
//   recorder [mqtt://host:port]      (default: the station broker of shared/interfaces/constants.json)
//
// It runs from the folder where `recordings/` belongs and, for the header, where git can name the commit. It keeps
// recording when the Control Station app closes. A file it cannot write ends the program with exit code 1.
#include <array>
#include <chrono>
#include <exception>
#include <functional>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>

#include "ondos/bus.h"
#include "ondos/clock.h"
#include "ondos/event_loop.h"
#include "ondos/generated/topics.h"
#include "program_support/program_support.h"
#include "recorder/git_commit.h"
#include "recorder/recorder.h"

namespace ondos::control_station {
namespace {

constexpr std::chrono::milliseconds kTailCheckPeriod{50};

// IF-09: every topic except vision/image, as the patterns the broker knows.
constexpr std::array kRecordedPatterns = {
    topics::kGameState,         topics::kGameWarning,   topics::kVisionBall,       topics::kVisionMaze,
    topics::kPlanDistanceMap,   topics::kPlanRoute,     topics::kVisionStatus,     topics::kVisionEvent,
    topics::kVisionEditState,   topics::kAiTargetTilt,  topics::kControlTargetTilt, topics::kAiStatus,
    topics::kPlatformState,     topics::kGloveState,    topics::kCsCommand,        topics::kCsVariablesAll,
    topics::kSysReplyAll,       topics::kVariablesSpecAll, topics::kSysOnlineAll};

class RecorderProgram {
 public:
  RecorderProgram(EventLoop& loop, BusOptions options, RecorderSettings settings)
      : loop_(loop),
        bus_(loop, std::string(kRecorderProgram), std::move(options)),
        recorder_(std::move(settings), now_s, [this] { bus_.resubscribe(); }) {}

  void start() {
    for (const std::string_view pattern : kRecordedPatterns) {
      bus_.subscribe(std::string(pattern), [this](const ReceivedMessage& received) {
        run_or_fail([&] { recorder_.on_message(received.topic, received.message, received.t_recv_s); });
      });
    }
    bus_.connect();
    loop_.call_every(kTailCheckPeriod, [this] { run_or_fail([this] { recorder_.tick(); }); });
    std::cout << "recorder started" << std::endl;
  }

  void close() {
    recorder_.close_file();
    bus_.close();
  }

  [[nodiscard]] bool has_failed() const { return has_failed_; }

 private:
  // A write error is not recoverable: close the file, then end the loop so main() can leave with exit code 1.
  void run_or_fail(const std::function<void()>& work) {
    try {
      work();
    } catch (const std::exception& error) {
      std::cerr << "recorder stopped after a write or runtime error: " << error.what() << std::endl;
      has_failed_ = true;
      loop_.stop();
    }
  }

  EventLoop& loop_;
  Bus bus_;
  Recorder recorder_;
  bool has_failed_ = false;
};

}  // namespace
}  // namespace ondos::control_station

int main(int argc, char** argv) {
  try {
    ondos::EventLoop loop;
    ondos::control_station::RecorderSettings settings;
    settings.git_commit = ondos::control_station::read_git_commit();
    ondos::control_station::RecorderProgram program(loop, ondos::control_station::parse_broker_options(argc, argv),
                                                    std::move(settings));
    ondos::control_station::stop_on_signal(loop);
    program.start();
    loop.run();
    program.close();
    return program.has_failed() ? 1 : 0;
  } catch (const std::exception& error) {
    std::cerr << "recorder failed to start: " << error.what() << std::endl;
    return 1;
  }
}
