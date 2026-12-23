#include "run_test/d_t4.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "ondos/auto_controller/auto_controller_app.h"
#include "ondos/auto_controller/bus_wiring.h"
#include "ondos/bus.h"
#include "ondos/clock.h"
#include "ondos/event_loop.h"
#include "ondos/generated/messages.h"
#include "ondos/generated/topics.h"
#include "ondos/json.h"
#include "ondos/message.h"
#include "ondos/topic_info.h"

namespace ondos::auto_controller::test_runner {
namespace {

namespace fs = std::filesystem;

constexpr double kDT4ObserveTailS = 1.0;
constexpr double kDT4CasePreWindowS = 0.04;
constexpr double kDT4CasePostWindowS = 0.25;
constexpr double kDT4PostOnlineSettleS = 0.2;
constexpr std::chrono::milliseconds kConnectTimeout{5000};
constexpr std::chrono::milliseconds kClearConnectTimeout{3000};
constexpr std::chrono::milliseconds kAppStartupTimeout{10000};
constexpr std::chrono::milliseconds kPollPeriod{10};

struct ExpectedCommand {
  std::string topic;
  std::string maze_id;
  double max_tilt_deg = 0.0;
};

struct CaseStatus {
  std::int64_t ball_seq = 0;
  std::string mode;
  std::string status;
};

struct DT4Expected {
  std::map<std::int64_t, ExpectedCommand> commands;
  std::set<std::int64_t> blocked_ball_seqs;
  std::set<std::string> statuses;
  std::vector<CaseStatus> case_statuses;
};

std::string mode_to_topic(std::string_view mode) {
  if (mode == "ai") {
    return std::string(topics::kAiTargetTilt);
  }
  if (mode == "simple") {
    return std::string(topics::kControlTargetTilt);
  }
  throw std::runtime_error("unknown D-T4 mode: " + std::string(mode));
}

bool is_replay_message(const Json& message) {
  if (!message.is_object()) {
    return false;
  }
  const auto it = message.find("writer");
  return it != message.end() && it->is_string() &&
         it->get<std::string>() == msg::to_string(msg::Writer::kReplay);
}

std::string join_errors(const std::vector<std::string>& errors) {
  std::string out;
  const std::size_t limit = std::min<std::size_t>(errors.size(), 3);
  for (std::size_t i = 0; i < limit; ++i) {
    if (i > 0) {
      out += "; ";
    }
    out += errors[i];
  }
  return out;
}

template <typename Container>
std::string join_strings(const Container& items) {
  std::string out;
  bool first = true;
  for (const auto& item : items) {
    if (!first) {
      out += ", ";
    }
    first = false;
    out += item;
  }
  return out;
}

std::string join_seqs(const std::vector<std::int64_t>& seqs) {
  std::string out;
  for (std::size_t i = 0; i < seqs.size(); ++i) {
    if (i > 0) {
      out += ", ";
    }
    out += std::to_string(seqs[i]);
  }
  return out;
}

fs::path find_d_t4_fixture_path(const TestContext& t) {
  const fs::path preferred = t.fixture_dir() / "input.jsonl";
  std::error_code error;
  if (fs::exists(preferred, error)) {
    return preferred;
  }
  std::vector<fs::path> candidates;
  for (const fs::directory_entry& entry : fs::directory_iterator(t.fixture_dir())) {
    if (entry.is_regular_file(error) && entry.path().extension() == ".jsonl") {
      candidates.push_back(entry.path());
    }
  }
  std::sort(candidates.begin(), candidates.end());
  if (candidates.empty()) {
    throw std::runtime_error(t.test_id() + ": no *.jsonl fixture found in " + t.fixture_dir().u8string());
  }
  return candidates.front();
}

DT4Expected load_d_t4_expected(const TestContext& t) {
  const Json data = t.load_json("expected.json");
  const double max_tilt_deg = data.at("max_tilt_deg").get<double>();
  DT4Expected exp;
  for (const Json& item : data.at("expected_commands")) {
    const std::int64_t seq = item.at("ball_seq").get<std::int64_t>();
    ExpectedCommand cmd;
    cmd.topic = mode_to_topic(item.at("mode").get<std::string>());
    cmd.maze_id = item.at("maze_id").get<std::string>();
    cmd.max_tilt_deg = max_tilt_deg;
    exp.commands.emplace(seq, std::move(cmd));
  }
  for (const Json& seq : data.at("blocked_ball_seqs")) {
    exp.blocked_ball_seqs.insert(seq.get<std::int64_t>());
  }
  if (data.contains("expected_statuses")) {
    for (const Json& st : data.at("expected_statuses")) {
      exp.statuses.insert(st.get<std::string>());
    }
  }
  if (data.contains("expected_case_statuses")) {
    for (const Json& cs : data.at("expected_case_statuses")) {
      CaseStatus entry;
      entry.ball_seq = cs.at("ball_seq").get<std::int64_t>();
      entry.mode = cs.value("mode", "");
      entry.status = cs.at("status").get<std::string>();
      exp.case_statuses.push_back(std::move(entry));
    }
  }
  return exp;
}

std::pair<bool, std::string> validate_d_t4_fixture(const std::vector<Json>& lines) {
  std::map<std::string, std::int64_t> seq_counters;
  for (std::size_t i = 0; i < lines.size(); ++i) {
    const std::size_t line_no = i + 1;
    const Json& entry = lines[i];
    if (!entry.is_object() || !entry.contains("t_s") || !entry.contains("topic") || !entry.contains("msg")) {
      return {false, "line " + std::to_string(line_no) + ": missing t_s, topic, or msg"};
    }
    if (!entry["t_s"].is_number() || !entry["topic"].is_string()) {
      return {false, "line " + std::to_string(line_no) + ": invalid t_s or topic type"};
    }
    const double t_s = entry["t_s"].get<double>();
    if (!std::isfinite(t_s) || t_s < 0.0) {
      return {false, "line " + std::to_string(line_no) + ": invalid t_s value"};
    }
    const std::string topic = entry["topic"].get<std::string>();
    const TopicInfo* info = find_topic(topic);
    if (info == nullptr) {
      return {false, "line " + std::to_string(line_no) + ": unknown topic " + topic};
    }
    const Json& raw_msg = entry["msg"];
    if (info->payload == Payload::Bool) {
      if (!raw_msg.is_boolean()) {
        return {false, "line " + std::to_string(line_no) + ": expected bool payload"};
      }
      continue;
    }
    if (info->payload != Payload::Json) {
      continue;
    }
    if (!raw_msg.is_object()) {
      return {false, "line " + std::to_string(line_no) + ": JSON topic msg must be an object"};
    }
    Json full;
    full["timestamp_s"] = t_s;
    full["seq"] = ++seq_counters[topic];
    full["version"] = info->version;
    full["writer"] = info->writer;
    for (auto it = raw_msg.begin(); it != raw_msg.end(); ++it) {
      full[it.key()] = it.value();
    }
    CheckLog log;
    if (!check_message(topic, full, log)) {
      return {false, "line " + std::to_string(line_no) + ": " + topic + ": " + log.rejection};
    }
  }
  return {true, std::to_string(lines.size()) + " fixture lines valid"};
}

bool has_loaded_ai_model(const std::vector<ObservedMessage>& observed) {
  const std::string spec_topic = topics::variables_spec("ai");
  for (const ObservedMessage& obs : observed) {
    if (obs.topic != spec_topic || !obs.message.is_object()) {
      continue;
    }
    const auto vars_it = obs.message.find("variables");
    if (vars_it == obs.message.end() || !vars_it->is_array()) {
      continue;
    }
    for (const Json& var : *vars_it) {
      if (var.is_object() && var.value("name", "") == "model_version") {
        const auto val_it = var.find("value");
        if (val_it != var.end() && val_it->is_string()) {
          const std::string val = val_it->get<std::string>();
          return !val.empty() && val != "none";
        }
        return false;
      }
    }
  }
  return false;
}

std::vector<std::string> check_case_statuses(const std::vector<ObservedMessage>& observed,
                                             const std::vector<CaseStatus>& case_statuses, bool has_model) {
  std::map<std::int64_t, double> ball_times;
  std::map<std::int64_t, double> route_times;
  std::vector<std::pair<double, std::string>> status_events;

  for (const ObservedMessage& obs : observed) {
    if (!obs.message.is_object() || is_replay_message(obs.message)) {
      continue;
    }
    if (obs.topic == topics::kVisionBall && obs.message.contains("seq") && obs.message["seq"].is_number_integer()) {
      ball_times[obs.message["seq"].get<std::int64_t>()] = obs.t_recv_s;
    } else if (obs.topic == topics::kPlanRoute && obs.message.contains("ball_seq") &&
               obs.message["ball_seq"].is_number_integer()) {
      route_times[obs.message["ball_seq"].get<std::int64_t>()] = obs.t_recv_s;
    } else if (obs.topic == topics::kAiStatus) {
      status_events.emplace_back(obs.t_recv_s, obs.message.value("status", ""));
    }
  }

  std::vector<std::string> errors;
  for (const CaseStatus& cs : case_statuses) {
    const std::string want = (!has_model && cs.mode == "ai" && cs.status == "active") ? "no_model" : cs.status;
    std::optional<double> t_anchor;
    if (const auto it = ball_times.find(cs.ball_seq); it != ball_times.end()) {
      t_anchor = it->second;
    }
    if (const auto it = route_times.find(cs.ball_seq); it != route_times.end()) {
      t_anchor = t_anchor ? std::max(*t_anchor, it->second) : it->second;
    }
    if (!t_anchor.has_value()) {
      errors.push_back("seq " + std::to_string(cs.ball_seq) + ": missing input arrival timing");
      continue;
    }
    bool found = false;
    std::vector<std::string> seen;
    for (const auto& [t_s, st] : status_events) {
      if (t_s >= *t_anchor - kDT4CasePreWindowS && t_s <= *t_anchor + kDT4CasePostWindowS) {
        seen.push_back(st);
        if (st == want) {
          found = true;
        }
      }
    }
    if (!found) {
      errors.push_back("seq " + std::to_string(cs.ball_seq) + ": expected " + want + ", got [" + join_strings(seen) +
                       "]");
    }
  }
  return errors;
}

void verify_d_t4_results(TestContext& t, const std::vector<ObservedMessage>& observed, const DT4Expected& exp) {
  std::vector<Json> status_msgs;
  for (const ObservedMessage& obs : observed) {
    if (obs.topic == topics::kAiStatus && obs.message.is_object()) {
      status_msgs.push_back(obs.message);
    }
  }
  t.check("auto_controller runtime published ai/status", !status_msgs.empty(),
          std::to_string(status_msgs.size()) + " status msgs");

  const bool has_model = has_loaded_ai_model(observed);
  std::map<std::int64_t, ExpectedCommand> active_expected;
  for (const auto& [seq, cmd] : exp.commands) {
    if (has_model || cmd.topic != topics::kAiTargetTilt) {
      active_expected.emplace(seq, cmd);
    }
  }

  std::vector<std::string> schema_errors;
  std::vector<std::string> bound_errors;
  std::vector<std::string> forbidden_hits;
  std::vector<std::string> wrong_topic_hits;
  std::set<std::int64_t> answered;

  for (const ObservedMessage& obs : observed) {
    if (obs.topic != topics::kAiTargetTilt && obs.topic != topics::kControlTargetTilt) {
      continue;
    }
    Json copy = obs.message;
    CheckLog log;
    if (!check_message(obs.topic, copy, log)) {
      schema_errors.push_back(obs.topic + ": " + log.rejection);
      continue;
    }
    const std::int64_t seq = obs.message.at("ball_seq").get<std::int64_t>();
    const auto it = active_expected.find(seq);
    if (it == active_expected.end()) {
      forbidden_hits.push_back(obs.topic + ":" + std::to_string(seq));
      continue;
    }
    const ExpectedCommand& want = it->second;
    const double x_deg = obs.message.at("target_tilt_x_deg").get<double>();
    const double y_deg = obs.message.at("target_tilt_y_deg").get<double>();
    if (!std::isfinite(x_deg) || !std::isfinite(y_deg) || std::abs(x_deg) > want.max_tilt_deg ||
        std::abs(y_deg) > want.max_tilt_deg) {
      std::ostringstream oss;
      oss << "seq " << seq << ": (" << x_deg << ", " << y_deg << ") exceeds +/-" << want.max_tilt_deg;
      bound_errors.push_back(oss.str());
    }
    const std::string maze_id = obs.message.at("maze_id").get<std::string>();
    if (obs.topic != want.topic || maze_id != want.maze_id) {
      wrong_topic_hits.push_back("seq " + std::to_string(seq) + ": " + obs.topic + " != " + want.topic);
    }
    answered.insert(seq);
  }

  t.check("published commands pass IF-06 schemas", schema_errors.empty(), join_errors(schema_errors));
  t.check("published tilts finite and within +/-max_tilt_deg", bound_errors.empty(), join_errors(bound_errors));
  t.check("zero commands on blocked/stale/invalid/wrong-mode cases",
          forbidden_hits.empty() && wrong_topic_hits.empty(),
          "forbidden=[" + join_errors(forbidden_hits) + "], wrong_topic=[" + join_errors(wrong_topic_hits) + "]");

  std::vector<std::int64_t> missing_seqs;
  for (const auto& [seq, unused] : active_expected) {
    static_cast<void>(unused);
    if (answered.count(seq) == 0) {
      missing_seqs.push_back(seq);
    }
  }
  t.check("all valid samples answered on the selected mode topic", missing_seqs.empty(),
          "missing=[" + join_seqs(missing_seqs) + "], model_loaded=" + std::string(has_model ? "true" : "false"));

  std::set<std::string> required_statuses = exp.statuses;
  if (!has_model) {
    required_statuses.insert("no_model");
  }
  std::set<std::string> seen_statuses;
  for (const Json& msg : status_msgs) {
    if (msg.contains("status") && msg["status"].is_string()) {
      seen_statuses.insert(msg["status"].get<std::string>());
    }
  }
  std::vector<std::string> missing_statuses;
  for (const std::string& st : required_statuses) {
    if (seen_statuses.count(st) == 0) {
      missing_statuses.push_back(st);
    }
  }
  t.check("ai/status reported every expected reason", missing_statuses.empty(),
          "missing=[" + join_strings(missing_statuses) + "], seen=[" + join_strings(seen_statuses) + "]");

  const std::vector<std::string> case_errors = check_case_statuses(observed, exp.case_statuses, has_model);
  t.check("each D-T4 case reported its expected ai/status", case_errors.empty(), join_errors(case_errors));
}

bool run_until(EventLoop& loop, const std::function<bool()>& done, std::chrono::milliseconds limit) {
  if (done()) {
    return true;
  }
  bool is_done = false;
  const auto poll = loop.call_every(kPollPeriod, [&] {
    if (done()) {
      is_done = true;
      loop.stop();
    }
  });
  const auto timeout = loop.call_after(limit, [&] { loop.stop(); });
  loop.run();
  loop.cancel(poll);
  loop.cancel(timeout);
  return is_done;
}

void settle(EventLoop& loop, Bus& bus, const std::string& program) {
  bool is_seen = false;
  const auto id = bus.subscribe(topics::sys_online(program), [&](const ReceivedMessage&) { is_seen = true; });
  run_until(loop, [&] { return is_seen; }, kClearConnectTimeout);
  bus.unsubscribe(id);
}

void clear_d_t4_retained(const std::string& host, int port) {
  EventLoop loop;
  BusOptions opts;
  opts.host = host;
  opts.port = port;
  Bus bus(loop, "auto_controller", opts);
  bus.connect();
  if (!run_until(loop, [&] { return bus.is_connected(); }, kClearConnectTimeout)) {
    bus.close();
    return;
  }
  const std::vector<std::string> retained = {
      std::string(topics::kGameState),
      std::string(topics::kVisionMaze),
      std::string(topics::kPlanDistanceMap),
      topics::variables_spec("platform"),
      topics::variables_spec("ai"),
      topics::variables_spec("pid"),
      topics::cs_variables("ai"),
      topics::cs_variables("pid"),
      topics::sys_online("vision"),
  };
  for (const std::string& topic : retained) {
    bus.clear_retained(topic);
  }
  // Keep sys/online/auto_controller until settle() reads our own retained entry; bus.close() sets it to false.
  settle(loop, bus, "auto_controller");
  bus.close();
}

// Runs AutoControllerApp on its own EventLoop thread so t.play_fixture can run on the main thread.
class ScopedAppRunner {
 public:
  ScopedAppRunner(std::string host, int port) : host_(std::move(host)), port_(port) {
    thread_ = std::thread([this] { run(); });
    const auto deadline = std::chrono::steady_clock::now() + kAppStartupTimeout;
    while (!ready_.load() && !failed_.load() && std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(kPollPeriod);
    }
    if (!ready_.load()) {
      stop();
      throw std::runtime_error(error_.empty() ? "auto_controller did not come online" : error_);
    }
    std::this_thread::sleep_for(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::duration<double>(kDT4PostOnlineSettleS)));
  }

