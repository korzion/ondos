#pragma once

// The few Arduino functions PlatformController and IMUHandler use, for the host tests.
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

// The clock: only a test (or delay()) moves it.
inline uint32_t stub_now_ms = 0;

inline uint32_t millis() { return stub_now_ms; }
inline uint32_t micros() { return stub_now_ms * 1000; }
inline void delay(uint32_t ms) { stub_now_ms += ms; }
