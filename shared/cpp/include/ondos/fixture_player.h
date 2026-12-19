// Fixture mode of the playback tool (IF-09): publishes a fixture file at its times on a local test broker. Used by
// TestContext::play_fixture and by the replay program. Never used while the live system runs.
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "ondos/bus.h"
#include "ondos/event_loop.h"
#include "ondos/recording.h"
#include "ondos/topic_info.h"

namespace ondos {

// Every writer gets its own connection, made when its first line is due, so sys/online/<program> is true while the
// fixture plays. The envelope is filled in where a line leaves it out; writer is the topic's real writer, so the
// module under test takes the data as live.
class FixturePlayer {
 public:
  // Reads the file; throws std::runtime_error naming the file and line if it is not a fixture.
  FixturePlayer(EventLoop& loop, std::filesystem::path file, BusOptions options);

  // Runs the loop until the last line is sent (or until somebody stops the loop), closes the connections and returns
  // the number of messages sent. Throws std::runtime_error if no broker answers.
  std::size_t play();

 private:
  void publish_due();
  Bus& bus_for(const std::string& writer);
  void wait_for_connect(const std::string& writer);
  void publish(Bus& bus, const std::string& writer, const TopicInfo& info, const FixtureLine& line);

  EventLoop& loop_;
  std::filesystem::path file_;
  BusOptions options_;
  std::vector<FixtureLine> lines_;
  std::size_t next_ = 0;
  double start_s_ = 0.0;
  double connect_deadline_s_ = 0.0;
  std::map<std::string, std::unique_ptr<Bus>> buses_;
  std::map<std::pair<std::string, std::string>, std::uint64_t> seq_;
};

}  // namespace ondos
