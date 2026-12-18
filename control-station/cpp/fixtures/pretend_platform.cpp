#include "fixtures/pretend_platform.h"

#include <chrono>
#include <cmath>
#include <stdexcept>
#include <string>
#include <utility>

#include "ondos/generated/topics.h"

namespace ondos::control_station {
namespace {

constexpr double kMsPerSecond = 1000.0;
constexpr const char* kIsEStopField = "is_e_stop";
constexpr const char* kWriterField = "writer";

// The loop's timers count whole milliseconds, so the period is rounded to them: 50 Hz gives 20 ms exactly, and a
// rate that does not divide 1000 runs at the nearest one. A rate with no positive period is a bug in the caller.
std::chrono::milliseconds period_from_rate(double rate_hz) {
  // The negated comparison also rejects NaN.
  const double period_ms = !(rate_hz > 0.0) ? 0.0 : std::round(kMsPerSecond / rate_hz);
  if (period_ms < 1.0) {
    throw std::invalid_argument("PretendPlatform needs a rate that gives a period of at least 1 ms, got " +
                                std::to_string(rate_hz) + " Hz");
  }
  return std::chrono::milliseconds(static_cast<long long>(period_ms));
}

}  // namespace

PretendPlatform::PretendPlatform(EventLoop& loop, BusOptions options, Json state_fields, double rate_hz)
    : loop_(loop),
      period_ms_(period_from_rate(rate_hz)),
      bus_(loop, std::string(msg::to_string(msg::Writer::kBridge)), std::move(options)),
      state_fields_(std::move(state_fields)) {
  state_fields_[kIsEStopField] = false;
}

PretendPlatform::~PretendPlatform() { stop(); }

void PretendPlatform::start() {
  if (timer_) {
    return;
  }
  bus_.connect();
  timer_ = loop_.call_every(period_ms_, [this] { publish_state(); });
}

void PretendPlatform::confirm(msg::Writer writer) {
  if (writer == msg::Writer::kReplay) {
    is_replaying_e_stop_ = true;
  } else {
    state_fields_[kIsEStopField] = true;
  }
}

void PretendPlatform::release() {
  state_fields_[kIsEStopField] = false;
  is_replaying_e_stop_ = false;
}

void PretendPlatform::stop() {
  if (!timer_) {
    return;
  }
  loop_.cancel(*timer_);
  timer_.reset();
  bus_.close();
}

void PretendPlatform::publish_state() {
  // Python's connect() waits for the broker before the first message. Here connecting runs in the loop, so a tick
  // before the broker answers sends nothing: seq stays at 0 for the first message that goes out, and nothing is late.
  if (!bus_.is_connected()) {
    return;
  }
  const Json live = bus_.publish(topics::kPlatformState, state_fields_);
  if (!is_replaying_e_stop_) {
    return;
  }
  // The replayed copy reuses the live message's seq and timestamp: the app reads only writer and is_e_stop. The real
  // replay tool would not play platform/state while the bridge is online (IF-09); the test sends both to check that
  // only the live one counts.
  Json replayed = live;
  replayed[kIsEStopField] = true;
  replayed[kWriterField] = std::string(msg::to_string(msg::Writer::kReplay));
  bus_.publish_raw(topics::kPlatformState, replayed);
}

}  // namespace ondos::control_station
