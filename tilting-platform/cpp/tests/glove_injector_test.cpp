// The glove injector of test A-T2: the file, and the stream of InjectGloveData.
#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "bridge_fixture.h"
#include "glove_injector.h"
#include "ondos/fakes/fakes.h"

namespace ondos::bridge {
namespace {

using std::chrono::milliseconds;

// 0.09 s at 50 Hz: a sample every 20 ms, and one at the end of the step, 6 in all.
constexpr const char* kOneStepFile =
    R"({"sample_rate_hz": 50, "steps": [{"hand_tilt_x_deg": 10.0, "hand_tilt_y_deg": -5.0, "hold_s": 0.09}]})";
constexpr std::size_t kSamplesOfOneStep = 6;

class GloveInjectorTest : public PlatformBridgeTest {
 protected:
  std::filesystem::path write_file(const std::string& text) {
    const std::filesystem::path file = folder_.path() / "glove_data.json";
    std::ofstream(file) << text;
    return file;
  }

  std::vector<serial::InjectGloveData> injected() {
    std::vector<serial::InjectGloveData> packets;
    for (const Bytes& payload : payloads_of(ports_.latest().written)) {
      if (const auto packet = read_packet<serial::InjectGloveData>(payload)) {
        packets.push_back(*packet);
      }
    }
    return packets;
  }

  void start_bridge_injecting(const std::string& file_text) {
    PlatformBridgeConfig config = make_config();
    config.inject_file = write_file(file_text);
    make_bridge(std::move(config));
    bridge_->start();
    run_queued();
  }
};

// ---- the file

TEST_F(GloveInjectorTest, TheFixtureOfATwoIsValid) {
  // The default config is <platform>/cpp/config/bridge_config.json. Its folder may not exist: no ".." through it.
  const auto config_file = std::filesystem::u8path(ONDOS_BRIDGE_DEFAULT_CONFIG);
  const auto platform_folder = config_file.parent_path().parent_path().parent_path();
  const InjectProfile profile = load_inject_profile(platform_folder / "fixtures" / "A-T2" / "glove_data.json");
  EXPECT_EQ(profile.sample_rate_hz, 50.0);
  ASSERT_EQ(profile.steps.size(), 9U);
  EXPECT_EQ(profile.steps[2].hand_tilt_x_deg, 10.0);
  EXPECT_EQ(profile.steps[7].hand_tilt_y_deg, -25.0);
  EXPECT_EQ(profile.steps[0].hold_s, 1.2);
}

TEST_F(GloveInjectorTest, AFileThatIsNotValidThrowsARuntimeError) {
  const std::vector<std::string> bad_files = {
      "not json",
      "[]",
      R"({"steps": [{"hand_tilt_x_deg": 0, "hand_tilt_y_deg": 0, "hold_s": 0.1}]})",
      R"({"sample_rate_hz": 0, "steps": [{"hand_tilt_x_deg": 0, "hand_tilt_y_deg": 0, "hold_s": 0.1}]})",
      R"({"sample_rate_hz": -5, "steps": [{"hand_tilt_x_deg": 0, "hand_tilt_y_deg": 0, "hold_s": 0.1}]})",
      R"({"sample_rate_hz": "fast", "steps": [{"hand_tilt_x_deg": 0, "hand_tilt_y_deg": 0, "hold_s": 0.1}]})",
      R"({"sample_rate_hz": 50, "steps": []})",
      R"({"sample_rate_hz": 50})",
      R"({"sample_rate_hz": 50, "steps": {}})",
      R"({"sample_rate_hz": 50, "steps": [{"hand_tilt_x_deg": 0, "hand_tilt_y_deg": 0}]})",
      R"({"sample_rate_hz": 50, "steps": [{"hand_tilt_y_deg": 0, "hold_s": 0.1}]})",
      R"({"sample_rate_hz": 50, "steps": [5]})"};
  for (const std::string& text : bad_files) {
    EXPECT_THROW(load_inject_profile(write_file(text)), std::runtime_error) << text;
  }
  EXPECT_THROW(load_inject_profile(folder_.path() / "missing.json"), std::runtime_error);
}

TEST_F(GloveInjectorTest, ABadFileStopsTheBridgeBeforeThePortIsOpened) {
  PlatformBridgeConfig config = make_config();
  config.inject_file = write_file(R"({"sample_rate_hz": 0, "steps": []})");
  EXPECT_THROW(make_bridge(std::move(config)), std::runtime_error);
  EXPECT_EQ(ports_.open_attempt_count(), 0U);
}

// ---- the stream

TEST_F(GloveInjectorTest, WaitsForTheGameBeforeItSendsAnything) {
  bool is_game_ready = false;
  std::vector<serial::InjectGloveData> sent;
  GloveInjector injector(loop_, load_inject_profile(write_file(kOneStepFile)), [&] { return is_game_ready; },
                         [&](const serial::InjectGloveData& packet) { sent.push_back(packet); });
  injector.start();
  run_for(milliseconds(500));
  EXPECT_TRUE(sent.empty());

  is_game_ready = true;
  run_for(milliseconds(400));
  EXPECT_EQ(sent.size(), kSamplesOfOneStep);
}

TEST_F(GloveInjectorTest, SendsTheStepAtTheSampleRateWithSeqFromZero) {
  std::vector<serial::InjectGloveData> sent;
  GloveInjector injector(loop_, load_inject_profile(write_file(kOneStepFile)), [] { return true; },
                         [&](const serial::InjectGloveData& packet) { sent.push_back(packet); });
  injector.start();
  run_for(milliseconds(500));
  ASSERT_EQ(sent.size(), kSamplesOfOneStep);
  for (std::size_t i = 0; i < sent.size(); ++i) {
    EXPECT_EQ(value_of(sent[i].seq), i);
    EXPECT_EQ(value_of(sent[i].hand_tilt_x_deg), 10.0F);
    EXPECT_EQ(value_of(sent[i].hand_tilt_y_deg), -5.0F);
    EXPECT_EQ(value_of(sent[i].ax_m_s2), 0.0F);
    EXPECT_EQ(value_of(sent[i].az_m_s2), 9.81F);
    EXPECT_EQ(value_of(sent[i].gz_deg_s), 0.0F);
    EXPECT_EQ(value_of(sent[i].is_calibrated), 1);
  }
}

TEST_F(GloveInjectorTest, PlaysEveryStepOnceAndThenStops) {
  const std::string two_steps =
      R"({"sample_rate_hz": 50, "steps": [{"hand_tilt_x_deg": 1.0, "hand_tilt_y_deg": 2.0, "hold_s": 0.09},
                                          {"hand_tilt_x_deg": -3.0, "hand_tilt_y_deg": 4.0, "hold_s": 0.09}]})";
  std::vector<serial::InjectGloveData> sent;
  GloveInjector injector(loop_, load_inject_profile(write_file(two_steps)), [] { return true; },
                         [&](const serial::InjectGloveData& packet) { sent.push_back(packet); });
  injector.start();
  run_for(milliseconds(5000));
  ASSERT_EQ(sent.size(), 2 * kSamplesOfOneStep);
  EXPECT_EQ(value_of(sent[kSamplesOfOneStep - 1].hand_tilt_x_deg), 1.0F);
  EXPECT_EQ(value_of(sent[kSamplesOfOneStep].hand_tilt_x_deg), -3.0F);  // the next step starts at once
  EXPECT_EQ(value_of(sent[kSamplesOfOneStep].hand_tilt_y_deg), 4.0F);
  EXPECT_EQ(value_of(sent.back().seq), 2 * kSamplesOfOneStep - 1);  // seq goes on over the steps
}

