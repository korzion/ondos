#include "ImuFilter.h"
#include <cmath>

namespace ondos {

bool ImuFilter::writeRegister(uint8_t reg, uint8_t value) {
  Wire.beginTransmission(addr_);
  Wire.write(reg);
  Wire.write(value);
  return Wire.endTransmission(true) == 0;
}

bool ImuFilter::readRegisters(uint8_t start_reg, uint8_t* buf, uint8_t len) {
  Wire.beginTransmission(addr_);
  Wire.write(start_reg);
  if (Wire.endTransmission(false) != 0) return false;

  const uint8_t received = Wire.requestFrom(addr_, len, static_cast<uint8_t>(1));
  if (received != len) return false;

  for (uint8_t i = 0; i < len; ++i) {
    buf[i] = Wire.read();
  }
  return true;
}

bool ImuFilter::readRawSample(RawSample& out) {
  uint8_t raw[RAW_PACKET_LEN];
  if (!readRegisters(REG_ACCEL_XOUT_H, raw, RAW_PACKET_LEN)) {
    return false;
  }

  const int16_t ax_raw = static_cast<int16_t>((raw[0] << 8) | raw[1]);
  const int16_t ay_raw = static_cast<int16_t>((raw[2] << 8) | raw[3]);
  const int16_t az_raw = static_cast<int16_t>((raw[4] << 8) | raw[5]);
  const int16_t gx_raw = static_cast<int16_t>((raw[8] << 8) | raw[9]);
  const int16_t gy_raw = static_cast<int16_t>((raw[10] << 8) | raw[11]);
  const int16_t gz_raw = static_cast<int16_t>((raw[12] << 8) | raw[13]);

  if (ax_raw == 0 && ay_raw == 0 && az_raw == 0) {
    return false;
  }

  const float sensor_ax_g = ax_raw / ACCEL_LSB_PER_G;
  const float sensor_ay_g = ay_raw / ACCEL_LSB_PER_G;
  const float sensor_gx_deg_s = gx_raw / GYRO_LSB_PER_DEG_S;
  const float sensor_gy_deg_s = gy_raw / GYRO_LSB_PER_DEG_S;

  // ASSUMPTION (B.4, B-T4 bench 2026-12-01): the IMU sits on the back of the hand turned 90 deg about z, so the
  // board frame (D4) is x = -sensor y, y = sensor x (right side down gave sensor y < 0, fingers down sensor x > 0).
  // Accel and gyro turn together, so the filter and the GloveData values stay in the board frame.
  out.ax_g = -sensor_ay_g;
  out.ay_g = sensor_ax_g;
  out.az_g = az_raw / ACCEL_LSB_PER_G;
  out.gx_deg_s = -sensor_gy_deg_s;
  out.gy_deg_s = sensor_gx_deg_s;
  out.gz_deg_s = gz_raw / GYRO_LSB_PER_DEG_S;
  return true;
}

float ImuFilter::clampTiltDeg(float deg) {
  if (deg > MAX_TILT_DEG) return MAX_TILT_DEG;
  if (deg < -MAX_TILT_DEG) return -MAX_TILT_DEG;
  return deg;
}

bool ImuFilter::begin(int sda_pin, int scl_pin, uint8_t addr) {
  addr_ = addr;
  initialized_ = false;
  has_valid_read_ = false;
  fault_ = true;
  calibrating_ = false;
  last_cal_succeeded_ = false;
  sample_.is_calibrated = false;

  for (uint8_t attempt = 0; attempt < BEGIN_ATTEMPTS; ++attempt) {
    if (attempt > 0) {
      delay(BEGIN_RETRY_DELAY_MS);
    }
    Wire.end();
    clearBus(sda_pin, scl_pin);
    Wire.begin(sda_pin, scl_pin);
    Wire.setClock(I2C_CLOCK_HZ);
    if (configureDevice()) {
      initialized_ = true;
      fault_ = false;
      consecutive_errors_ = 0;
      last_read_us_ = micros();
      return true;
    }
  }
  return false;
}

// I2C bus clear (NXP UM10204, section 3.1.16). A reset of the ESP32 does not reset the IMU, which keeps its power.
// When the reset comes in the middle of a read, the IMU still holds SDA low and waits for clock pulses, so every
// transfer fails until the glove is switched off. Up to nine SCL pulses let it finish its byte and release SDA; a
// STOP then ends the transfer.
void ImuFilter::clearBus(int sda_pin, int scl_pin) {
  pinMode(sda_pin, INPUT_PULLUP);
  pinMode(scl_pin, OUTPUT_OPEN_DRAIN);
  digitalWrite(scl_pin, HIGH);
  delayMicroseconds(BUS_CLEAR_HALF_PERIOD_US);
  for (uint8_t pulse = 0; pulse < BUS_CLEAR_PULSES && digitalRead(sda_pin) == LOW; ++pulse) {
    digitalWrite(scl_pin, LOW);
    delayMicroseconds(BUS_CLEAR_HALF_PERIOD_US);
    digitalWrite(scl_pin, HIGH);
    delayMicroseconds(BUS_CLEAR_HALF_PERIOD_US);
  }
  // STOP: SDA goes from low to high while SCL is high.
  digitalWrite(scl_pin, LOW);
  pinMode(sda_pin, OUTPUT_OPEN_DRAIN);
  digitalWrite(sda_pin, LOW);
  delayMicroseconds(BUS_CLEAR_HALF_PERIOD_US);
  digitalWrite(scl_pin, HIGH);
  delayMicroseconds(BUS_CLEAR_HALF_PERIOD_US);
  digitalWrite(sda_pin, HIGH);
  delayMicroseconds(BUS_CLEAR_HALF_PERIOD_US);
  pinMode(sda_pin, INPUT);
  pinMode(scl_pin, INPUT);
}

bool ImuFilter::configureDevice() {
  uint8_t who_am_i = 0;
  if (!readRegisters(REG_WHO_AM_I, &who_am_i, 1)) {
    return false;
  }
  if (who_am_i != WHO_AM_I_MPU6050 && who_am_i != WHO_AM_I_MPU6500) {
    return false;
  }

  // The IMU's registers survive an ESP32 reset too: start from its power-on state.
  if (!writeRegister(REG_PWR_MGMT_1, PWR_DEVICE_RESET)) {
    return false;
  }
  delay(DEVICE_RESET_DELAY_MS);

  if (!writeRegister(REG_PWR_MGMT_1, PWR_WAKE) ||
      !writeRegister(REG_CONFIG, DLPF_CFG_44HZ) ||
      !writeRegister(REG_GYRO_CONFIG, GYRO_FS_250DPS) ||
      !writeRegister(REG_ACCEL_CONFIG, ACCEL_FS_2G)) {
    return false;
  }

  if (who_am_i == WHO_AM_I_MPU6500) {
    if (!writeRegister(REG_ACCEL_CONFIG2, ACCEL_DLPF_CFG_41HZ)) {
      return false;
    }
  }
  return true;
}

void ImuFilter::setFilterStrength(float alpha) {
  if (!std::isfinite(alpha)) return;
  if (alpha < MIN_ALPHA) alpha = MIN_ALPHA;
  if (alpha > MAX_ALPHA) alpha = MAX_ALPHA;
  alpha_ = alpha;
}

void ImuFilter::resetCalibrationSums() {
  cal_valid_samples_ = 0;
  cal_ref_gx_deg_s_ = 0.0f;
  cal_ref_gy_deg_s_ = 0.0f;
  cal_ref_gz_deg_s_ = 0.0f;
  cal_sum_x_deg_ = 0.0;
  cal_sum_y_deg_ = 0.0;
  cal_sum_gx_deg_s_ = 0.0;
  cal_sum_gy_deg_s_ = 0.0;
  cal_sum_gz_deg_s_ = 0.0;
}

void ImuFilter::startCalibration(uint16_t samples) {
  if (!initialized_ || samples == 0) return;
  calibrating_ = true;
  last_cal_succeeded_ = false;
  cal_start_ms_ = millis();
  cal_target_samples_ = samples;
  resetCalibrationSums();
}

void ImuFilter::stepCalibration(const RawSample& raw) {
  if ((millis() - cal_start_ms_) >= CALIBRATION_TIMEOUT_MS) {
    calibrating_ = false;
    last_cal_succeeded_ = false;
    return;
  }

  if (cal_valid_samples_ == 0) {
    cal_ref_gx_deg_s_ = raw.gx_deg_s;
    cal_ref_gy_deg_s_ = raw.gy_deg_s;
    cal_ref_gz_deg_s_ = raw.gz_deg_s;
  } else {
    const float dgx = raw.gx_deg_s - cal_ref_gx_deg_s_;
    const float dgy = raw.gy_deg_s - cal_ref_gy_deg_s_;
    const float dgz = raw.gz_deg_s - cal_ref_gz_deg_s_;
    const float gyro_delta_deg_s = std::sqrt(dgx * dgx + dgy * dgy + dgz * dgz);
    if (gyro_delta_deg_s > STILL_GYRO_DELTA_MAX_DEG_S) {
      resetCalibrationSums();
      return;
    }
  }

  cal_sum_x_deg_ += SIGN_X * (std::atan2(-raw.ax_g, raw.az_g) * RAD_TO_DEG_F);
  cal_sum_y_deg_ += SIGN_Y * (std::atan2(-raw.ay_g, raw.az_g) * RAD_TO_DEG_F);
  cal_sum_gx_deg_s_ += raw.gx_deg_s;
  cal_sum_gy_deg_s_ += raw.gy_deg_s;
  cal_sum_gz_deg_s_ += raw.gz_deg_s;
  ++cal_valid_samples_;

  if (cal_valid_samples_ >= cal_target_samples_) {
    offset_x_deg_ = static_cast<float>(cal_sum_x_deg_ / cal_valid_samples_);
    offset_y_deg_ = static_cast<float>(cal_sum_y_deg_ / cal_valid_samples_);
    gyro_bias_x_deg_s_ = static_cast<float>(cal_sum_gx_deg_s_ / cal_valid_samples_);
    gyro_bias_y_deg_s_ = static_cast<float>(cal_sum_gy_deg_s_ / cal_valid_samples_);
    gyro_bias_z_deg_s_ = static_cast<float>(cal_sum_gz_deg_s_ / cal_valid_samples_);
    sample_.hand_tilt_x_deg = 0.0f;
    sample_.hand_tilt_y_deg = 0.0f;
    sample_.is_calibrated = true;
    last_cal_succeeded_ = true;
    has_valid_read_ = true;
    calibrating_ = false;
  }
}

void ImuFilter::applyBiasAndScale(const RawSample& raw) {
  sample_.ax_m_s2 = raw.ax_g * GRAVITY_M_S2;
  sample_.ay_m_s2 = raw.ay_g * GRAVITY_M_S2;
  sample_.az_m_s2 = raw.az_g * GRAVITY_M_S2;
  sample_.gx_deg_s = raw.gx_deg_s - gyro_bias_x_deg_s_;
  sample_.gy_deg_s = raw.gy_deg_s - gyro_bias_y_deg_s_;
  sample_.gz_deg_s = raw.gz_deg_s - gyro_bias_z_deg_s_;
}

void ImuFilter::updateComplementaryFilter(const RawSample& raw, float dt_s) {
  // Board frame (D4): +x edge down gives ax_g < 0, so use atan2(-ax_g, az_g)
  const float accel_x_deg = SIGN_X * (std::atan2(-raw.ax_g, raw.az_g) * RAD_TO_DEG_F) - offset_x_deg_;
  const float accel_y_deg = SIGN_Y * (std::atan2(-raw.ay_g, raw.az_g) * RAD_TO_DEG_F) - offset_y_deg_;

  if (!has_valid_read_) {
    sample_.hand_tilt_x_deg = clampTiltDeg(accel_x_deg);
    sample_.hand_tilt_y_deg = clampTiltDeg(accel_y_deg);
    has_valid_read_ = true;
    return;
  }

  const float gyro_rate_x_deg_s = SIGN_X * sample_.gy_deg_s;
  const float gyro_rate_y_deg_s = -SIGN_Y * sample_.gx_deg_s;

  const float next_x_deg =
      alpha_ * (sample_.hand_tilt_x_deg + gyro_rate_x_deg_s * dt_s) + (1.0f - alpha_) * accel_x_deg;
  const float next_y_deg =
      alpha_ * (sample_.hand_tilt_y_deg + gyro_rate_y_deg_s * dt_s) + (1.0f - alpha_) * accel_y_deg;

  sample_.hand_tilt_x_deg = clampTiltDeg(next_x_deg);
  sample_.hand_tilt_y_deg = clampTiltDeg(next_y_deg);
}

bool ImuFilter::update() {
  if (!initialized_) {
    fault_ = true;
    return false;
  }

  RawSample raw{};
  if (!readRawSample(raw)) {
    if (++consecutive_errors_ >= MAX_ERRORS) {
      fault_ = true;
    }
    return false;
  }

  consecutive_errors_ = 0;
  fault_ = false;

  if (calibrating_) {
    stepCalibration(raw);
  }

  applyBiasAndScale(raw);

  const uint32_t now_us = micros();
  float dt_s = (now_us - last_read_us_) * US_TO_S;
  last_read_us_ = now_us;
  if (dt_s <= 0.0f || dt_s > MAX_DT_S) {
    dt_s = DEFAULT_DT_S;
  }

  updateComplementaryFilter(raw, dt_s);
  return true;
}

GloveImuSample ImuFilter::getSample() const {
  if (fault_) {
    GloveImuSample safe = sample_;
    safe.hand_tilt_x_deg = 0.0f;
    safe.hand_tilt_y_deg = 0.0f;
    return safe;
  }
  return sample_;
}

}  // namespace ondos
