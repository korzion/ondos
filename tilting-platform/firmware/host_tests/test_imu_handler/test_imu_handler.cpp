// Host tests of IMUHandler with a loose sensor cable (stubs/Wire.h).
//   pio test -e native
#include <Arduino.h>
#include <Wire.h>
#include <unity.h>

#include "../../src/IMUHandler.h"

using ondos::IMUHandler;

namespace {

constexpr uint32_t READ_PERIOD_MS = 20;       // as in main.cpp
constexpr uint32_t RECOVERY_LIMIT_MS = 1200;  // one restart per second, then a few reads
constexpr int16_t TILTED_ACCEL_Z = 16344;     // cos(4 deg) * 16384
constexpr int16_t TILTED_ACCEL_X = 1143;      // sin(4 deg) * 16384

void readFor(IMUHandler& imu, uint32_t duration_ms) {
  for (uint32_t t = 0; t < duration_ms; t += READ_PERIOD_MS) {
    stub_now_ms += READ_PERIOD_MS;
    imu.readIMU();
  }
}

}  // namespace

void setUp() {
  Wire = StubWire{};
  stub_now_ms = 1000;
}

void tearDown() {}

void test_loose_cable_is_a_fault_and_ends_without_a_board_reset() {
  IMUHandler imu;
  TEST_ASSERT_TRUE(imu.begin());
  readFor(imu, 200);
  TEST_ASSERT_FALSE(imu.hasFault());

  Wire.disconnect();
  readFor(imu, 3000);
  TEST_ASSERT_TRUE(imu.hasFault());

  Wire.connect();
  readFor(imu, RECOVERY_LIMIT_MS);
  TEST_ASSERT_FALSE(imu.hasFault());
}

void test_sensor_that_only_lost_its_power_is_started_again() {
  IMUHandler imu;
  TEST_ASSERT_TRUE(imu.begin());
  readFor(imu, 200);

  // Shorter than one read period: no read fails, but the sensor sleeps now.
  Wire.disconnect();
  Wire.connect();
  readFor(imu, READ_PERIOD_MS);
  TEST_ASSERT_TRUE(imu.hasFault());

  readFor(imu, RECOVERY_LIMIT_MS);
  TEST_ASSERT_FALSE(imu.hasFault());
}

void test_sensor_missing_at_start_is_found_later() {
  Wire.disconnect();
  IMUHandler imu;
  TEST_ASSERT_FALSE(imu.begin());
  readFor(imu, 3000);
  TEST_ASSERT_TRUE(imu.hasFault());

  Wire.connect();
  readFor(imu, RECOVERY_LIMIT_MS);
  TEST_ASSERT_FALSE(imu.hasFault());
}

void test_level_calibration_is_kept_after_a_restart() {
  Wire.setAccel(TILTED_ACCEL_X, 0, TILTED_ACCEL_Z);  // the sensor sits 4 deg off on a level plate
  IMUHandler imu;
  TEST_ASSERT_TRUE(imu.begin());
  readFor(imu, 200);
  TEST_ASSERT_TRUE(imu.calibrate(10));

  Wire.disconnect();
  readFor(imu, 500);
  Wire.connect();
  readFor(imu, RECOVERY_LIMIT_MS);

  TEST_ASSERT_FALSE(imu.hasFault());
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 0.0f, imu.getTilt().tilt_x_deg);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 0.0f, imu.getTilt().tilt_y_deg);
}

void test_missing_sensor_is_tried_about_once_per_second() {
  IMUHandler imu;
  TEST_ASSERT_TRUE(imu.begin());
  const int starts_before = Wire.getStartCount();
  Wire.disconnect();
  readFor(imu, 5000);
  TEST_ASSERT_INT_WITHIN(1, 5, Wire.getStartCount() - starts_before);
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_loose_cable_is_a_fault_and_ends_without_a_board_reset);
  RUN_TEST(test_sensor_that_only_lost_its_power_is_started_again);
  RUN_TEST(test_sensor_missing_at_start_is_found_later);
  RUN_TEST(test_level_calibration_is_kept_after_a_restart);
  RUN_TEST(test_missing_sensor_is_tried_about_once_per_second);
  return UNITY_END();
}
