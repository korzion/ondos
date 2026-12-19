// IF-09 recording and fixture files: reading, writing and the error texts. Expected values are written out by hand.
#include <gtest/gtest.h>

#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

#include "ondos/recording.h"
#include "ondos/recording_writer.h"
#include "recording_test_support.h"

namespace ondos {
namespace {

namespace fs = std::filesystem;

constexpr char kHeaderText[] =
    R"({"type":"header","format_version":1,"game_id":"20261204-120000","maze_id":"demo","mode":"simple",)"
    R"("start_time_s":1764849600.0,"git_commit":null})";
constexpr char kBallLineText[] =
    R"({"t_recv_s":1764849600.5,"topic":"vision/ball","msg":{"timestamp_s":1764849600.5,"seq":1,"version":1,"writer":"vision"}})";
// The same line as the writer writes it: the keys of msg come out in alphabetical order.
constexpr char kBallLineWritten[] =
    R"({"t_recv_s":1764849600.5,"topic":"vision/ball","msg":{"seq":1,"timestamp_s":1764849600.5,"version":1,"writer":"vision"}})";

RecordingHeader demo_header() {
  RecordingHeader header;
  header.game_id = "20261204-120000";
  header.maze_id = "demo";
  header.mode = "simple";
  header.start_time_s = 1764849600.0;
  return header;
}

RecordingLine ball_line(double t_recv_s, int seq) {
  RecordingLine line;
  line.t_recv_s = t_recv_s;
  line.topic = "vision/ball";
  line.message = Json{{"timestamp_s", t_recv_s}, {"seq", seq}, {"version", 1}, {"writer", "vision"}};
  return line;
}

// ---- reading a recording

TEST_F(RecordingFiles, ReadsTheHeaderAndTheLines) {
  const fs::path path = write_text("g.jsonl", std::string(kHeaderText) + "\n" + kBallLineText + "\n");
  const Recording recording = read_recording(path);

  EXPECT_EQ(recording.header.format_version, 1);
  EXPECT_EQ(recording.header.game_id, "20261204-120000");
  EXPECT_EQ(recording.header.maze_id, "demo");
  EXPECT_EQ(recording.header.mode, "simple");
  EXPECT_DOUBLE_EQ(recording.header.start_time_s, 1764849600.0);
  EXPECT_FALSE(recording.header.git_commit.has_value());

  ASSERT_EQ(recording.lines.size(), 1u);
  EXPECT_DOUBLE_EQ(recording.lines[0].t_recv_s, 1764849600.5);
  EXPECT_EQ(recording.lines[0].topic, "vision/ball");
  EXPECT_EQ(recording.lines[0].message["seq"], 1);
  EXPECT_EQ(recording.lines[0].message["writer"], "vision");
}

TEST_F(RecordingFiles, TheLineNumberCountsTheHeaderAndBlankLines) {
  const Recording recording = read_recording(
      write_text("g.jsonl", std::string(kHeaderText) + "\n" + kBallLineText + "\n\n" + kBallLineText + "\n"));
  ASSERT_EQ(recording.lines.size(), 2u);
  EXPECT_EQ(recording.lines[0].line_number, 2u);
  EXPECT_EQ(recording.lines[1].line_number, 4u);
}

TEST_F(RecordingFiles, TheReaderGoesOnAfterADamagedLine) {
  RecordingReader reader(write_text(
      "g.jsonl", std::string(kHeaderText) + "\n" + kBallLineText + "\n{\"t_recv_s\":\n\n" + kBallLineText + "\n{\"t_"));
  EXPECT_EQ(reader.header().game_id, "20261204-120000");
  EXPECT_EQ(reader.next()->line_number, 2u);
  EXPECT_THROW(reader.next(), std::runtime_error);
  EXPECT_EQ(reader.line_number(), 3u);
  EXPECT_EQ(reader.next()->line_number, 5u);
  EXPECT_THROW(reader.next(), std::runtime_error);  // the end of a file whose Recorder was killed
  EXPECT_FALSE(reader.next().has_value());
}

TEST_F(RecordingFiles, AGitCommitStringIsKept) {
  const std::string header = R"({"type":"header","format_version":1,"game_id":"20261204-120000","maze_id":"demo",)"
                             R"("mode":"ai","start_time_s":1,"git_commit":"b06277004c48"})";
  const Recording recording = read_recording(write_text("g.jsonl", header + "\n"));
  EXPECT_EQ(recording.header.git_commit, "b06277004c48");
  EXPECT_EQ(recording.header.mode, "ai");
  EXPECT_TRUE(recording.lines.empty());
}

TEST_F(RecordingFiles, TheMessageOfALineCanBeAnyJsonValue) {
  // sys/online/<program> carries a bool (recording_line.schema.json).
  const std::string online = R"({"t_recv_s":1,"topic":"sys/online/vision","msg":true})";
  const std::string none = R"({"t_recv_s":2,"topic":"vision/ball","msg":null})";
  const Recording recording = read_recording(write_text("g.jsonl", std::string(kHeaderText) + "\n" + online + "\n" + none + "\n"));
  ASSERT_EQ(recording.lines.size(), 2u);
  EXPECT_EQ(recording.lines[0].message, Json(true));
  EXPECT_TRUE(recording.lines[1].message.is_null());
}

TEST_F(RecordingFiles, BlankLinesWindowsLineEndingsAndAMissingLastNewlineAreFine) {
  const std::string text = std::string(kHeaderText) + "\r\n\r\n  \r\n" + kBallLineText;
  const Recording recording = read_recording(write_text("g.jsonl", text));
  EXPECT_EQ(recording.lines.size(), 1u);
}

TEST_F(RecordingFiles, TextOutsideAsciiSurvives) {
  const std::string header = R"({"type":"header","format_version":1,"game_id":"20261204-120000","maze_id":"labirent-ğ",)"
                             R"("mode":"glove","start_time_s":1,"git_commit":null})";
  EXPECT_EQ(read_recording(write_text("g.jsonl", header + "\n")).header.maze_id, "labirent-ğ");
}

// ---- errors of a recording

TEST_F(RecordingFiles, ErrorsNameTheFileAndTheLine) {
  const std::string error = recording_error(std::string(kHeaderText) + "\n" + kBallLineText + "\n{oops\n");
  EXPECT_NE(error.find("r.jsonl:3: "), std::string::npos) << error;
  EXPECT_NE(error.find("not valid JSON"), std::string::npos) << error;
}

TEST_F(RecordingFiles, BlankLinesStillCountForTheLineNumber) {
  const std::string error = recording_error(std::string(kHeaderText) + "\n\n\n{oops\n");
  EXPECT_NE(error.find("r.jsonl:4: "), std::string::npos) << error;
}

TEST_F(RecordingFiles, AnEmptyFileIsNotARecording) {
  EXPECT_NE(recording_error("").find("empty recording file"), std::string::npos);
  EXPECT_NE(recording_error("\n  \n").find("empty recording file"), std::string::npos);
}

TEST_F(RecordingFiles, AMissingFileIsAnError) {
  EXPECT_THROW(read_recording(folder_ / "none.jsonl"), std::runtime_error);
  EXPECT_THROW(read_fixture(folder_ / "none.jsonl"), std::runtime_error);
}

TEST_F(RecordingFiles, TheFirstLineMustBeTheHeader) {
  EXPECT_NE(recording_error(std::string(kBallLineText) + "\n").find("r.jsonl:1: first line is not a recording header"),
            std::string::npos);
  EXPECT_NE(recording_error("[1,2]\n").find("first line is not a recording header"), std::string::npos);
}

TEST_F(RecordingFiles, ASecondHeaderIsNotALine) {
  EXPECT_NE(recording_error(std::string(kHeaderText) + "\n" + kHeaderText + "\n").find("r.jsonl:2: "), std::string::npos);
}

struct BadHeader {
  const char* what;
  const char* header;
  const char* expected_error;
};

TEST_F(RecordingFiles, ABadHeaderIsRefusedAndNamesTheProblem) {
  const BadHeader cases[] = {
      {"no git_commit",
       R"({"type":"header","format_version":1,"game_id":"20261204-120000","maze_id":"d","mode":"ai","start_time_s":1})",
       "missing field \"git_commit\""},
      {"extra field",
       R"({"type":"header","format_version":1,"game_id":"20261204-120000","maze_id":"d","mode":"ai","start_time_s":1,"git_commit":null,"extra":1})",
       "unexpected field \"extra\""},
      {"mode",
       R"({"type":"header","format_version":1,"game_id":"20261204-120000","maze_id":"d","mode":"manual","start_time_s":1,"git_commit":null})",
       "mode"},
      {"game_id",
       R"({"type":"header","format_version":1,"game_id":"2026-12-04","maze_id":"d","mode":"ai","start_time_s":1,"git_commit":null})",
       "game_id"},
      {"format_version",
       R"({"type":"header","format_version":2,"game_id":"20261204-120000","maze_id":"d","mode":"ai","start_time_s":1,"git_commit":null})",
       "format_version"},
      {"start_time_s",
       R"({"type":"header","format_version":1,"game_id":"20261204-120000","maze_id":"d","mode":"ai","start_time_s":"1","git_commit":null})",
       "start_time_s"},
      {"git_commit",
       R"({"type":"header","format_version":1,"game_id":"20261204-120000","maze_id":"d","mode":"ai","start_time_s":1,"git_commit":7})",
       "git_commit"},
  };
  for (const BadHeader& bad : cases) {
    const std::string error = recording_error(std::string(bad.header) + "\n");
    EXPECT_NE(error.find("r.jsonl:1: "), std::string::npos) << bad.what << ": " << error;
    EXPECT_NE(error.find(bad.expected_error), std::string::npos) << bad.what << ": " << error;
  }
}

TEST_F(RecordingFiles, ABadLineIsRefusedAndNamesTheProblem) {
  const std::string header = std::string(kHeaderText) + "\n";
  EXPECT_NE(recording_error(header + R"({"t_recv_s":1,"msg":{}})" + "\n").find("missing field \"topic\""), std::string::npos);
  EXPECT_NE(recording_error(header + R"({"t_recv_s":1,"topic":"vision/ball"})" + "\n").find("missing field \"msg\""),
            std::string::npos);
  EXPECT_NE(recording_error(header + R"({"topic":"vision/ball","msg":{}})" + "\n").find("missing field \"t_recv_s\""),
            std::string::npos);
  EXPECT_NE(recording_error(header + R"({"t_recv_s":1,"topic":"vision/ball","msg":{},"x":1})" + "\n").find("unexpected field \"x\""),
            std::string::npos);
  EXPECT_NE(recording_error(header + R"({"t_recv_s":"1","topic":"vision/ball","msg":{}})" + "\n").find("t_recv_s"),
            std::string::npos);
  EXPECT_NE(recording_error(header + R"({"t_recv_s":true,"topic":"vision/ball","msg":{}})" + "\n").find("t_recv_s"),
            std::string::npos);
  EXPECT_NE(recording_error(header + R"({"t_recv_s":1,"topic":3,"msg":{}})" + "\n").find("\"topic\" is not a string"),
            std::string::npos);
  EXPECT_NE(recording_error(header + "[1,2]\n").find("not a JSON object"), std::string::npos);
}

TEST_F(RecordingFiles, ARecordingKeepsATopicThatIsNotInTheTable) {
  // Only the fixture files name topics of the table; a recording is what the Recorder saw.
  const Recording recording =
      read_recording(write_text("g.jsonl", std::string(kHeaderText) + "\n" + R"({"t_recv_s":1,"topic":"x/y","msg":{}})" + "\n"));
  EXPECT_EQ(recording.lines.at(0).topic, "x/y");
}

// ---- fixture files

TEST_F(RecordingFiles, AFixtureIsSortedByTimeAndEqualTimesKeepTheFileOrder) {
  const std::string text = R"({"t_s":2.0,"topic":"vision/ball","msg":{"x_mm":1}})" "\n"
                           R"({"t_s":1.0,"topic":"vision/maze","msg":{}})" "\n"
                           R"({"t_s":0.1,"topic":"vision/ball","msg":{"x_mm":2}})" "\n"
                           R"({"t_s":1.0,"topic":"vision/ball","msg":{"x_mm":3}})" "\n";
  const std::vector<FixtureLine> lines = read_fixture(write_text("f.jsonl", text));

  ASSERT_EQ(lines.size(), 4u);
  EXPECT_DOUBLE_EQ(lines[0].t_s, 0.1);
  EXPECT_EQ(lines[1].topic, "vision/maze");  // t_s 1.0, first in the file
  EXPECT_EQ(lines[2].message["x_mm"], 3);    // t_s 1.0, later in the file
  EXPECT_DOUBLE_EQ(lines[3].t_s, 2.0);
}

TEST_F(RecordingFiles, AFixtureMessageMayLeaveOutTheEnvelopeOrKeepIt) {
  const std::string text = R"({"t_s":0,"topic":"vision/ball","msg":{"x_mm":1}})" "\n"
                           R"({"t_s":1,"topic":"vision/ball","msg":{"writer":"replay","x_mm":1}})" "\n";
  const std::vector<FixtureLine> lines = read_fixture(write_text("f.jsonl", text));
  ASSERT_EQ(lines.size(), 2u);
  EXPECT_FALSE(lines[0].message.contains("writer"));
  EXPECT_EQ(lines[1].message["writer"], "replay");
}

TEST_F(RecordingFiles, AFixtureMayUseATopicOfAFamily) {
  EXPECT_EQ(fixture_error(R"({"t_s":0,"topic":"cs/variables/vision","msg":{}})" "\n"), "");
}

TEST_F(RecordingFiles, AnEmptyFixtureHasNoLines) {
  EXPECT_TRUE(read_fixture(write_text("f.jsonl", "\n")).empty());
}

TEST_F(RecordingFiles, AFixtureLineThatBreaksTheSchemaIsRefused) {
  EXPECT_NE(fixture_error(R"({"t_s":-0.1,"topic":"vision/ball","msg":{}})" "\n").find("f.jsonl:1: t_s is below 0"),
            std::string::npos);
  EXPECT_NE(fixture_error(R"({"t_s":0,"topic":"not/a/topic","msg":{}})" "\n").find("unknown topic \"not/a/topic\""),
            std::string::npos);
  EXPECT_NE(fixture_error(R"({"topic":"vision/ball","msg":{}})" "\n").find("missing field \"t_s\""), std::string::npos);
  EXPECT_NE(fixture_error(R"({"t_s":0,"topic":"vision/ball"})" "\n").find("missing field \"msg\""), std::string::npos);
  EXPECT_NE(fixture_error(R"({"t_s":"0","topic":"vision/ball","msg":{}})" "\n").find("t_s"), std::string::npos);
  EXPECT_NE(fixture_error(R"({"t_s":0,"topic":"vision/ball","msg":{},"x":1})" "\n").find("unexpected field \"x\""),
            std::string::npos);
}

TEST_F(RecordingFiles, TheLineOfABadFixtureLineIsNamed) {
  const std::string text = R"({"t_s":0,"topic":"vision/ball","msg":{}})" "\n"
                           R"({"t_s":0,"topic":"not/a/topic","msg":{}})" "\n";
  EXPECT_NE(fixture_error(text).find("f.jsonl:2: "), std::string::npos);
}

// ---- writing

TEST_F(RecordingFiles, TheWriterStartsWithTheHeaderLine) {
  const fs::path path = folder_ / "20261204-120000.jsonl";
  {
    RecordingWriter writer(path, demo_header());
    EXPECT_EQ(writer.path(), path);
  }
  EXPECT_EQ(read_text(path), std::string(kHeaderText) + "\n");
}

TEST_F(RecordingFiles, TheWriterWritesOneLinePerMessageWithoutCarriageReturns) {
  const fs::path path = folder_ / "g.jsonl";
  {
    RecordingWriter writer(path, demo_header());
    writer.write(ball_line(1764849600.5, 1));
  }
  const std::string text = read_text(path);
  EXPECT_EQ(text, std::string(kHeaderText) + "\n" + kBallLineWritten + "\n");
  EXPECT_EQ(text.find('\r'), std::string::npos);
}

TEST_F(RecordingFiles, AGitCommitIsWrittenAsAString) {
  RecordingHeader header = demo_header();
  header.git_commit = "b06277004c48";
  const fs::path path = folder_ / "g.jsonl";
  { RecordingWriter writer(path, header); }
  EXPECT_NE(read_text(path).find(R"("git_commit":"b06277004c48"})"), std::string::npos);
}

TEST_F(RecordingFiles, WhatTheWriterWritesTheReaderReadsBack) {
  RecordingHeader header = demo_header();
  header.maze_id = "labirent-ğ";
  header.git_commit = "b06277004c48";
  RecordingLine online;
  online.t_recv_s = 1764849600.25;
  online.topic = "sys/online/vision";
  online.message = Json(true);
  RecordingLine nested = ball_line(1797357106.4220688, 7);
  nested.message["cell"] = Json{{"row", 1}, {"col", 2}};
  nested.message["name"] = "Çağrı";

  const fs::path path = folder_ / "g.jsonl";
  {
    RecordingWriter writer(path, header);
    writer.write(online);
    writer.write(nested);
  }
  const Recording recording = read_recording(path);

  EXPECT_EQ(recording.header.maze_id, "labirent-ğ");
  EXPECT_EQ(recording.header.git_commit, "b06277004c48");
  ASSERT_EQ(recording.lines.size(), 2u);
  EXPECT_EQ(recording.lines[0].message, Json(true));
  EXPECT_EQ(recording.lines[1].t_recv_s, 1797357106.4220688);  // a double comes back exactly
  EXPECT_EQ(recording.lines[1].message, nested.message);
}

TEST_F(RecordingFiles, FlushMakesTheLinesVisibleWhileTheWriterIsOpen) {
  const fs::path path = folder_ / "g.jsonl";
  RecordingWriter writer(path, demo_header());
  writer.write(ball_line(1764849600.5, 1));
  writer.flush();
  EXPECT_EQ(read_text(path), std::string(kHeaderText) + "\n" + kBallLineWritten + "\n");
}

TEST_F(RecordingFiles, AnExistingRecordingIsNeverOverwritten) {
  const fs::path path = write_text("g.jsonl", "keep me\n");
  EXPECT_THROW(RecordingWriter(path, demo_header()), std::runtime_error);
  EXPECT_EQ(read_text(path), "keep me\n");
}

TEST_F(RecordingFiles, TheWriterMakesTheRecordingFolder) {
  const fs::path path = folder_ / "recordings" / "deeper" / "g.jsonl";
  { RecordingWriter writer(path, demo_header()); }
  EXPECT_TRUE(fs::exists(path));
}

TEST_F(RecordingFiles, TheWriterReportsAFileItCannotCreate) {
  const fs::path blocker = write_text("a_file", "x");
  EXPECT_THROW(RecordingWriter(blocker / "g.jsonl", demo_header()), std::exception);
}

// ---- file names

TEST_F(RecordingFiles, TheFileIsNamedAfterTheGameId) {
  EXPECT_EQ(RecordingWriter::free_path(folder_, "20261204-120000"), folder_ / "20261204-120000.jsonl");
}

TEST_F(RecordingFiles, ATakenNameGetsTheNextFreeNumber) {
  write_text("20261204-120000.jsonl", "");
  EXPECT_EQ(RecordingWriter::free_path(folder_, "20261204-120000"), folder_ / "20261204-120000-2.jsonl");
  write_text("20261204-120000-2.jsonl", "");
  EXPECT_EQ(RecordingWriter::free_path(folder_, "20261204-120000"), folder_ / "20261204-120000-3.jsonl");
}

TEST_F(RecordingFiles, AnotherGameDoesNotTakeTheName) {
  write_text("20261204-120001.jsonl", "");
  EXPECT_EQ(RecordingWriter::free_path(folder_, "20261204-120000"), folder_ / "20261204-120000.jsonl");
}

TEST_F(RecordingFiles, AFolderThatDoesNotExistYetHasFreeNames) {
  EXPECT_EQ(RecordingWriter::free_path(folder_ / "new", "20261204-120000"), folder_ / "new" / "20261204-120000.jsonl");
}

}  // namespace
}  // namespace ondos
