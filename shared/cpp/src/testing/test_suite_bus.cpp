// The bus helpers of TestContext (library ondos::testing_bus, which links the real Bus, EventLoop and clock):
// require_broker, play_fixture and observe, as shared/testing/runner.py and the fixture mode of
// shared/tools/replay/replay.py.
#include <mosquitto.h>

#include <asio/connect.hpp>
#include <asio/io_context.hpp>
#include <asio/ip/tcp.hpp>
#include <asio/steady_timer.hpp>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <utility>

#include "ondos/bus.h"
#include "ondos/clock.h"
#include "ondos/event_loop.h"
#include "ondos/recording.h"
#include "ondos/test_suite.h"
#include "ondos/topic_info.h"
#include "test_suite_errors.h"

namespace ondos {
namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

constexpr auto kBrokerProbeTimeout = std::chrono::seconds(1);     // runner.py require_broker
constexpr auto kConnectTimeout = std::chrono::seconds(5);         // bus.py connect()
constexpr auto kAfterLastMessage = std::chrono::milliseconds(200);  // replay.py: QoS 1 messages leave first
constexpr auto kConnectPoll = std::chrono::milliseconds(10);
constexpr auto kSubscribeWait = std::chrono::seconds(3);          // runner.py observe: ready.wait(3)
constexpr auto kAfterSubscribe = std::chrono::milliseconds(200);  // runner.py observe: time.sleep(0.2)

std::chrono::milliseconds whole_ms(Clock::duration duration) {
  return std::chrono::ceil<std::chrono::milliseconds>(duration);
}

std::vector<std::uint8_t> read_bytes(const fs::path& path) {
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    throw std::runtime_error("cannot open " + path.u8string());
  }
  return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

// Fixture mode of the playback tool: the lines at their times, one connection per writer (made when its first line
// is due, as replay.py), the envelope filled in where the line leaves it out.
class FixturePlayer {
 public:
  FixturePlayer(fs::path file, std::string host, int port)
      : file_(std::move(file)), host_(std::move(host)), port_(port), lines_(read_fixture(file_)) {}

  void play() {
    start_ = Clock::now();
    loop_.post([this] { publish_due(); });
    loop_.run();
    for (auto& entry : buses_) {
      entry.second->close();
    }
  }

 private:
  void publish_due() {
    while (next_ < lines_.size()) {
      const FixtureLine& line = lines_[next_];
      const auto due = start_ + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(line.t_s));
      if (Clock::now() < due) {
        loop_.call_after(whole_ms(due - Clock::now()), [this] { publish_due(); });
        return;
      }
      const TopicInfo& info = *find_topic(line.topic);  // read_fixture refused unknown topics
      std::string writer(info.writer);
      if (line.message.is_object() && line.message.contains("writer") && line.message.at("writer").is_string() &&
          !line.message.at("writer").get<std::string>().empty()) {
        writer = line.message.at("writer").get<std::string>();
      }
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

  Bus& bus_for(const std::string& writer) {
    auto found = buses_.find(writer);
    if (found == buses_.end()) {
      BusOptions options;
      options.host = host_;
      options.port = port_;
      found = buses_.emplace(writer, std::make_unique<Bus>(loop_, writer, options)).first;
      found->second->connect();
      connect_deadline_ = Clock::now() + kConnectTimeout;
    }
    return *found->second;
  }

  void wait_for_connect(const std::string& writer) {
    if (Clock::now() > connect_deadline_) {
      throw std::runtime_error("fixture publisher: no broker at " + host_ + ":" + std::to_string(port_) +
                               " for writer " + writer);
    }
    loop_.call_after(kConnectPoll, [this] { publish_due(); });
  }

  void publish(Bus& bus, const std::string& writer, const TopicInfo& info, const FixtureLine& line) {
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
        bus.publish_jpeg(line.topic, read_bytes(file_.parent_path() / fs::u8path(line.message.get<std::string>())));
        break;
      case Payload::Bool:
        bus.publish_raw(line.topic, line.message);
        break;
    }
  }

  fs::path file_;
  std::string host_;
  int port_;
  std::vector<FixtureLine> lines_;
  std::size_t next_ = 0;
  Clock::time_point start_;
  Clock::time_point connect_deadline_;
  EventLoop loop_;
  std::map<std::string, std::unique_ptr<Bus>> buses_;  // declared after loop_: closed and destroyed before it
  std::map<std::pair<std::string, std::string>, std::uint64_t> seq_;
};

// A plain MQTT client that only subscribes: it publishes nothing, not even sys/online (runner.py observe).
class Observer {
 public:
  Observer(const std::string& client_id, const std::vector<std::string>& patterns) : patterns_(patterns) {
    static const int init = mosquitto_lib_init();
    if (init != MOSQ_ERR_SUCCESS) {
      throw std::runtime_error(std::string("libmosquitto: ") + mosquitto_strerror(init));
    }
    mosq_ = mosquitto_new(client_id.c_str(), true, this);
    if (mosq_ == nullptr) {
      throw std::runtime_error("libmosquitto: cannot create the observing client");
    }
    mosquitto_connect_callback_set(mosq_, &Observer::on_connect);
    mosquitto_message_callback_set(mosq_, &Observer::on_message);
  }

