#pragma once

// The few Arduino functions PlatformController uses, for the host tests.
// inline: every suite links PlatformController, also those that use no pins.
#include <cstdint>

constexpr int LOW = 0;
constexpr int HIGH = 1;
constexpr int OUTPUT = 3;
constexpr int INPUT_PULLUP = 5;

constexpr int STUB_PIN_COUNT = 49;  // GPIO 0-48 of the ESP32-S3

// Pin levels: a test sets the inputs and reads the outputs here.
inline int stub_pin_levels[STUB_PIN_COUNT] = {};

inline void pinMode(int, int) {}
inline void digitalWrite(int pin, int level) { stub_pin_levels[pin] = level; }
inline int digitalRead(int pin) { return stub_pin_levels[pin]; }
