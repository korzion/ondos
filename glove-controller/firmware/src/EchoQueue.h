#pragma once
// Test build only (B-T1): the Echo packets that arrived in the Wi-Fi receive callback, kept until loop() prints them.
// The callback must not print (it would hold up the Wi-Fi task), and its time must not be the time of the print.
// Not thread-safe by itself: EspNowLink calls push() and pop() inside its portMUX critical section.
#include <cstdint>

namespace ondos {

struct EchoEntry {
  uint16_t seq = 0;
  uint32_t t_us = 0;  // micros() at the start of the receive callback
};

class EchoQueue {
 public:
  // The receiver sends an Echo for every 10th GloveData, so 5 per second; loop() empties the queue much more often.
  static constexpr uint8_t CAPACITY = 16;

  // False when the queue is full (the entry is dropped and counted).
  bool push(uint16_t seq, uint32_t t_us) {
    if (count_ == CAPACITY) {
      ++dropped_count_;
      return false;
    }
    entries_[(first_ + count_) % CAPACITY] = EchoEntry{seq, t_us};
    ++count_;
    return true;
  }

  // False when the queue is empty.
  bool pop(EchoEntry& out) {
    if (count_ == 0) {
      return false;
    }
    out = entries_[first_];
    first_ = (first_ + 1) % CAPACITY;
    --count_;
    return true;
  }

  uint32_t droppedCount() const { return dropped_count_; }

 private:
  EchoEntry entries_[CAPACITY] = {};
  uint8_t first_ = 0;
  uint8_t count_ = 0;
  uint32_t dropped_count_ = 0;
};

}  // namespace ondos
