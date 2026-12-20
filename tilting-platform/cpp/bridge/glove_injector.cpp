#include "glove_injector.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <stdexcept>
#include <string>
#include <utility>

#include "ondos/clock.h"
#include "ondos/json.h"

namespace ondos::bridge {
namespace {

constexpr float kGravity_m_s2 = 9.81F;  // the glove lies still: only gravity on the accelerometer
constexpr std::uint8_t kIsCalibrated = 1;

[[noreturn]] void fail(const std::filesystem::path& file, const std::string& reason) {
  throw std::runtime_error("inject file " + file.u8string() + ": " + reason);
}

double read_number(const std::filesystem::path& file, const Json& object, const char* name) {
  if (!object.is_object() || !object.contains(name) || !object.at(name).is_number()) {
    fail(file, std::string("\"") + name + "\" must be a number");
  }
  return object.at(name).get<double>();
}

InjectStep read_step(const std::filesystem::path& file, const Json& json) {
  InjectStep step;
  step.hand_tilt_x_deg = read_number(file, json, "hand_tilt_x_deg");
  step.hand_tilt_y_deg = read_number(file, json, "hand_tilt_y_deg");
  step.hold_s = read_number(file, json, "hold_s");
  return step;
}

// The timers count whole milliseconds, so a time of less than half a millisecond is none.
std::chrono::milliseconds milliseconds_of(double seconds) {
  return std::chrono::milliseconds(std::llround(seconds * 1000.0));
}

serial::InjectGloveData inject_packet(std::uint16_t seq, const InjectStep& step) {
  serial::InjectGloveData packet{};
  packet.seq = seq;
  packet.hand_tilt_x_deg = static_cast<float>(step.hand_tilt_x_deg);
  packet.hand_tilt_y_deg = static_cast<float>(step.hand_tilt_y_deg);
  packet.az_m_s2 = kGravity_m_s2;
  packet.is_calibrated = kIsCalibrated;
  return packet;
}

}  // namespace

InjectProfile load_inject_profile(const std::filesystem::path& file) {
  std::ifstream input(file);
  if (!input) {
    fail(file, "cannot be read");
  }
  const Json json = Json::parse(input, nullptr, false);
  InjectProfile profile;
  profile.sample_rate_hz = read_number(file, json, "sample_rate_hz");
  if (!(profile.sample_rate_hz > 0.0)) {
    fail(file, "sample_rate_hz must be greater than 0");
  }
  const auto steps = json.find("steps");
  if (steps == json.end() || !steps->is_array() || steps->empty()) {
    fail(file, "steps must be a list with at least one step");
  }
  for (const Json& step : *steps) {
    profile.steps.push_back(read_step(file, step));
  }
  return profile;
}

GloveInjector::GloveInjector(EventLoop& loop, InjectProfile profile, IsGameReady is_game_ready, SendPacket send_packet)
    : loop_(loop),
      profile_(std::move(profile)),
      is_game_ready_(std::move(is_game_ready)),
      send_packet_(std::move(send_packet)),
      sample_period_(std::max(milliseconds_of(1.0 / profile_.sample_rate_hz), std::chrono::milliseconds(1))) {}

GloveInjector::~GloveInjector() { stop(); }

void GloveInjector::start() { wait_for_game(); }

void GloveInjector::stop() { cancel_timer(loop_, timer_); }

void GloveInjector::wait_for_game() {
  if (is_game_ready_()) {
    begin_step(0);
    return;
  }
  timer_ = loop_.call_after(kInjectWaitInterval, [this] { wait_for_game(); });
}

void GloveInjector::begin_step(std::size_t step_index) {
  timer_.reset();
  if (step_index >= profile_.steps.size()) {
    return;
  }
  step_index_ = step_index;
  step_end_s_ = now_s() + profile_.steps[step_index].hold_s;
  send_sample();
}

// A step sends at its start, then every sample period until its hold time is over, including once at its end.
void GloveInjector::send_sample() {
  send_packet_(inject_packet(next_seq_, profile_.steps[step_index_]));
  ++next_seq_;
  const std::chrono::milliseconds remaining = milliseconds_of(step_end_s_ - now_s());
  if (remaining <= std::chrono::milliseconds::zero()) {
    begin_step(step_index_ + 1);
    return;
  }
  timer_ = loop_.call_after(std::min(sample_period_, remaining), [this] { send_sample(); });
}

}  // namespace ondos::bridge