  ~ScopedAppRunner() { stop(); }

  ScopedAppRunner(const ScopedAppRunner&) = delete;
  ScopedAppRunner& operator=(const ScopedAppRunner&) = delete;

 private:
  void run() {
    try {
      EventLoop loop;
      BusOptions opts;
      opts.host = host_;
      opts.port = port_;
      Bus bus(loop, "auto_controller", opts);

      AutoControllerApp::Options app_opts;
      app_opts.models_dir = ONDOS_MODELS_DIR;
      AutoControllerApp app(
          [&bus](std::string_view topic, const Json& fields) { bus.publish(std::string(topic), fields); },
          [] { return now_s(); }, app_opts);
      subscribe_inputs(bus, app);

      bus.connect();
      if (!run_until(loop, [&] { return bus.is_connected(); }, kConnectTimeout)) {
        bus.close();
        error_ = "timed out waiting for D-T4 auto_controller MQTT bus to connect";
        failed_.store(true);
        return;
      }

      app.start();
      const auto status_timer = loop.call_every(AutoControllerApp::kStatusPeriod, [&app] { app.tick(); });
      const auto stop_poll = loop.call_every(kPollPeriod, [&] {
        if (stop_requested_.load()) {
          loop.stop();
        }
      });
      ready_.store(true);
      loop.run();

      loop.cancel(stop_poll);
      loop.cancel(status_timer);
      bus.close();
    } catch (const std::exception& exc) {
      error_ = exc.what();
      failed_.store(true);
    }
  }

