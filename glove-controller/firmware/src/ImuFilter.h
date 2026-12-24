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

// ASSUMPTION (B.5): ImuFilter performs the I2C IMU reads directly instead of
// receiving pre-read accel/gyro samples from EspNowLink.
// ASSUMPTION (B.4): Accepts both WHO_AM_I 0x68 (MPU6050) and 0x70 (MPU6500)
// to support the GY-521 module soldered on the glove hardware (#39).
class ImuFilter {
 public:
  static constexpr int DEFAULT_SDA_PIN = 8;
  static constexpr int DEFAULT_SCL_PIN = 9;
  static constexpr uint8_t DEFAULT_I2C_ADDR = 0x68;

  // Initializes I2C, verifies WHO_AM_I (0x68 or 0x70), and configures DLPF + +/-2g / +/-250 deg/s.
  // Clears a stuck bus and resets the IMU first, and tries BEGIN_ATTEMPTS times.
  bool begin(int sda_pin = DEFAULT_SDA_PIN, int scl_pin = DEFAULT_SCL_PIN,
             uint8_t addr = DEFAULT_I2C_ADDR);

  // Reads raw accel + gyro, advances non-blocking calibration if active,
  // and updates the complementary-filtered hand tilt (clamped to +/-90 deg).
  bool update();

  // Starts non-blocking calibration. Samples are only accepted while the hand is still.
  void startCalibration(uint16_t samples = DEFAULT_CALIBRATE_SAMPLES);

  // Sets complementary filter strength alpha (clamped to [0.0, 1.0]).
  void setFilterStrength(float alpha);
  float getFilterStrength() const { return alpha_; }

  // B.8: Returns 0 tilt while hasFault() is true.
  GloveImuSample getSample() const;
  bool isCalibrating() const { return calibrating_; }
  bool isCalibrated() const { return sample_.is_calibrated; }
  bool lastCalibrationSucceeded() const { return last_cal_succeeded_; }
  bool hasFault() const { return fault_; }

 private:
  struct RawSample {
    float ax_g = 0.0f;
    float ay_g = 0.0f;
    float az_g = 0.0f;
    float gx_deg_s = 0.0f;
    float gy_deg_s = 0.0f;
    float gz_deg_s = 0.0f;
  };

  static void clearBus(int sda_pin, int scl_pin);
  bool configureDevice();
  bool writeRegister(uint8_t reg, uint8_t value);
  bool readRegisters(uint8_t start_reg, uint8_t* buf, uint8_t len);
  bool readRawSample(RawSample& out);
  void resetCalibrationSums();
  void stepCalibration(const RawSample& raw);
  void applyBiasAndScale(const RawSample& raw);
  void updateComplementaryFilter(const RawSample& raw, float dt_s);
  static float clampTiltDeg(float deg);

  uint8_t addr_ = DEFAULT_I2C_ADDR;
  bool initialized_ = false;
  bool has_valid_read_ = false;
  bool fault_ = true;
  uint8_t consecutive_errors_ = 0;
  uint32_t last_read_us_ = 0;

  GloveImuSample sample_{};
  float alpha_ = DEFAULT_ALPHA;
  float offset_x_deg_ = 0.0f;
  float offset_y_deg_ = 0.0f;
  float gyro_bias_x_deg_s_ = 0.0f;
  float gyro_bias_y_deg_s_ = 0.0f;
  float gyro_bias_z_deg_s_ = 0.0f;

  // Non-blocking calibration state
  bool calibrating_ = false;
  bool last_cal_succeeded_ = false;
  uint32_t cal_start_ms_ = 0;
  uint16_t cal_target_samples_ = DEFAULT_CALIBRATE_SAMPLES;
  uint16_t cal_valid_samples_ = 0;
  float cal_ref_gx_deg_s_ = 0.0f;
  float cal_ref_gy_deg_s_ = 0.0f;
  float cal_ref_gz_deg_s_ = 0.0f;
  double cal_sum_x_deg_ = 0.0;
  double cal_sum_y_deg_ = 0.0;
  double cal_sum_gx_deg_s_ = 0.0;
  double cal_sum_gy_deg_s_ = 0.0;
  double cal_sum_gz_deg_s_ = 0.0;

  // Flip to -1.0f if the IMU is mounted rotated on the glove
  static constexpr float SIGN_X = 1.0f;
  static constexpr float SIGN_Y = 1.0f;
  static constexpr float DEFAULT_ALPHA = 0.96f;
  static constexpr float MIN_ALPHA = 0.0f;
  static constexpr float MAX_ALPHA = 1.0f;
  static constexpr float MAX_TILT_DEG = 90.0f;
  static constexpr float RAD_TO_DEG_F = 57.2957795f;
  static constexpr float GRAVITY_M_S2 = 9.80665f;
  static constexpr uint8_t MAX_ERRORS = 5;

  // Stillness gate (deviation from window start) and timeout for calibration
  static constexpr float STILL_GYRO_DELTA_MAX_DEG_S = 5.0f;
  static constexpr uint32_t CALIBRATION_TIMEOUT_MS = 5000;

  // MPU6050 / MPU6500 registers and configuration values
  static constexpr uint32_t I2C_CLOCK_HZ = 400000;
  static constexpr uint8_t BEGIN_ATTEMPTS = 3;
  static constexpr uint32_t BEGIN_RETRY_DELAY_MS = 10;
  static constexpr uint32_t DEVICE_RESET_DELAY_MS = 100;  // the wait after DEVICE_RESET in the MPU register maps
  static constexpr uint8_t BUS_CLEAR_PULSES = 9;
  static constexpr uint32_t BUS_CLEAR_HALF_PERIOD_US = 5;  // 100 kHz
  static constexpr uint8_t REG_CONFIG = 0x1A;
  static constexpr uint8_t REG_GYRO_CONFIG = 0x1B;
  static constexpr uint8_t REG_ACCEL_CONFIG = 0x1C;
  static constexpr uint8_t REG_ACCEL_CONFIG2 = 0x1D;
  static constexpr uint8_t REG_ACCEL_XOUT_H = 0x3B;
  static constexpr uint8_t REG_PWR_MGMT_1 = 0x6B;
  static constexpr uint8_t REG_WHO_AM_I = 0x75;

  static constexpr uint8_t WHO_AM_I_MPU6050 = 0x68;
  static constexpr uint8_t WHO_AM_I_MPU6500 = 0x70;

  static constexpr uint8_t PWR_WAKE = 0x00;
  static constexpr uint8_t PWR_DEVICE_RESET = 0x80;
  static constexpr uint8_t DLPF_CFG_44HZ = 0x03;
  static constexpr uint8_t ACCEL_DLPF_CFG_41HZ = 0x03;
  static constexpr uint8_t GYRO_FS_250DPS = 0x00;
  static constexpr uint8_t ACCEL_FS_2G = 0x00;

  static constexpr uint8_t RAW_PACKET_LEN = 14;
  static constexpr float ACCEL_LSB_PER_G = 16384.0f;
  static constexpr float GYRO_LSB_PER_DEG_S = 131.0f;

  static constexpr float US_TO_S = 1e-6f;
  static constexpr float MAX_DT_S = 0.2f;
  static constexpr float DEFAULT_DT_S = 0.02f;
  static constexpr uint16_t DEFAULT_CALIBRATE_SAMPLES = 50;
};

}  // namespace ondos
