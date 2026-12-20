// What the tests of the Control Station app share: the fake broker with the app's bus and the buses of the programs
// that talk to it, and the loop run for a virtual time (ondos/fakes/fakes.h).
#pragma once

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "app/command_sender.h"
#include "app/test_log.h"
#include "app/ui_log.h"
#include "ondos/bus.h"
#include "ondos/event_loop.h"
#include "ondos/fakes/fakes.h"
#include "ondos/generated/messages.h"
#include "ondos/generated/topics.h"
#include "ondos/json.h"

namespace ondos::control_station {

// Runs the loop for a virtual time (it takes no real time).
inline void run_for(EventLoop& loop, std::chrono::milliseconds duration) {
  loop.call_after(duration, [&loop] { loop.stop(); });
  loop.run();
}

// Resets the fake broker before the buses of a test exist (first member of CsAppTest).
struct FakeBrokerReset {
  FakeBrokerReset() { fakes::reset(); }
};

// A fresh file in the temp folder, removed after the test.
class TemporaryFile {
 public:
  explicit TemporaryFile(std::string_view name)
      : path_(std::filesystem::temp_directory_path() /
              (std::string("ondos_cs_app_") +
               ::testing::UnitTest::GetInstance()->current_test_info()->name() + "_" + std::string(name))) {
    std::filesystem::remove(path_);
  }
  ~TemporaryFile() {
    std::error_code ignored;
    std::filesystem::remove(path_, ignored);
  }
  TemporaryFile(const TemporaryFile&) = delete;
  TemporaryFile& operator=(const TemporaryFile&) = delete;

  [[nodiscard]] const std::filesystem::path& path() const { return path_; }

  [[nodiscard]] std::vector<Json> json_lines() const {
    std::vector<Json> lines;
    std::ifstream file(path_);
    std::string line;
    while (std::getline(file, line)) {
      lines.push_back(Json::parse(line));
    }
    return lines;
  }

 private:
  std::filesystem::path path_;
};

class CsAppTest : public ::testing::Test {
 protected:
  CsAppTest() {
    for (Bus* bus : {&app_bus_, &game_manager_, &vision_, &bridge_, &replay_}) {
      bus->connect();
    }
    run_for(loop_, kSettle);
  }

  void publish_game_state(msg::State state) {
    msg::GameState message;
    message.state = state;
    game_manager_.publish(message);
    run_for(loop_, kSettle);
  }

  void publish_reply(Bus& program_bus, std::string_view program, const std::string& request_id,
                     msg::ReplyResult result, std::optional<std::string> reason = std::nullopt) {
    msg::SysReply reply;
    reply.request_id = request_id;
    reply.result = result;
    reply.reason = std::move(reason);
    program_bus.publish(topics::sys_reply(program), message_fields(reply));
    run_for(loop_, kSettle);
  }

  // The cs/command messages the app published, oldest first.
  static std::vector<Json> published_commands() {
    std::vector<Json> commands;
    for (const fakes::PublishedMessage& published : fakes::published()) {
      if (published.topic == topics::kCsCommand) {
        commands.push_back(published.message);
      }
    }
    return commands;
  }

  static constexpr std::chrono::milliseconds kSettle{10};

  FakeBrokerReset reset_;
  EventLoop loop_;
  Bus app_bus_{loop_, "cs_app"};
  Bus game_manager_{loop_, "game_manager"};
  Bus vision_{loop_, "vision"};
  Bus bridge_{loop_, "bridge"};
  Bus replay_{loop_, "replay"};
  UiLog ui_log_{TestLog()};
  CommandSender sender_{app_bus_};
};

}  // namespace ondos::control_station