  ~Observer() {
    if (is_running_) {
      mosquitto_disconnect(mosq_);
      mosquitto_loop_stop(mosq_, false);
    }
    mosquitto_destroy(mosq_);
  }

  Observer(const Observer&) = delete;
  Observer& operator=(const Observer&) = delete;
  Observer(Observer&&) = delete;
  Observer& operator=(Observer&&) = delete;

  void start(const std::string& host, int port) {
    int rc = mosquitto_connect(mosq_, host.c_str(), port, 60);
    if (rc != MOSQ_ERR_SUCCESS) {
      throw std::runtime_error("observe: cannot connect to " + host + ":" + std::to_string(port) + " (" +
                               mosquitto_strerror(rc) + ")");
    }
    rc = mosquitto_loop_start(mosq_);
    if (rc != MOSQ_ERR_SUCCESS) {
      throw std::runtime_error(std::string("observe: libmosquitto network thread: ") + mosquitto_strerror(rc));
    }
    is_running_ = true;
  }

  // Waits until the subscriptions are sent; like runner.py it goes on after the time limit anyway.
  void wait_until_subscribed(std::chrono::milliseconds limit) {
    std::unique_lock<std::mutex> lock(mutex_);
    subscribed_.wait_for(lock, limit, [this] { return is_subscribed_; });
  }

  std::vector<ObservedMessage> take() {
    if (is_running_) {
      mosquitto_disconnect(mosq_);
      mosquitto_loop_stop(mosq_, false);
      is_running_ = false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    return std::move(received_);
  }

 private:
  static void on_connect(mosquitto* mosq, void* obj, int rc) {
    auto& self = *static_cast<Observer*>(obj);
    if (rc != 0) {
      return;
    }
    for (const auto& pattern : self.patterns_) {
      mosquitto_subscribe(mosq, nullptr, pattern.c_str(), 1);
    }
    std::lock_guard<std::mutex> lock(self.mutex_);
    self.is_subscribed_ = true;
    self.subscribed_.notify_all();
  }

  static void on_message(mosquitto* /*mosq*/, void* obj, const mosquitto_message* m) {
    auto& self = *static_cast<Observer*>(obj);
    ObservedMessage message;
    message.t_recv_s = now_s();
    message.topic = m->topic;
    const auto* bytes = static_cast<const std::uint8_t*>(m->payload);
    const std::vector<std::uint8_t> payload(bytes, bytes + m->payloadlen);
    const TopicInfo* info = find_topic(message.topic);
    if (payload.empty()) {
      message.message = nullptr;
    } else if (info != nullptr && info->payload == Payload::Jpeg) {
      message.message = Json::binary(payload);
    } else {
      // JSON where it parses, else the raw bytes (runner.py: json.loads, else bytes).
      message.message = Json::parse(payload.begin(), payload.end(), nullptr, false);
      if (message.message.is_discarded()) {
        message.message = Json::binary(payload);
      }
    }
    std::lock_guard<std::mutex> lock(self.mutex_);
    self.received_.push_back(std::move(message));
  }

  std::vector<std::string> patterns_;
  mosquitto* mosq_ = nullptr;
  bool is_running_ = false;
  std::mutex mutex_;
  std::condition_variable subscribed_;
  bool is_subscribed_ = false;
  std::vector<ObservedMessage> received_;
};

}  // namespace

void TestContext::require_broker() const {
  asio::io_context io;
  asio::ip::tcp::resolver resolver(io);
  asio::ip::tcp::socket socket(io);
  asio::steady_timer timer(io, kBrokerProbeTimeout);
  bool connected = false;
  std::error_code resolve_error;
  const auto endpoints = resolver.resolve(host_, std::to_string(port_), resolve_error);
  if (!resolve_error) {
    asio::async_connect(socket, endpoints, [&](const std::error_code& error, const asio::ip::tcp::endpoint&) {
      connected = !error;
      timer.cancel();
    });
    timer.async_wait([&](const std::error_code& error) {
      if (!error) {
        socket.close();
      }
    });
    io.run();
  }
  if (!connected) {
    throw test_suite_detail::BrokerMissing("no MQTT broker at " + host_ + ":" + std::to_string(port_) +
                                           ". Start one with:\n  mosquitto -c shared/bus/mosquitto.conf");
  }
}

void TestContext::play_fixture(const std::string& name) {
  require_broker();
  FixturePlayer(path(name), host_, port_).play();
}

std::vector<ObservedMessage> TestContext::observe(const std::vector<std::string>& patterns,
                                                  std::chrono::milliseconds duration,
                                                  const std::function<void()>& start) {
  require_broker();
  std::ostringstream client_id;
  client_id << "ondos-test-" << test_id_ << "-" << std::hex << reinterpret_cast<std::uintptr_t>(this);
  Observer observer(client_id.str(), patterns);
  observer.start(host_, port_);
  observer.wait_until_subscribed(kSubscribeWait);
  std::this_thread::sleep_for(kAfterSubscribe);
  // The duration counts from the call of start, so a start that blocks (play_fixture) does not lengthen it.
  const auto end = Clock::now() + duration;
  if (start) {
    start();
  }
  std::this_thread::sleep_until(end);
  return observer.take();
}

}  // namespace ondos
