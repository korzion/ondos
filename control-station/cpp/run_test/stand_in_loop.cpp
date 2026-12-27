#include "run_test/stand_in_loop.h"

#include <chrono>
#include <exception>
#include <stdexcept>
#include <thread>
#include <utility>

#include "ondos/generated/topics.h"
#include "run_test/wait_until.h"

namespace ondos::control_station::requirement_tests {
namespace {

constexpr char kListeningProgram[] = "game_manager";  // a program that reads cs/command (IF-07)
constexpr std::chrono::seconds kConnectLimit{5};

// Only listens. Without the bus's checks, so that a wrong command of the app reaches the test instead of being
// dropped, and without sys/online, which belongs to the stand-in for the program.
BusOptions listener_options(BusOptions broker) {
  broker.check_messages = false;
  broker.announce_online = false;
  return broker;
}

}  // namespace

StandInLoop::StandInLoop(const BusOptions& broker) : bus_(loop_, kListeningProgram, listener_options(broker)) {
  bus_.subscribe(
      std::string(topics::kCsCommand),
      [this](const ReceivedMessage& received) {
        const std::lock_guard<std::mutex> lock(mutex_);
        commands_.push_back({received.t_recv_s, received.message});
      },
      ReplayMessages::Accept);
  loop_.call_every(kWaitPollPeriod, [this] { watch_connection(); });
}

EventLoop& StandInLoop::loop() { return loop_; }

void StandInLoop::run_while(const std::function<void()>& test) {
  bus_.connect();
  std::thread thread([this] { run(); });
  std::exception_ptr error;
  try {
    if (!wait_until([this] { return has_connected(); }, kConnectLimit)) {
      throw std::runtime_error("the test cannot connect to the broker");
    }
    test();
  } catch (...) {
    error = std::current_exception();  // the thread must end first
  }
  loop_.stop();
  thread.join();
  bus_.close();
  if (error) {
    std::rethrow_exception(error);
  }
}

void StandInLoop::post(EventLoop::Task task) { loop_.post(std::move(task)); }

std::vector<ReceivedCommand> StandInLoop::commands() const {
  const std::lock_guard<std::mutex> lock(mutex_);
  return commands_;
}

std::vector<ReceivedCommand> StandInLoop::commands_between(double start_s, double end_s) const {
  std::vector<ReceivedCommand> found;
  for (ReceivedCommand& command : commands()) {
    if (command.t_recv_s >= start_s && command.t_recv_s <= end_s) {
      found.push_back(std::move(command));
    }
  }
  return found;
}

std::string StandInLoop::problem() const {
  const std::lock_guard<std::mutex> lock(mutex_);
  return problem_;
}

void StandInLoop::run() {
  try {
    loop_.run();
  } catch (const std::exception& error) {
    const std::lock_guard<std::mutex> lock(mutex_);
    problem_ = error.what();
  }
}

void StandInLoop::watch_connection() {
  const std::lock_guard<std::mutex> lock(mutex_);
  if (bus_.is_connected()) {
    has_connected_ = true;
  } else if (has_connected_) {
    problem_ = "lost the connection to the broker during the test";
  }
}

bool StandInLoop::has_connected() const {
  const std::lock_guard<std::mutex> lock(mutex_);
  return has_connected_;
}

}  // namespace ondos::control_station::requirement_tests
