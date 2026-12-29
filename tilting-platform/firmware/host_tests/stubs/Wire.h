#pragma once

// An I2C bus with one MPU6050, for the host tests of IMUHandler.
#include <cstddef>
#include <cstdint>

class StubWire {
 public:
  // The cable comes loose: no answer, and the sensor forgets its settings.
  void disconnect() {
    is_connected_ = false;
    is_asleep_ = true;
  }
  void connect() { is_connected_ = true; }
  // The angle of the raw accelerometer, in units of 1/16384 g.
  void setAccel(int16_t x, int16_t y, int16_t z) {
    accel_[0] = x;
    accel_[1] = y;
    accel_[2] = z;
  }
  int getStartCount() const { return start_count_; }

  void begin(int, int) { ++start_count_; }
  void end() {}
  void setClock(uint32_t) {}
  void setTimeOut(uint16_t) {}

  void beginTransmission(uint8_t) { sent_ = 0; }
  void write(uint8_t value) {
    if (sent_ < 2) bytes_[sent_] = value;
    ++sent_;
  }
  uint8_t endTransmission(bool) {
    if (!is_connected_) return 2;  // address not acknowledged
    if (sent_ == 2 && bytes_[0] == REG_PWR_MGMT_1) is_asleep_ = (bytes_[1] & SLEEP_BIT) != 0;
    return 0;
  }
  uint8_t requestFrom(uint8_t, uint8_t len, uint8_t) {
    next_ = 0;
    return is_connected_ ? len : 0;
  }
  int read() {
    const size_t i = next_++;
    if (is_asleep_ || i >= 6) return 0;  // asleep: every value is 0; the gyro stands still
    const uint16_t raw = static_cast<uint16_t>(accel_[i / 2]);
    return i % 2 == 0 ? raw >> 8 : raw & 0xFF;
  }

 private:
  static constexpr uint8_t REG_PWR_MGMT_1 = 0x6B;
  static constexpr uint8_t SLEEP_BIT = 0x40;

  bool is_connected_ = true;
  bool is_asleep_ = true;  // the MPU6050 sleeps after power-on
  int16_t accel_[3] = {0, 0, 16384};
  uint8_t bytes_[2] = {};
  int sent_ = 0;
  size_t next_ = 0;
  int start_count_ = 0;
};

inline StubWire Wire;
