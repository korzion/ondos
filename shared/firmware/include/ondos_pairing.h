// ESP-NOW pairing (IF-01 Notes): fixed MAC addresses; the platform ignores packets from any other address.
// Owner: B. Fill in the real addresses of the two boards (print them with WiFi.macAddress()).
#pragma once
#include <stdint.h>

namespace ondos {

// Glove ESP32-C3 (84:C7:BB:FB:CF:50).
constexpr uint8_t GLOVE_MAC[6] = {0x84, 0xC7, 0xBB, 0xFB, 0xCF, 0x50};
// Platform ESP32-S3 (7C:E8:B1:B0:9D:E8).
constexpr uint8_t PLATFORM_MAC[6] = {0x7C, 0xE8, 0xB1, 0xB0, 0x9D, 0xE8};

}  // namespace ondos
