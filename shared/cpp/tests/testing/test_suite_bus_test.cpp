// The bus helpers of TestContext (#259) against a Mosquitto broker of the test's own (runtime/test_broker.h):
// play_fixture publishes a fixture as the playback tool's fixture mode does, observe collects what arrives,
// require_broker fails clearly without a broker.
#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "ondos/test_suite.h"
#include "run_capture.h"
#include "test_broker.h"

namespace ondos {
namespace {

namespace fs = std::filesystem;
using std::chrono::milliseconds;

class TestSuiteBus : public ::testing::Test {
 protected:
  void SetUp() override {
    if (!testing::TestBroker::is_available()) {
      GTEST_SKIP() << "no mosquitto program";
    }
    broker_.start();
    folder_ = fs::temp_directory_path() /
              (std::string("ondos-test-suite-bus-") + ::testing::UnitTest::GetInstance()->current_test_info()->name());
    fs::remove_all(folder_);
    fs::create_directories(folder_);
  }

  void TearDown() override {
    std::error_code ignored;
    fs::remove_all(folder_, ignored);
  }

  void write(const std::string& name, const std::string& text) const {
    std::ofstream(folder_ / name, std::ios::binary) << text;
  }

  TestContext context() { return TestContext("X-T1", folder_, "127.0.0.1", broker_.port()); }

  testing::TestBroker broker_;
  fs::path folder_;
};

const char* const kBall =
    R"("x_mm":-18,"y_mm":20,"vx_mm_s":1,"vy_mm_s":0,"is_visible":true,"is_predicted":false,"is_on_exit":false,)"
    R"("frame_age_ms":20,"meas_x_mm":-18,"meas_y_mm":20)";

TEST_F(TestSuiteBus, PlayFixtureFillsInTheEnvelopeAndObserveCollectsIt) {
  write("in.jsonl", std::string(R"({"t_s":0.1,"topic":"vision/ball","msg":{)") + kBall + "}}\n" +
                        R"({"t_s":0.0,"topic":"vision/ball","msg":{)" + kBall + R"(,"seq":41}})" + "\n" +
                        R"({"t_s":0.2,"topic":"sys/online/vision","msg":false})" + "\n");
  TestContext t = context();
  const auto received =
      t.observe({"vision/ball", "sys/online/vision"}, milliseconds(1500), [&t] { t.play_fixture("in.jsonl"); });

  std::vector<Json> balls;
  std::vector<Json> online;
  for (const auto& m : received) {
    (m.topic == "vision/ball" ? balls : online).push_back(m.message);
  }
  ASSERT_EQ(balls.size(), 2U);
  // Sorted by t_s; the line's own seq wins over the filled-in one, the next line counts on from the bus's own seq.
  EXPECT_EQ(balls[0].at("seq"), 41);
  EXPECT_EQ(balls[1].at("seq"), 1);
  for (const auto& ball : balls) {
    EXPECT_EQ(ball.at("writer"), "vision");
    EXPECT_EQ(ball.at("version"), 1);
    EXPECT_TRUE(ball.at("timestamp_s").is_number());
    EXPECT_EQ(ball.at("x_mm"), -18);
  }
  // The fixture publisher's own connection says true; the fixture line then says false.
  ASSERT_FALSE(online.empty());
  EXPECT_EQ(online.back(), false);
}

TEST_F(TestSuiteBus, ObserveCountsTheDurationFromTheStart) {
  TestContext t = context();
  const auto begin = std::chrono::steady_clock::now();
  (void)t.observe({"vision/ball"}, milliseconds(300), [] {});
  const auto took = std::chrono::steady_clock::now() - begin;
  EXPECT_GE(took, milliseconds(300 + 200));  // 200 ms after subscribing, as runner.py
  EXPECT_LT(took, milliseconds(3000));
}

TEST_F(TestSuiteBus, PlayFixtureOfABadFileFailsTheTest) {
  write("in.jsonl", R"({"t_s":0.0,"topic":"no/such/topic","msg":{}})" "\n");
  TestSuite suite(folder_);
  suite.add("X-T1", "Bad fixture", "X-R1", [](TestContext& t) { t.play_fixture("in.jsonl"); });
  const auto result = test_support::run_main(
      suite, {"X-T1", "--input", folder_.u8string(), "--port", std::to_string(broker_.port())});
  EXPECT_EQ(result.exit_code, kExitFail);
  EXPECT_NE(result.out.find("in.jsonl:1"), std::string::npos) << result.out;
}

TEST(TestSuiteNoBroker, RequireBrokerFailsWithTheStartCommand) {
  testing::TestBroker stopped;  // its port: nobody listens there
  TestSuite suite(fs::temp_directory_path());
  suite.add("X-T1", "Needs the bus", "X-R1", [](TestContext& t) {
    t.require_broker();
    t.check("not reached", true);
  });
  const auto result = test_support::run_main(suite, {"X-T1", "--port", std::to_string(stopped.port())});
  EXPECT_EQ(result.exit_code, kExitFail);
  EXPECT_NE(result.err.find("no MQTT broker at 127.0.0.1:" + std::to_string(stopped.port()) +
                            ". Start one with:\n  mosquitto -c shared/bus/mosquitto.conf"),
            std::string::npos)
      << result.err;
  EXPECT_EQ(result.out.find("not reached"), std::string::npos);
}

}  // namespace
}  // namespace ondos
