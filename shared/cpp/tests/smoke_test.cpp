// Smoke test of the C++ build (#257): GoogleTest runs under ctest and the firmware headers compile on the laptop
// with our warning settings. ondos_packets.h is included for its static_asserts: the packed sizes must hold on
// MSVC and gcc as they do on the ESP32 (#258, #pragma pack).
#include <ondos_framing.h>
#include <ondos_packets.h>

#include <gtest/gtest.h>

#include <array>
#include <cstdint>

namespace {

// Check value of CRC-16/CCITT-FALSE for the ASCII string "123456789" (published with the algorithm).
constexpr std::uint16_t kCrcCheckValue = 0x29B1;

TEST(BuildSmoke, CrcMatchesPublishedCheckValue) {
  const std::array<std::uint8_t, 9> ascii_digits{'1', '2', '3', '4', '5', '6', '7', '8', '9'};
  EXPECT_EQ(ondos::crc16_ccitt_false(ascii_digits.data(), ascii_digits.size()), kCrcCheckValue);
}

}  // namespace
