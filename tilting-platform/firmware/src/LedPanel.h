#pragma once

#include <stdint.h>

#include "../../../shared/firmware/include/ondos_packets.h"

namespace ondos {

// Five front-panel LEDs, each with a 330 ohm resistor to GND (LED anode on the GPIO).
//   white  = simple mode (steady)     blue = AI mode (steady)     yellow = glove mode (steady)
//   red    = E-stop active (steady)
//   green  = glove calibration: never on (there is no glove)
// White, blue, yellow and red light for LAMP_TEST_MS at start-up, to check the wiring.
class LedPanel {
 public:
  // Free GPIOs: not used by the servos (4, 5), the mode button (6), the IMU (8, 9), the E-stop (10),
  // the servo power (11) or the octal PSRAM (33-37).
  static constexpr int WHITE_PIN = 38;
  static constexpr int RED_PIN = 39;
  static constexpr int YELLOW_PIN = 40;
  static constexpr int BLUE_PIN = 41;
  static constexpr int GREEN_PIN = 42;

  static constexpr uint32_t LAMP_TEST_MS = 1500;

  void begin(uint32_t now_ms);
  void update(Mode mode, bool is_e_stop, uint32_t now_ms);

 private:
  static void write(int pin, bool is_on);

  uint32_t start_ms_ = 0;
};

}  // namespace ondos