TEST_F(GloveInjectorTest, StopEndsTheStream) {
  std::vector<serial::InjectGloveData> sent;
  GloveInjector injector(loop_, load_inject_profile(write_file(kOneStepFile)), [] { return true; },
                         [&](const serial::InjectGloveData& packet) { sent.push_back(packet); });
  injector.start();
  run_for(milliseconds(30));
  injector.stop();
  const std::size_t sent_before = sent.size();
  run_for(milliseconds(500));
  EXPECT_EQ(sent.size(), sent_before);
}

// ---- in the bridge

TEST_F(GloveInjectorTest, TheBridgeInjectsOnlyWhenPlayingInGloveMode) {
  start_bridge_injecting(kOneStepFile);
  send_game_state(msg::State::kSetup, msg::Mode::kGlove);
  run_for(milliseconds(100));
  send_game_state(msg::State::kPlaying, msg::Mode::kAi);
  run_for(milliseconds(100));
  EXPECT_TRUE(injected().empty());

  send_game_state(msg::State::kPlaying, msg::Mode::kGlove);
  run_for(milliseconds(200));
  EXPECT_EQ(injected().size(), kSamplesOfOneStep);
}

TEST_F(GloveInjectorTest, OnceStartedTheBridgeInjectsToTheEndEvenWhenTheGameStateAges) {
  const std::string long_step =
      R"({"sample_rate_hz": 50, "steps": [{"hand_tilt_x_deg": 1.0, "hand_tilt_y_deg": 2.0, "hold_s": 0.49}]})";
  start_bridge_injecting(long_step);
  send_game_state(msg::State::kPlaying, msg::Mode::kGlove);
  run_for(milliseconds(600));  // the game state is older than 300 ms from the middle of the step
  EXPECT_EQ(injected().size(), 26U);
}

TEST_F(GloveInjectorTest, StoppingTheBridgeEndsTheInjection) {
  start_bridge_injecting(kOneStepFile);
  send_game_state(msg::State::kPlaying, msg::Mode::kGlove);
  run_for(milliseconds(30));
  bridge_->stop();
  const std::size_t sent_before = injected().size();
  run_for(milliseconds(500));
  EXPECT_EQ(injected().size(), sent_before);
}

}  // namespace
}  // namespace ondos::bridge
