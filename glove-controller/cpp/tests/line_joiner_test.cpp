// Unit tests for LineJoiner and decode_utf8_replace (port of glove-controller/tests/test_line_joiner.py, #296).
#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "ondos/glove_controller/line_joiner.h"

namespace ondos::glove_controller {
namespace {

TEST(LineJoiner, WholeLineReturnedAtOnce) {
  LineJoiner joiner;
  EXPECT_EQ(joiner.add("rx,1,100\n"), std::optional<std::string>("rx,1,100\n"));
}

TEST(LineJoiner, EmptyReadReturnsNothing) {
  LineJoiner joiner;
  EXPECT_EQ(joiner.add(""), std::nullopt);
}

TEST(LineJoiner, PiecesOfCutLineAreJoined) {
  LineJoiner joiner;
  EXPECT_EQ(joiner.add("haptic_rx,"), std::nullopt);
  EXPECT_EQ(joiner.add("1,100"), std::nullopt);
  EXPECT_EQ(joiner.add("0\r\n"), std::optional<std::string>("haptic_rx,1,1000\r\n"));
}

TEST(LineJoiner, NextLineStartsCleanAfterJoinedOne) {
  LineJoiner joiner;
  EXPECT_EQ(joiner.add("a,"), std::nullopt);
  EXPECT_EQ(joiner.add("1\n"), std::optional<std::string>("a,1\n"));
  EXPECT_EQ(joiner.add("b,2\n"), std::optional<std::string>("b,2\n"));
}

TEST(LineJoiner, EmptyReadInMiddleKeepsPiece) {
  LineJoiner joiner;
  EXPECT_EQ(joiner.add("ok,"), std::nullopt);
  EXPECT_EQ(joiner.add(""), std::nullopt);
  EXPECT_EQ(joiner.add("x\n"), std::optional<std::string>("ok,x\n"));
}

TEST(LineJoiner, AddBytesSplitsMultipleLinesAndKeepsRemainder) {
  LineJoiner joiner;
  EXPECT_EQ(joiner.add_bytes("a,1\nb,2\r\nc,"), (std::vector<std::string>{"a,1\n", "b,2\r\n"}));
  EXPECT_EQ(joiner.add_bytes("3\n"), (std::vector<std::string>{"c,3\n"}));
}

TEST(LineJoiner, DecodeUtf8ReplacesInvalidBytes) {
  EXPECT_EQ(decode_utf8_replace("rx,1,100\n"), "rx,1,100\n");
  EXPECT_EQ(decode_utf8_replace(std::string("a\xff" "b")), std::string("a\xEF\xBF\xBD" "b"));
  EXPECT_EQ(decode_utf8_replace(std::string("\xE2\x82")), std::string("\xEF\xBF\xBD"));
}

}  // namespace
}  // namespace ondos::glove_controller