  void stop() {
    stop_requested_.store(true);
    if (thread_.joinable()) {
      thread_.join();
    }
  }

  std::string host_;
  int port_ = 0;
  std::atomic<bool> ready_{false};
  std::atomic<bool> failed_{false};
  std::atomic<bool> stop_requested_{false};
  std::string error_;
  std::thread thread_;
};

}  // namespace

void run_d_t4(TestContext& t, const std::string& host, int port) {
  const fs::path fixture_path = find_d_t4_fixture_path(t);
  const std::string fixture_name = fixture_path.filename().u8string();
  const std::vector<Json> lines = t.load_jsonl(fixture_name);
  const auto [schema_ok, schema_detail] = validate_d_t4_fixture(lines);
  t.check("fixture lines pass IF-09 and topic schemas", !lines.empty() && schema_ok, schema_detail);
  if (lines.empty() || !schema_ok) {
    return;
  }

  const DT4Expected exp = load_d_t4_expected(t);
  t.check("fixture covers valid and blocked cases", !exp.commands.empty() && !exp.blocked_ball_seqs.empty(),
          std::to_string(exp.commands.size()) + " expected, " + std::to_string(exp.blocked_ball_seqs.size()) +
              " blocked");

  t.require_broker();

  double max_t_s = 0.0;
  for (const Json& entry : lines) {
    max_t_s = std::max(max_t_s, entry.at("t_s").get<double>());
  }
  const auto observe_duration = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::duration<double>(max_t_s + kDT4ObserveTailS));

  struct RetainedGuard {
    std::string host;
    int port;
    ~RetainedGuard() {
      try {
        clear_d_t4_retained(host, port);
      } catch (...) {
      }
    }
  } guard{host, port};

  clear_d_t4_retained(host, port);
  std::vector<ObservedMessage> observed;
  {
    ScopedAppRunner app(host, port);
    observed = t.observe(
        {
            std::string(topics::kAiTargetTilt),
            std::string(topics::kControlTargetTilt),
            std::string(topics::kAiStatus),
            topics::variables_spec("ai"),
            std::string(topics::kVisionBall),
            std::string(topics::kPlanRoute),
        },
        observe_duration, [&] { t.play_fixture(fixture_name); });
  }
  verify_d_t4_results(t, observed, exp);
}

}  // namespace ondos::auto_controller::test_runner
