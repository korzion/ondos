#include "LedPanel.h"

#include <Arduino.h>

namespace ondos {

void LedPanel::write(int pin, bool is_on) { digitalWrite(pin, is_on ? HIGH : LOW); }

void LedPanel::begin(uint32_t now_ms) {
  const int lamp_test_pins[] = {WHITE_PIN, RED_PIN, YELLOW_PIN, BLUE_PIN};
  for (const int pin : lamp_test_pins) {
    pinMode(pin, OUTPUT);
    digitalWrite(pin, HIGH);
  }
  pinMode(GREEN_PIN, OUTPUT);
  digitalWrite(GREEN_PIN, LOW);  // the glove calibration LED is never on
  start_ms_ = now_ms;
}

void LedPanel::update(Mode mode, bool is_e_stop, uint32_t now_ms) {
  if (now_ms - start_ms_ < LAMP_TEST_MS) {
    return;
  }
  write(WHITE_PIN, mode == Mode::Simple);
  write(YELLOW_PIN, mode == Mode::Glove);
  write(BLUE_PIN, mode == Mode::Ai);
  write(RED_PIN, is_e_stop);
}

}  // namespace ondos
