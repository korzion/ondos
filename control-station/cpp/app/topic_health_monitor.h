// TopicHealthMonitor (E.5, E-R4, E.8): the age of the last message on every topic the app reads, which programs are
// online, a warning when two programs write the same topic, and the missing-data warnings of the other panels. The
// TypeScript TopicHealthMonitor (control-station/src/renderer/topicHealthMonitor.ts) is the specification; the look is
// Arif's design on #327. Its replay guard is not ported: the bus drops replayed messages before they get here.
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "app/test_log.h"
#include "ondos/bus.h"

namespace ondos::control_station {

// Health log (test E-T6): one line each time a topic's missing-data warning turns on or off.
inline constexpr char kHealthLogEnvironment[] = "ONDOS_HEALTH_LOG";

// A topic's line in the table, as it was at the last check_topics().
struct TopicRow {
  std::string_view topic;
  std::string writer;     // of the last message
  std::string age;
  std::string max_delay;
  std::string seq;
  std::string status;
  bool is_unhealthy = false;
};

struct ProgramState {
  std::string_view program;
  bool is_online = false;
};

class TopicHealthMonitor {
 public:
  using MissingChange = std::function<void(std::string_view topic, bool is_missing)>;

  // Subscribes to the topics of the table and to sys/online of every program. Replayed messages are dropped by the
  // bus: they say nothing about the live writer.
  TopicHealthMonitor(Bus& bus, TestLog health_log, MissingChange on_missing_change);
  ~TopicHealthMonitor();
  TopicHealthMonitor(const TopicHealthMonitor&) = delete;
  TopicHealthMonitor& operator=(const TopicHealthMonitor&) = delete;
  TopicHealthMonitor(TopicHealthMonitor&&) = delete;
  TopicHealthMonitor& operator=(TopicHealthMonitor&&) = delete;

  // ---- E.5 methods. on_message also takes the writer, for the two-writer warning (as the TypeScript app).
  void on_message(std::string_view topic, std::string_view writer, std::uint64_t seq, double t_recv_s);
  void on_online(std::string_view program, bool is_online);
  void check_topics(double now_s);

  // Not in the E.5 table (rule 9, noted on #330): every panel of the ImGui app draws itself once per frame.
  void draw() const;

  [[nodiscard]] std::vector<TopicRow> rows() const;
  [[nodiscard]] const std::vector<ProgramState>& programs() const;

 private:
  struct TopicHealth {
    std::string_view expected_writer;  // the topic's writer in topics.json
    std::optional<int> max_delay_ms;   // empty: the row never turns red for its age
    std::optional<double> last_t_recv_s;
    std::string last_wrong_writer;
    std::optional<double> last_wrong_t_recv_s;
    bool is_missing = false;
    TopicRow shown;
  };

  TopicHealth* find_topic_health(std::string_view topic);
  void update_missing(TopicHealth& health, double now_s);
  void draw_programs() const;
  void draw_table() const;

  Bus& bus_;
  TestLog health_log_;
  MissingChange on_missing_change_;
  std::vector<TopicHealth> topics_;
  std::vector<ProgramState> programs_;
  std::vector<SubscriptionId> subscriptions_;
};

}  // namespace ondos::control_station
