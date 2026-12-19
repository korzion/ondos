#include "ondos/fixture_player.h"

#include <chrono>
#include <cmath>
#include <fstream>
#include <iterator>
#include <stdexcept>

#include "ondos/clock.h"
#include "ondos/generated/topics.h"

namespace ondos {
namespace {

constexpr double kConnectTimeoutS = 5.0;                   // bus.py connect()
constexpr std::chrono::milliseconds kConnectPoll{10};
constexpr std::chrono::milliseconds kAfterLastMessage{200};  // replay.py: QoS 1 messages leave first
constexpr double kMsPerS = 1000.0;

std::chrono::milliseconds whole_ms(double seconds) {
  return std::chrono::milliseconds(static_cast<std::int64_t>(std::ceil(seconds * kMsPerS)));
}

std::vector<std::uint8_t> read_bytes(const std::filesystem::path& path) {
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    throw std::runtime_error("cannot open " + path.u8string());
  }
  return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

// The program the line stands in for: the topic's writer, or the one the line names.
std::string writer_of(const FixtureLine& line, const TopicInfo& info) {
  if (line.message.is_object() && line.message.contains("writer") && line.message.at("writer").is_string() &&
      !line.message.at("writer").get<std::string>().empty()) {
    return line.message.at("writer").get<std::string>();
  }
  return std::string(info.writer);
}

}  // namespace

FixturePlayer::FixturePlayer(EventLoop& loop, std::filesystem::path file, BusOptions options)
    : loop_(loop), file_(std::move(file)), options_(std::move(options)), lines_(read_fixture(file_)) {}

std::size_t FixturePlayer::play() {
  start_s_ = now_s();
  loop_.post([this] { publish_due(); });
  loop_.run();
  for (auto& entry : buses_) {
    entry.second->close();
  }
  return next_;
}

void FixturePlayer::publish_due() {
  while (next_ < lines_.size()) {
    const FixtureLine& line = lines_[next_];
    const double left_s = start_s_ + line.t_s - now_s();
    if (left_s > 0.0) {
      loop_.call_after(whole_ms(left_s), [this] { publish_due(); });
      return;
    }
    const TopicInfo& info = *find_topic(line.topic);  // read_fixture refused unknown topics
    const std::string writer = writer_of(line, info);
    Bus& bus = bus_for(writer);
    if (!bus.is_connected()) {
      wait_for_connect(writer);
      return;
    }
    publish(bus, writer, info, line);
    ++next_;
  }
  loop_.call_after(kAfterLastMessage, [this] { loop_.stop(); });
}

Bus& FixturePlayer::bus_for(const std::string& writer) {
  auto found = buses_.find(writer);
  if (found == buses_.end()) {
    found = buses_.emplace(writer, std::make_unique<Bus>(loop_, writer, options_)).first;
    found->second->connect();
    connect_deadline_s_ = now_s() + kConnectTimeoutS;
  }
  return *found->second;
}

void FixturePlayer::wait_for_connect(const std::string& writer) {
  if (now_s() > connect_deadline_s_) {
    // Empty host and port 0 mean the station broker (BusOptions).
    const std::string host = options_.host.empty() ? std::string(constants::kBrokerHost) : options_.host;
    const int port = options_.port == 0 ? constants::kBrokerTcpPort : options_.port;
    throw std::runtime_error("fixture publisher: no broker at " + host + ":" + std::to_string(port) + " for writer " +
                             writer);
  }
  loop_.call_after(kConnectPoll, [this] { publish_due(); });
}

void FixturePlayer::publish(Bus& bus, const std::string& writer, const TopicInfo& info, const FixtureLine& line) {
  switch (info.payload) {
    case Payload::Json: {
      // bus.py envelope(): seq per topic from 0 on this connection; the line's own fields win ({**envelope, **msg}).
      std::uint64_t& seq = seq_[{writer, line.topic}];
      Json message = Json::object();
      message["timestamp_s"] = now_s();
      message["seq"] = seq++;
      message["version"] = info.version;
      message["writer"] = writer;
      for (const auto& field : line.message.items()) {
        message[field.key()] = field.value();
      }
      bus.publish_raw(line.topic, message);
      break;
    }
    case Payload::Jpeg:  // the line holds the name of a JPEG file next to the fixture
      bus.publish_jpeg(line.topic,
                       read_bytes(file_.parent_path() / std::filesystem::u8path(line.message.get<std::string>())));
      break;
    case Payload::Bool:
      bus.publish_raw(line.topic, line.message);
      break;
  }
}

}  // namespace ondos
