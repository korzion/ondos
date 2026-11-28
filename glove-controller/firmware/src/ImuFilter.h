#pragma once
#include <Arduino.h>
#include <Wire.h>

namespace ondos {

struct GloveImuSample {
  float hand_tilt_x_deg = 0.0f;
  float hand_tilt_y_deg = 0.0f;
  float ax_m_s2 = 0.0f;
  float ay_m_s2 = 0.0f;
  float az_m_s2 = 0.0f;
  float gx_deg_s = 0.0f;
  float gy_deg_s = 0.0f;
  float gz_deg_s = 0.0f;
  bool is_calibrated = false;
};

class ImuFilter {
 public:
  static constexpr int DEFAULT_SDA_PIN = 4;
  static constexpr int DEFAULT_SCL_PIN = 5;
  static constexpr uint8_t DEFAULT_I2C_ADDR = 0x68;

  // Initializes I2C, verifies WHO_AM_I (0x68 or 0x70), and configures DLPF + +/-2g / +/-250 deg/s.
  bool begin(int sda_pin = DEFAULT_SDA_PIN, int scl_pin = DEFAULT_SCL_PIN,
             uint8_t addr = DEFAULT_I2C_ADDR);

  // Reads raw accel + gyro and updates the complementary-filtered hand tilt.
  bool update();

  // Captures flat resting angles and gyro zero-rate bias (call while hand is flat and still).
  bool calibrate(uint16_t samples = DEFAULT_CALIBRATE_SAMPLES);

  GloveImuSample getSample() const { return sample_; }
  bool isCalibrated() const { return sample_.is_calibrated; }
  bool hasFault() const { return fault_; }

 private:
  bool writeRegister(uint8_t reg, uint8_t value);
  bool readRegisters(uint8_t start_reg, uint8_t* buf, uint8_t len);

  uint8_t addr_ = DEFAULT_I2C_ADDR;
  bool initialized_ = false;
  bool has_valid_read_ = false;
  bool fault_ = true;
  uint8_t consecutive_errors_ = 0;
  uint32_t last_read_us_ = 0;

  GloveImuSample sample_{};
  float offset_x_deg_ = 0.0f;
  float offset_y_deg_ = 0.0f;
  float gyro_bias_x_deg_s_ = 0.0f;
  float gyro_bias_y_deg_s_ = 0.0f;
  float gyro_bias_z_deg_s_ = 0.0f;

  // Flip to -1.0f if the IMU is mounted rotated on the glove
  static constexpr float SIGN_X = 1.0f;
  static constexpr float SIGN_Y = 1.0f;
  static constexpr float ALPHA = 0.96f;
  static constexpr float RAD_TO_DEG_F = 57.2957795f;
  static constexpr float GRAVITY_M_S2 = 9.80665f;
  static constexpr uint8_t MAX_ERRORS = 5;

  // MPU6050 / MPU6500 registers and configuration values
  static constexpr uint32_t I2C_CLOCK_HZ = 400000;
  static constexpr uint8_t REG_CONFIG = 0x1A;
  static constexpr uint8_t REG_GYRO_CONFIG = 0x1B;
  static constexpr uint8_t REG_ACCEL_CONFIG = 0x1C;
  static constexpr uint8_t REG_ACCEL_XOUT_H = 0x3B;
  static constexpr uint8_t REG_PWR_MGMT_1 = 0x6B;
  static constexpr uint8_t REG_WHO_AM_I = 0x75;

  static constexpr uint8_t WHO_AM_I_MPU6050 = 0x68;
  static constexpr uint8_t WHO_AM_I_MPU6500 = 0x70;

  static constexpr uint8_t PWR_WAKE = 0x00;
  static constexpr uint8_t DLPF_CFG_44HZ = 0x03;
  static constexpr uint8_t GYRO_FS_250DPS = 0x00;
  static constexpr uint8_t ACCEL_FS_2G = 0x00;

  static constexpr uint8_t RAW_PACKET_LEN = 14;
  static constexpr float ACCEL_LSB_PER_G = 16384.0f;
  static constexpr float GYRO_LSB_PER_DEG_S = 131.0f;

  static constexpr float US_TO_S = 1e-6f;
  static constexpr float MAX_DT_S = 0.2f;
  static constexpr float DEFAULT_DT_S = 0.02f;
  static constexpr uint16_t DEFAULT_CALIBRATE_SAMPLES = 50;
  static constexpr uint32_t CALIBRATE_SAMPLE_DELAY_MS = 5;
};

}  // namespace ondos