// Unit tests of session_log (#295), as the session-log tests of glove-controller/tests/test_bt2_bt3.py and
// test_bt1_session.py, and of fixed_text.
#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <string>
#include <vector>

#include "ondos/glove_controller/number_text.h"
#include "ondos/glove_controller/session_log.h"

namespace ondos::glove_controller {
namespace {

std::vector<std::string> texts_of(const std::vector<LogEntry>& entries) {
  std::vector<std::string> texts;
  for (const auto& entry : entries) {
    texts.push_back(entry.text);
  }
  return texts;
}

TEST(SessionLog, ALogLineRoundTrips) {
  const LogEntry entry{12.3456, "glove", "motor_on,3,4294967000"};
  EXPECT_EQ(format_entry(entry), "12.3456\tglove\tmotor_on,3,4294967000");
  EXPECT_EQ(parse_log(format_entry(entry)), std::vector<LogEntry>{entry});
}

TEST(SessionLog, AGarbledLogLineIsSkipped) {
  const std::string text = "1.0\tglove\tok\nnot a line\nabc\tglove\tx\n2.0\tprinter\tx\n3.0\tpc\tgameinfo off\n";
  EXPECT_EQ(texts_of(parse_log(text)), (std::vector<std::string>{"ok", "gameinfo off"}));
}

TEST(SessionLog, LinesAreReadInTheOrderOfTheirTimeAndLinesOfTheSameTimeKeepTheirOrder) {
  const std::string text = "2.0\tglove\tb\n1.0\treceiver\ta\n2.0\tpc\tc\n";
  EXPECT_EQ(texts_of(parse_log(text)), (std::vector<std::string>{"a", "b", "c"}));
}

TEST(SessionLog, TheTextKeepsItsTabsAndLosesTheSpacesAtItsEnds) {
  const auto entries = parse_log("0.5\tpc\t  case,1\tnote \r\n");
  ASSERT_EQ(entries.size(), 1U);
  EXPECT_EQ(entries[0].text, "case,1\tnote");
  EXPECT_DOUBLE_EQ(entries[0].t_s, 0.5);
}

TEST(SessionLog, TheGloveAndReceiverTextsAreSplitInTheOrderOfTheFile) {
  const std::vector<LogEntry> entries{{0.0, "pc", "b_t1_start"},
                                      {0.02, "receiver", "rx,2,100,0.00,0.00,1"},
                                      {0.01, "glove", "tx,1,50"},  // written later than a newer line: file order kept
                                      {0.03, "glove", "tx,2,70"},
                                      {0.05, "receiver", "rx,1,300,0.00,0.00,1"}};
  std::string text;
  for (const auto& entry : entries) {
    text += format_entry(entry) + "\n";
  }
  text += "garbled\n";
  const SourceTexts texts = split_by_source(text);
  EXPECT_EQ(texts.glove, (std::vector<std::string>{"tx,1,50", "tx,2,70"}));
  EXPECT_EQ(texts.receiver, (std::vector<std::string>{"rx,2,100,0.00,0.00,1", "rx,1,300,0.00,0.00,1"}));
}

TEST(FixedText, NumbersAreWrittenAsPythonWritesThem) {
  EXPECT_EQ(fixed_text(58.0, 0), "58");
  EXPECT_EQ(fixed_text(1.005, 2), "1.00");  // the binary value is below 1.005
  EXPECT_EQ(fixed_text(2.5, 0), "2");       // round half to even
  EXPECT_EQ(fixed_text(-0.001, 2, true), "-0.00");
  EXPECT_EQ(fixed_text(15.0, 2, true), "+15.00");
  const double nan = std::numeric_limits<double>::quiet_NaN();
  EXPECT_EQ(fixed_text(nan, 2, true), "+nan");
  EXPECT_EQ(fixed_text(-nan, 2), "nan");
  EXPECT_EQ(fixed_text(std::numeric_limits<double>::infinity(), 1, true), "+inf");
  EXPECT_EQ(fixed_text(-std::numeric_limits<double>::infinity(), 1), "-inf");
}

}  // namespace
}  // namespace ondos::glove_controller
