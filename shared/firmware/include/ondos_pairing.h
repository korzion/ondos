// ESP-NOW pairing (IF-01 Notes): fixed MAC addresses; the platform ignores packets from any other address.
// Owner: B. Fill in the real addresses of the two boards (print them with WiFi.macAddress()).
#pragma once
#include <stdint.h>

namespace ondos {

// Glove ESP32-C3 (84:C7:BB:FB:CF:50).
constexpr uint8_t GLOVE_MAC[6] = {0x84, 0xC7, 0xBB, 0xFB, 0xCF, 0x50};
// ASSUMPTION (B.9 stand-in): until integration this is the Dec 4 receiver test board
// (classic ESP32, 20:50:0D:2A:11:1C), not the platform ESP32-S3.
// TODO(A/B): replace with the platform ESP32-S3 MAC address at integration.
constexpr uint8_t PLATFORM_MAC[6] = {0x20, 0x50, 0x0D, 0x2A, 0x11, 0x1C};

}  // namespace ondos
