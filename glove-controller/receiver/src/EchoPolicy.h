#pragma once
#include <cstdint>

namespace ondos {

// B-R1 / B.9: "the receiver echoes every 10th packet".
// ASSUMPTION (#41): the 10th packet is the one whose seq is a multiple of 10, not every 10th packet received,
// so the glove knows which seq values are echoed and a lost packet does not shift the pattern.
constexpr uint16_t ECHO_EVERY_N_SEQ = 10;

inline bool shouldEcho(uint16_t seq) { return seq % ECHO_EVERY_N_SEQ == 0; }

}  // namespace ondos
