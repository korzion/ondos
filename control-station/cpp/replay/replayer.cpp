#include "replay/replayer.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <utility>

#include "ondos/clock.h"
#include "ondos/generated/messages.h"
#include "ondos/generated/topics.h"
#include "ondos/topic_info.h"
#include "replay/replay_rules.h"

namespace ondos::control_station {
namespace {

constexpr std::chrono::milliseconds kConnectPollPeriod{10};
constexpr std::chrono::seconds kConnectTimeout{5};  // as the FixturePlayer and bus.py connect()
constexpr double kMsPerS = 1000.0;
// One part of a seek takes about 20 ms, so the tool still answers commands while it reads a long recording.
constexpr std::size_t kLinesPerSeekPart = 1000;
// After a seek the last message of a topic that is not retained is sent again only if it is this recent.
constexpr double kRecentS = 1.0;
// A paused replay also shows what comes this soon after the position. At 0:00 that is the maze (the Recorder writes the
// retained messages with the time of the first line) and the first ball, which comes one camera frame later.
constexpr double kPausedLookAheadS = 0.05;

constexpr char kTimestampField[] = "timestamp_s";
constexpr char kWriterField[] = "writer";

std::chrono::milliseconds whole_ms(double seconds) {
  return std::chrono::milliseconds(static_cast<std::int64_t>(std::ceil(seconds * kMsPerS)));
}

// Empty host and port 0 mean the station broker (BusOptions).
std::string address_of(const BusOptions& options) {
  const std::string host = options.host.empty() ? std::string(constants::kBrokerHost) : options.host;
  return host + ":" + std::to_string(options.port == 0 ? constants::kBrokerTcpPort : options.port);
}

// Why today's interface does not take the message; empty when it does. A number outside its range is invalid too:
// check_message would clamp it, which is for receivers (IF-07), and a recorded line is never repaired.
std::string find_problem(const RecordingLine& line) {
  Json checked = line.message;
  CheckLog log;
  if (!check_message(line.topic, checked, log)) {
    return log.rejection;
  }
  return log.warnings.empty() ? std::string() : "out of range, " + log.warnings.front();
}

}  // namespace

Replayer::Replayer(EventLoop& loop, const BusOptions& options, const std::filesystem::path& file, double speed)
    : loop_(loop),
      file_(file),
      bus_(loop, std::string(kReplayProgram), options),
      speed_(speed),
      broker_address_(address_of(options)) {
  if (!is_replay_speed(speed)) {
    throw std::invalid_argument("speed must be 0.5, 1 or 2 (IF-07)");
  }
  reader_.emplace(file);
  read_next_line();
  if (next_line_) {
    first_recv_s_ = next_line_->t_recv_s;
  }
}

Replayer::~Replayer() { cancel_timer(); }

bool Replayer::has_lines() const { return next_line_.has_value(); }

void Replayer::read_next_line() {
  next_line_.reset();
  while (true) {
    try {
      next_line_ = reader_->next();
      if (!next_line_ || (is_replayable(next_line_->topic) && next_line_->message.is_object())) {
        return;
      }
    } catch (const std::runtime_error& error) {  // the reader goes on with the line after it
      count_invalid("", reader_->line_number(), error.what());
    }
  }
}

void Replayer::start(Finished on_finished) {
  on_finished_ = std::move(on_finished);
  if (!has_lines()) {
    finish();
    return;
  }
  bus_.subscribe(
      std::string(topics::kSysOnlineAll),
      [this](const ReceivedMessage& received) { online_[received.topic] = received.message.get<bool>(); },
      ReplayMessages::Accept);
  bus_.connect();  // sys/online/replay = true before the first replayed message
  connect_deadline_s_ = now_s() + static_cast<double>(kConnectTimeout.count());
  wait_for_connection();
}

void Replayer::wait_for_connection() {
  if (bus_.is_connected()) {
    timer_ = loop_.call_after(kReplayStartDelay, [this] { begin(); });
  } else if (now_s() > connect_deadline_s_) {
    failure_ = "no broker at " + broker_address_ + " answered in " + std::to_string(kConnectTimeout.count()) + " s";
    finish();
  } else {
    timer_ = loop_.call_after(kConnectPollPeriod, [this] { wait_for_connection(); });
  }
}

void Replayer::begin() {
  timer_.reset();
  has_begun_ = true;
  start_s_ = now_s();
  if (paused_at_s_) {  // paused before the first line: the paused time counts from the start of the replay
    paused_at_s_ = start_s_;
  }
  if (seek_) {
    read_past_lines();
  } else if (!paused_at_s_) {
    play_due_lines();
  }
}

void Replayer::pause() {
  if (paused_at_s_ || is_finished_) {
    return;
  }
  paused_at_s_ = now_s();
  if (has_begun_ && !seek_) {
    cancel_timer();
  }
}

void Replayer::resume() {
  if (!paused_at_s_ || is_finished_) {
    return;
  }
  const double paused_s = now_s() - *paused_at_s_;
  paused_at_s_.reset();
  if (has_begun_ && !seek_) {  // finish_seek() sets the clock and plays on
    paused_total_s_ += paused_s;
    play_due_lines();
  }
}

void Replayer::stop() { finish(); }

void Replayer::seek(double position_s, Sought on_sought) {
  const bool is_behind = !next_line_ || next_line_->t_recv_s >= first_recv_s_ + position_s;
  if (has_begun_ && is_behind) {
    static_cast<void>(RecordingReader(file_));  // throws before anything has changed
    reader_.emplace(file_);
    read_next_line();
  }
  seek_ = Seek{position_s, std::move(on_sought), {}};
  if (has_begun_) {  // otherwise begin() does it
    cancel_timer();
    timer_ = loop_.call_after(std::chrono::milliseconds{0}, [this] { read_past_lines(); });
  }
}

bool Replayer::is_seeking() const { return seek_.has_value(); }

void Replayer::read_past_lines() {
  timer_.reset();
  const double target_recv_s = first_recv_s_ + seek_->position_s;
  const auto is_reached = [this, target_recv_s](const RecordingLine& line) {
    return paused_at_s_ ? line.t_recv_s > target_recv_s + kPausedLookAheadS : line.t_recv_s >= target_recv_s;
  };
  for (std::size_t count = 0; count < kLinesPerSeekPart; ++count) {
    if (!next_line_ || is_reached(*next_line_)) {
      finish_seek();
      return;
    }
    keep_first_timestamp(*next_line_);
    const std::string topic = next_line_->topic;
    seek_->last_lines.insert_or_assign(topic, std::move(*next_line_));
    read_next_line();
  }
  timer_ = loop_.call_after(std::chrono::milliseconds{0}, [this] { read_past_lines(); });
}

void Replayer::finish_seek() {
  const Seek sought = std::move(*seek_);
  seek_.reset();
  const double reached_s = now_s();
  start_s_ = reached_s - sought.position_s / speed_;
  paused_total_s_ = 0.0;
  if (paused_at_s_) {
    paused_at_s_ = reached_s;
  }
  std::vector<const RecordingLine*> state_lines;
  for (const auto& [topic, line] : sought.last_lines) {
    if (find_topic(topic)->retained || line.t_recv_s >= first_recv_s_ + sought.position_s - kRecentS) {
      state_lines.push_back(&line);
    }
  }
  const auto is_earlier = [](const RecordingLine* left, const RecordingLine* right) {
    return left->line_number < right->line_number;
  };
  std::sort(state_lines.begin(), state_lines.end(), is_earlier);
  for (const RecordingLine* line : state_lines) {
    play(*line);
  }
  sought.on_sought(true);
  if (!paused_at_s_) {
    play_due_lines();
  }
}

double Replayer::played_s() const { return now_s() - start_s_ - paused_total_s_; }

void Replayer::play_due_lines() {
  timer_.reset();
  while (next_line_) {
    const double due_s = (next_line_->t_recv_s - first_recv_s_) / speed_;
    const double left_s = due_s - played_s();
    if (left_s > 0.0) {
      timer_ = loop_.call_after(whole_ms(left_s), [this] { play_due_lines(); });
      return;
    }
    play(*next_line_);
    read_next_line();
  }
  finish();
}

void Replayer::play(const RecordingLine& line) {
  const std::string problem = find_problem(line);
  if (!problem.empty()) {
    count_invalid(line.topic, line.line_number, line.topic + ": " + problem);
    return;
  }
  const double recorded_s = line.message.at(kTimestampField).get<double>();
  keep_first_timestamp(line);
  if (is_writer_online(line.topic)) {
    ++skipped_count_;
    return;
  }
  Json message = line.message;
  message[kWriterField] = std::string(kReplayProgram);
  message[kTimestampField] = start_s_ + (recorded_s - *first_timestamp_s_) / speed_ + paused_total_s_;
  bus_.publish_raw(line.topic, message, /*retain=*/false);
  ++sent_count_;
}

// From a valid line: an invalid first line may have no timestamp_s.
void Replayer::keep_first_timestamp(const RecordingLine& line) {
  if (!first_timestamp_s_ && find_problem(line).empty()) {
    first_timestamp_s_ = line.message.at(kTimestampField).get<double>() - (line.t_recv_s - first_recv_s_);
  }
}

bool Replayer::is_writer_online(std::string_view topic) const {
  const auto found = online_.find(topics::sys_online(find_topic(topic)->writer));
  return found != online_.end() && found->second;
}

void Replayer::count_invalid(const std::string& topic, std::size_t line_number, const std::string& reason) {
  if (!invalid_line_numbers_.insert(line_number).second) {
    return;
  }
  const auto is_same_topic = [&topic](const InvalidLine& invalid) { return invalid.topic == topic; };
  if (std::any_of(first_invalid_lines_.begin(), first_invalid_lines_.end(), is_same_topic)) {
    return;
  }
  first_invalid_lines_.push_back({topic, line_number, reason});
  std::cout << "invalid message not replayed: line " << line_number << ": " << reason << std::endl;
}

void Replayer::finish() {
  if (is_finished_) {
    return;
  }
  is_finished_ = true;
  cancel_timer();
  next_line_.reset();
  reader_.reset();
  bus_.close();  // sys/online/replay = false
  if (seek_) {
    const Seek unfinished = std::move(*seek_);
    seek_.reset();
    unfinished.on_sought(false);
  }
  if (on_finished_) {
    on_finished_();
  }
}

void Replayer::cancel_timer() {
  if (timer_) {
    loop_.cancel(*timer_);
    timer_.reset();
  }
}

bool Replayer::is_finished() const { return is_finished_; }
const std::optional<std::string>& Replayer::failure() const { return failure_; }
std::size_t Replayer::sent_count() const { return sent_count_; }
std::size_t Replayer::skipped_count() const { return skipped_count_; }
std::size_t Replayer::invalid_count() const { return invalid_line_numbers_.size(); }
const std::vector<InvalidLine>& Replayer::first_invalid_lines() const { return first_invalid_lines_; }

std::string Replayer::summary() const {
  std::string text = "replayed " + std::to_string(sent_count_) + " messages, skipped " +
                     std::to_string(skipped_count_) + " (real writer online)";
  if (invalid_line_numbers_.empty()) {
    return text;
  }
  std::string reasons;
  for (const InvalidLine& invalid : first_invalid_lines_) {
    reasons += (reasons.empty() ? "line " : "; line ") + std::to_string(invalid.line_number) + ": " + invalid.reason;
  }
  return text + ", " + std::to_string(invalid_line_numbers_.size()) + " invalid (" + reasons + ")";
}

}  // namespace ondos::control_station
