// Bytes from the serial port in, complete payloads out (IF-02 framing).
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "packets.h"

namespace ondos::bridge {

// The longest IF-02 frame (the largest packet, framed) is about 40 bytes. More than this without a 0x00 is not a frame
// (the ESP32 boot text has no 0x00), so the reader drops it instead of keeping the text until a 0x00 arrives.
inline constexpr std::size_t kMaxFrameBytes = 256;

class FrameReader {
 public:
  // The payloads of the frames these bytes complete, in order. Empty frames are skipped, frames with a broken CRC or
  // COBS code are dropped. A frame that is not complete yet stays for the next call.
  std::vector<Bytes> feed(const std::uint8_t* data, std::size_t size);

 private:
  void end_frame(std::vector<Bytes>& payloads);

  Bytes frame_;
  bool is_skipping_ = false;  // the frame in progress was too long: drop it up to the next 0x00
};

}  // namespace ondos::bridge
