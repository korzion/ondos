#include "frame_reader.h"

#include <utility>

namespace ondos::bridge {

std::vector<Bytes> FrameReader::feed(const std::uint8_t* data, std::size_t size) {
  std::vector<Bytes> payloads;
  for (std::size_t i = 0; i < size; ++i) {
    if (data[i] == kFrameDelimiter) {
      end_frame(payloads);
    } else if (is_skipping_) {
      continue;
    } else if (frame_.size() >= kMaxFrameBytes) {
      frame_.clear();
      is_skipping_ = true;
      ++broken_frames_;
    } else {
      frame_.push_back(data[i]);
    }
  }
  return payloads;
}

void FrameReader::end_frame(std::vector<Bytes>& payloads) {
  if (!is_skipping_ && !frame_.empty()) {
    Bytes payload(frame_.size());
    const std::size_t payload_bytes = unframe(frame_.data(), frame_.size(), payload.data());
    if (payload_bytes > 0) {
      payload.resize(payload_bytes);
      payloads.push_back(std::move(payload));
    } else {
      ++broken_frames_;
    }
  }
  frame_.clear();
  is_skipping_ = false;
}

}  // namespace ondos::bridge
