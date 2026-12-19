// Comparison test (CONTRIBUTING, C++ port): replays the scenarios of python_pretend_esp32_golden.json
// on C++ PretendPlatform and verifies every state field, counter, and glove packet matches Python.
#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <fstream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include "ondos/json.h"
#include "pretend_platform.h"

namespace ondos::pretend {
namespace {

constexpr std::size_t kGoldenScenarioCount = 6;

// Copy packed packet fields by value before passing to EXPECT_* (which binds const T&).
template <typename T>
T val(T value) {
  return value;
}

Json load_golden() {
  std::ifstream file(ONDOS_PRETEND_ESP32_GOLDEN_FILE);
  if (!file) {
    throw std::runtime_error(std::string("cannot open ") + ONDOS_PRETEND_ESP32_GOLDEN_FILE);
  }
  return Json::parse(file);
}

std::vector<std::uint8_t> bytes_from_hex(const std::string& hex) {
  std::vector<std::uint8_t> bytes;
  bytes.reserve(hex.size() / 2);
  for (std::size_t i = 0; i + 1 < hex.size(); i += 2) {
    bytes.push_back(static_cast<std::uint8_t>(std::stoi(hex.substr(i, 2), nullptr, 16)));
  }
  return bytes;
}

std::uint8_t source_code_of(const std::string& name) {
  if (name == "none") return static_cast<std::uint8_t>(ondos::PlatformSource::None);
  if (name == "glove") return static_cast<std::uint8_t>(ondos::PlatformSource::Glove);
  if (name == "ai") return static_cast<std::uint8_t>(ondos::PlatformSource::Ai);
  if (name == "simple") return static_cast<std::uint8_t>(ondos::PlatformSource::Simple);
  throw std::invalid_argument("unknown source: " + name);
}

std::uint8_t mode_code_of(const std::string& name) {
  if (name == "glove") return static_cast<std::uint8_t>(ondos::Mode::Glove);
  if (name == "ai") return static_cast<std::uint8_t>(ondos::Mode::Ai);
  if (name == "simple") return static_cast<std::uint8_t>(ondos::Mode::Simple);
  throw std::invalid_argument("unknown mode: " + name);
}

std::uint8_t fault_code_of(const std::string& name) {
  if (name == "none") return static_cast<std::uint8_t>(ondos::Fault::None);
  throw std::invalid_argument("unexpected fault: " + name);
}

TEST(PretendEsp32Comparison, MatchesPythonGoldenAcrossAllScenarios) {
  const Json golden = load_golden();
  const Json& scenarios = golden.at("scenarios");
  ASSERT_EQ(scenarios.size(), kGoldenScenarioCount);

  for (const Json& scenario : scenarios) {
    const std::string scenario_name = scenario.at("name").get<std::string>();
    SCOPED_TRACE(scenario_name);
    const bool is_glove = scenario.at("is_glove_connected").get<bool>();
    PretendPlatform platform(is_glove);
    std::uint16_t seq = 0;

    std::size_t step_index = 0;
    for (const Json& step : scenario.at("steps")) {
      SCOPED_TRACE("step " + std::to_string(step_index++));
      const Json& input = step.at("in");
      const Json& expected = step.at("out");
      const std::string op = input.at("op").get<std::string>();
      const double now_s = input.at("now_s").get<double>();

      if (op == "payload") {
        platform.on_payload(bytes_from_hex(input.at("hex").get<std::string>()), now_s);
      } else if (op == "step") {
        platform.step(now_s);
        const serial::PlatformState got_state = platform.platform_state(now_s);
        const Json& exp_state = expected.at("platform_state");

        EXPECT_FLOAT_EQ(val(got_state.tilt_x_deg), exp_state.at("tilt_x_deg").get<float>());
        EXPECT_FLOAT_EQ(val(got_state.tilt_y_deg), exp_state.at("tilt_y_deg").get<float>());
        EXPECT_FLOAT_EQ(val(got_state.applied_tilt_x_deg), exp_state.at("applied_tilt_x_deg").get<float>());
        EXPECT_FLOAT_EQ(val(got_state.applied_tilt_y_deg), exp_state.at("applied_tilt_y_deg").get<float>());
        EXPECT_EQ(val(got_state.source), source_code_of(exp_state.at("source").get<std::string>()));
        EXPECT_EQ(val(got_state.mode), mode_code_of(exp_state.at("mode").get<std::string>()));
        EXPECT_EQ(val(got_state.mode_button_presses), exp_state.at("mode_button_presses").get<std::uint32_t>());
        EXPECT_EQ(val(got_state.is_e_stop) != 0, exp_state.at("is_e_stop").get<bool>());
        EXPECT_EQ(val(got_state.is_laptop_connected) != 0, exp_state.at("is_laptop_connected").get<bool>());
        EXPECT_EQ(val(got_state.is_glove_connected) != 0, exp_state.at("is_glove_connected").get<bool>());
        EXPECT_EQ(val(got_state.fault), fault_code_of(exp_state.at("fault").get<std::string>()));

        if (is_glove) {
          const serial::GloveDataFwd got_glove = platform.glove_data(seq, now_s);
          ++seq;
          const Json& exp_glove = expected.at("glove_data");
          EXPECT_EQ(val(got_glove.seq), exp_glove.at("seq").get<std::uint16_t>());
          EXPECT_FLOAT_EQ(val(got_glove.hand_tilt_x_deg), exp_glove.at("hand_tilt_x_deg").get<float>());
          EXPECT_FLOAT_EQ(val(got_glove.hand_tilt_y_deg), exp_glove.at("hand_tilt_y_deg").get<float>());
          EXPECT_FLOAT_EQ(val(got_glove.ax_m_s2), exp_glove.at("ax_m_s2").get<float>());
          EXPECT_FLOAT_EQ(val(got_glove.ay_m_s2), exp_glove.at("ay_m_s2").get<float>());
          EXPECT_FLOAT_EQ(val(got_glove.az_m_s2), exp_glove.at("az_m_s2").get<float>());
          EXPECT_FLOAT_EQ(val(got_glove.gx_deg_s), exp_glove.at("gx_deg_s").get<float>());
          EXPECT_FLOAT_EQ(val(got_glove.gy_deg_s), exp_glove.at("gy_deg_s").get<float>());
          EXPECT_FLOAT_EQ(val(got_glove.gz_deg_s), exp_glove.at("gz_deg_s").get<float>());
          EXPECT_EQ(val(got_glove.is_calibrated) != 0, exp_glove.at("is_calibrated").get<bool>());
          EXPECT_EQ(val(got_glove.rssi_dbm), exp_glove.at("rssi_dbm").get<std::int8_t>());

          const serial::GloveStatusFwd got_status = PretendPlatform::glove_status();
          const Json& exp_status = expected.at("glove_status");
          EXPECT_EQ(val(got_status.battery_pct), exp_status.at("battery_pct").get<std::uint8_t>());
          EXPECT_EQ(val(got_status.firmware_version), exp_status.at("firmware_version").get<std::uint16_t>());
        }
      } else {
        FAIL() << "unknown op: " << op;
      }

      EXPECT_EQ(platform.rejected_targets(), expected.at("rejected_targets").get<std::size_t>());
      const auto exp_received = expected.at("received").get<std::map<std::string, std::size_t>>();
      EXPECT_EQ(platform.received(), exp_received);
    }
  }
}

}  // namespace
}  // namespace ondos::pretend
