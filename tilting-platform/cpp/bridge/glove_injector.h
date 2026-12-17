// Test A-T2 only (--inject glove_data.json): plays a recorded glove movement into the ESP32 as InjectGloveData, so the
// test needs no glove. It waits for a game that is playing in glove mode, then plays every step once.
#pragma once

#include <chrono>
#include <filesystem>
#include <functional>
#include <vector>

#include "ondos/event_loop.h"
#include "ondos_packets.h"
#include "timers.h"

namespace ondos::bridge {

inline constexpr std::chrono::milliseconds kInjectWaitInterval{20};  // how often the injector looks for a playing game

struct InjectStep {
  double hand_tilt_x_deg = 0.0;
  double hand_tilt_y_deg = 0.0;
  double hold_s = 0.0;  // how long this hand tilt is sent
};

struct InjectProfile {
  double sample_rate_hz = 0.0;
  std::vector<InjectStep> steps;
};

// Reads the glove_data.json of A-T2. Throws std::runtime_error if the file is missing or is not valid.
InjectProfile load_inject_profile(const std::filesystem::path& file);

class GloveInjector {
 public:
  using IsGameReady = std::function<bool()>;
  using SendPacket = std::function<void(const serial::InjectGloveData&)>;

  GloveInjector(EventLoop& loop, InjectProfile profile, IsGameReady is_game_ready, SendPacket send_packet);
  ~GloveInjector();
  GloveInjector(const GloveInjector&) = delete;
  GloveInjector& operator=(const GloveInjector&) = delete;

  // Starts waiting for the game. Once the injection has begun it runs to the end of the steps, then stops.
  void start();

  // Cancels the timer; nothing more is sent.
  void stop();

 private:
  void wait_for_game();
  void begin_step(std::size_t step_index);
  void send_sample();

  EventLoop& loop_;
  const InjectProfile profile_;
  const IsGameReady is_game_ready_;
  const SendPacket send_packet_;
  const std::chrono::milliseconds sample_period_;
  OptionalTimer timer_;
  std::size_t step_index_ = 0;
  double step_end_s_ = 0.0;
  std::uint16_t next_seq_ = 0;
};

}  // namespace ondos::bridge
