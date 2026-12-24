#include <gtest/gtest.h>

#include <cstdint>

#include "frame_reader.h"

namespace ondos::bridge {
namespace {

const Bytes kHostStateFrame = {0x03, 0x1E, 0x02, 0x03, 0x9C, 0xF2, 0x00};  // computed by Python (shared/protocol)
const Bytes kHostStatePayload = {0x1E, 0x02, 0x00};

std::vector<Bytes> feed(FrameReader& reader, const Bytes& bytes) { return reader.feed(bytes.data(), bytes.size()); }

Bytes joined(const Bytes& first, const Bytes& second) {
  Bytes bytes = first;
  bytes.insert(bytes.end(), second.begin(), second.end());
  return bytes;
}

TEST(FrameReader, ACompleteFrameGivesItsPayload) {
  FrameReader reader;
  const auto payloads = feed(reader, kHostStateFrame);
  ASSERT_EQ(payloads.size(), 1U);
  EXPECT_EQ(payloads[0], kHostStatePayload);
}

TEST(FrameReader, TwoFramesInOneReadGiveTwoPayloadsInOrder) {
  FrameReader reader;
  const Bytes clear_e_stop = {0x05, 0x22, 0x01, 0xAA, 0x6D, 0x00};
  const auto payloads = feed(reader, joined(kHostStateFrame, clear_e_stop));
  ASSERT_EQ(payloads.size(), 2U);
  EXPECT_EQ(payloads[0], kHostStatePayload);
  EXPECT_EQ(payloads[1], (Bytes{0x22, 0x01}));
}

TEST(FrameReader, AFrameSplitOverReadsIsJoined) {
  FrameReader reader;
  for (std::size_t i = 0; i + 1 < kHostStateFrame.size(); ++i) {
    EXPECT_TRUE(reader.feed(&kHostStateFrame[i], 1).empty());
  }
  const auto payloads = reader.feed(&kHostStateFrame.back(), 1);
  ASSERT_EQ(payloads.size(), 1U);
  EXPECT_EQ(payloads[0], kHostStatePayload);
}

TEST(FrameReader, EmptyFramesAreSkipped) {
  FrameReader reader;
  const auto payloads = feed(reader, joined(Bytes{0x00, 0x00, 0x00}, kHostStateFrame));
  ASSERT_EQ(payloads.size(), 1U);
  EXPECT_EQ(reader.broken_frames(), 0U);
}

TEST(FrameReader, AFrameWithABrokenCrcIsDroppedAndTheNextOneIsRead) {
  FrameReader reader;
  Bytes broken = kHostStateFrame;
  broken[4] ^= 0x01;
  const auto payloads = feed(reader, joined(broken, kHostStateFrame));
  ASSERT_EQ(payloads.size(), 1U);
  EXPECT_EQ(payloads[0], kHostStatePayload);
  EXPECT_EQ(reader.broken_frames(), 1U);
}

TEST(FrameReader, AFrameThatIsTooShortIsDropped) {
  FrameReader reader;
  EXPECT_TRUE(feed(reader, Bytes{0x02, 0x01, 0x00}).empty());
  EXPECT_TRUE(feed(reader, Bytes{0x01, 0x00}).empty());
  EXPECT_EQ(reader.broken_frames(), 2U);
}

TEST(FrameReader, TextWithoutZeroBytesIsBoundedAndDroppedUpToTheNextDelimiter) {
  FrameReader reader;
  const Bytes boot_text(kMaxFrameBytes * 10, 'x');  // the ESP32 boot text has no 0x00
  EXPECT_TRUE(feed(reader, boot_text).empty());
  // The rest of the text up to the delimiter is dropped, not read as the start of the next frame.
  EXPECT_TRUE(feed(reader, Bytes{'y', 'y', 0x00}).empty());
  const auto payloads = feed(reader, kHostStateFrame);
  ASSERT_EQ(payloads.size(), 1U);
  EXPECT_EQ(payloads[0], kHostStatePayload);
  EXPECT_EQ(reader.broken_frames(), 1U);
}

}  // namespace
}  // namespace ondos::bridge
