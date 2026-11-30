#pragma once
// Test build only (B-T1, build flag ONDOS_B_T1_LOG): the serial lines of the glove that the B-T1 script reads.
//   tx,<seq>,<t_us>      a GloveData was handed to ESP-NOW; t_us = micros() just before the send
//   txfail,<seq>,<t_us>  esp_now_send refused that GloveData (the seq is used up: count it as lost)
//   echo,<seq>,<t_us>    the Echo of that seq came back; t_us = micros() at the start of the receive callback
//   err,echo_queue_full  Echo lines were dropped because loop() printed too slowly (RTT samples are missing)
//   err,esp_now_init     ESP-NOW did not start; nothing is sent
// Every seq gets exactly one tx or txfail line, so the sent count is (tx + txfail) lines.
// Both times are on the glove clock, so the delay is RTT/2 = (echo t_us - tx t_us) / 2 with the SAME seq. micros()
// wraps after about 71.6 minutes: use the difference of two uint32_t values (modulo 2^32), never the values alone.
#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace ondos {

constexpr const char* BT1_KIND_TX = "tx";
constexpr const char* BT1_KIND_TX_FAIL = "txfail";
constexpr const char* BT1_KIND_ECHO = "echo";
constexpr const char* BT1_ERROR_ECHO_QUEUE_FULL = "err,echo_queue_full";
constexpr const char* BT1_ERROR_ESP_NOW_INIT = "err,esp_now_init";
constexpr size_t BT1_LINE_CAPACITY = 40;  // "echo,65535,4294967295" is 21 characters

// Writes "<kind>,<seq>,<t_us>" (no line end) into out; returns its length, or 0 when it does not fit.
inline size_t formatBt1Line(char* out, size_t capacity, const char* kind, uint16_t seq, uint32_t t_us) {
  const int length = std::snprintf(out, capacity, "%s,%u,%lu", kind, static_cast<unsigned>(seq),
                                   static_cast<unsigned long>(t_us));
  if (length < 0 || static_cast<size_t>(length) >= capacity) {
    if (capacity > 0) {
      out[0] = '\0';
    }
    return 0;
  }
  return static_cast<size_t>(length);
}

}  // namespace ondos
