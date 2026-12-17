// Unit tests of the Recorder (E-R5) and the E-T7 checks (fixtures/E-T7) against the C++ class. The checks of E-T7
// that need the broker and two processes (a real cs_app connection) are the C++ runner's (#336).
#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "ondos/recording.h"
#include "recorder_test_support.h"

namespace ondos::control_station {
namespace {

constexpr double kBaseTimeS = 1'800'000'000.0;
constexpr char kGameId[] = "20261223-100000";
constexpr char kOtherGameId[] = "20261223-100500";

class RecorderRules : public RecorderTest {
 protected:
  // A game that is ready, with the recorder running.
  void open_game(const std::string& game_id = kGameId) {
    make_recorder();
    deliver("game/state", game_state("ready", game_id, kBaseTimeS), kBaseTimeS);
  }
};

TEST_F(RecorderRules, NothingIsWrittenBeforeAGameIsReady) {
  make_recorder();
  deliver("vision/ball", ball(1.0, kBaseTimeS), kBaseTimeS);
  deliver("game/state", game_state("playing", kGameId, kBaseTimeS + 1), kBaseTimeS + 1);
  EXPECT_FALSE(recorder_->is_recording());
  EXPECT_FALSE(std::filesystem::exists(settings_.recording_folder));
}

TEST_F(RecorderRules, ReadyOpensTheFileOfTheGameWithItsHeaderAndTheReadyMessage) {
  settings_.git_commit = "0123456789abcdef0123456789abcdef01234567";
  open_game();

  const std::vector<Json> lines = read_json_lines(recording_path(std::string(kGameId) + ".jsonl"));
  ASSERT_EQ(lines.size(), 2U);
  EXPECT_EQ(lines[0], (Json{{"type", "header"},
                            {"format_version", 1},
                            {"game_id", kGameId},
                            {"maze_id", "demo"},
                            {"mode", "glove"},
                            {"start_time_s", kBaseTimeS},
                            {"git_commit", "0123456789abcdef0123456789abcdef01234567"}}));
  EXPECT_EQ(lines[1].at("topic"), "game/state");
  EXPECT_EQ(lines[1].at("msg").at("state"), "ready");
}

TEST_F(RecorderRules, TheHeaderHasANullCommitWhenGitCouldNotBeRead) {
  open_game();
  const std::vector<Json> lines = read_json_lines(recording_path(std::string(kGameId) + ".jsonl"));
  EXPECT_TRUE(lines.at(0).at("git_commit").is_null());
}

TEST_F(RecorderRules, TheFileIsReadableAsSoonAsItIsOpen) {
  open_game();
  EXPECT_NO_THROW(read_recording(recording_path(std::string(kGameId) + ".jsonl")));
}

TEST_F(RecorderRules, TheBusIsAskedForTheRetainedMessagesAgainWhenAFileOpens) {
  open_game();
  EXPECT_EQ(resubscribe_count_, 1);
  deliver("vision/ball", ball(1.0, kBaseTimeS + 1), kBaseTimeS + 1);
  EXPECT_EQ(resubscribe_count_, 1);
}

TEST_F(RecorderRules, TheRetainedMazeDataComesFirstAfterTheHeader) {
  make_recorder();
  deliver("game/variables_spec", with_envelope(Json{{"variables", Json::array()}}, "game/variables_spec", kBaseTimeS),
          kBaseTimeS);
  deliver("plan/distance_map",
          with_envelope(Json{{"maze_id", "demo"}, {"rows", 2}, {"cols", 2}}, "plan/distance_map", kBaseTimeS + 0.1),
          kBaseTimeS + 0.1);
  deliver("vision/maze", maze("demo", kBaseTimeS + 0.2), kBaseTimeS + 0.2);
  deliver("game/state", game_state("ready", kGameId, kBaseTimeS + 0.3), kBaseTimeS + 0.3);

  EXPECT_EQ(topics_of(recording_path(std::string(kGameId) + ".jsonl")),
            (std::vector<std::string>{"vision/maze", "plan/distance_map", "game/variables_spec", "game/state"}));
}

TEST_F(RecorderRules, TheRetainedLinesCarryTheTimeTheFileOpened) {
  make_recorder();
  deliver("vision/maze", maze("demo", kBaseTimeS), kBaseTimeS);
  deliver("game/state", game_state("ready", kGameId, kBaseTimeS + 5), kBaseTimeS + 5);

  const std::vector<Json> lines = read_json_lines(recording_path(std::string(kGameId) + ".jsonl"));
  EXPECT_EQ(lines.at(1).at("t_recv_s").get<double>(), kBaseTimeS + 5);
}

TEST_F(RecorderRules, AMazeOfAnotherMazeIdIsNotInTheSnapshot) {
  make_recorder();
  deliver("vision/maze", maze("old_maze", kBaseTimeS), kBaseTimeS);
  deliver("game/state", game_state("ready", kGameId, kBaseTimeS + 1), kBaseTimeS + 1);

  EXPECT_EQ(topics_of(recording_path(std::string(kGameId) + ".jsonl")), (std::vector<std::string>{"game/state"}));
}

TEST_F(RecorderRules, ARetainedMessageDeliveredAgainIsNotWrittenTwice) {
  make_recorder();
  const Json maze_message = maze("demo", kBaseTimeS);
  deliver("vision/maze", maze_message, kBaseTimeS);
  deliver("game/state", game_state("ready", kGameId, kBaseTimeS + 1), kBaseTimeS + 1);
  deliver("vision/maze", maze_message, kBaseTimeS + 1.1);  // what the broker sends after the new subscription

  EXPECT_EQ(topics_of(recording_path(std::string(kGameId) + ".jsonl")),
            (std::vector<std::string>{"vision/maze", "game/state"}));
}

TEST_F(RecorderRules, ANewMazeDuringTheGameIsRecordedWhenItArrives) {
  make_recorder();
  deliver("vision/maze", maze("demo", kBaseTimeS), kBaseTimeS);
  deliver("game/state", game_state("ready", kGameId, kBaseTimeS + 1), kBaseTimeS + 1);
  deliver("vision/maze", maze("demo", kBaseTimeS + 2), kBaseTimeS + 2);

  EXPECT_EQ(topics_of(recording_path(std::string(kGameId) + ".jsonl")),
            (std::vector<std::string>{"vision/maze", "game/state", "vision/maze"}));
}

TEST_F(RecorderRules, LiveMessagesAreWrittenAsTheyArriveAndReadableAtOnce) {
  open_game();
  deliver("vision/ball", ball(1.0, kBaseTimeS + 1), kBaseTimeS + 1);
  EXPECT_EQ(topics_of(recording_path(std::string(kGameId) + ".jsonl")),
            (std::vector<std::string>{"game/state", "vision/ball"}));  // while the Recorder is still running
}

TEST_F(RecorderRules, AFileIsNeverOverwritten) {
  open_game();
  deliver("game/state", game_state("setup", kGameId, kBaseTimeS + 1), kBaseTimeS + 1);
  deliver("game/state", game_state("ready", kGameId, kBaseTimeS + 2), kBaseTimeS + 2);

  EXPECT_TRUE(std::filesystem::exists(recording_path(std::string(kGameId) + ".jsonl")));
  EXPECT_TRUE(std::filesystem::exists(recording_path(std::string(kGameId) + "-2.jsonl")));
}

TEST_F(RecorderRules, TheSameReadyMessageAgainDoesNotOpenASecondFile) {
  open_game();
  deliver("game/state", game_state("ready", kGameId, kBaseTimeS + 0.1), kBaseTimeS + 0.1);
  EXPECT_FALSE(std::filesystem::exists(recording_path(std::string(kGameId) + "-2.jsonl")));
}

TEST_F(RecorderRules, AReadyMessageWithoutAGameIdOpensNothing) {
  make_recorder();
  Json message = game_state("ready", "", kBaseTimeS);
  message["game_id"] = nullptr;
  deliver("game/state", message, kBaseTimeS);
  EXPECT_FALSE(recorder_->is_recording());
}

TEST_F(RecorderRules, ANewGameClosesTheFileOfTheLastOneEvenDuringItsTail) {
  open_game();
  deliver("game/state", game_state("finished", kGameId, kBaseTimeS + 1), kBaseTimeS + 1);
  deliver("game/state", game_state("ready", kOtherGameId, kBaseTimeS + 1.5), kBaseTimeS + 1.5);
  deliver("vision/ball", ball(1.0, kBaseTimeS + 2), kBaseTimeS + 2);

  EXPECT_EQ(topics_of(recording_path(std::string(kGameId) + ".jsonl")),
            (std::vector<std::string>{"game/state", "game/state"}));
  EXPECT_EQ(topics_of(recording_path(std::string(kOtherGameId) + ".jsonl")),
            (std::vector<std::string>{"game/state", "vision/ball"}));
}

// ---- the tail after the game

TEST_F(RecorderRules, TheFileStaysOpenForTheTailAfterFinishedAndThenCloses) {
  open_game();
  deliver("game/state", game_state("finished", kGameId, kBaseTimeS + 10), kBaseTimeS + 10);
  deliver("vision/ball", ball(1.0, kBaseTimeS + 11), kBaseTimeS + 11);

  clock_s_ = kBaseTimeS + 11.9;
  recorder_->tick();
  EXPECT_TRUE(recorder_->is_recording());
  clock_s_ = kBaseTimeS + 12;
  recorder_->tick();
  EXPECT_FALSE(recorder_->is_recording());

  EXPECT_EQ(topics_of(recording_path(std::string(kGameId) + ".jsonl")),
            (std::vector<std::string>{"game/state", "game/state", "vision/ball"}));
}

TEST_F(RecorderRules, NothingIsWrittenAfterTheFileClosed) {
  open_game();
  deliver("game/state", game_state("finished", kGameId, kBaseTimeS + 1), kBaseTimeS + 1);
  clock_s_ = kBaseTimeS + 3;
  recorder_->tick();
  deliver("vision/ball", ball(1.0, kBaseTimeS + 4), kBaseTimeS + 4);

  EXPECT_EQ(topics_of(recording_path(std::string(kGameId) + ".jsonl")),
            (std::vector<std::string>{"game/state", "game/state"}));
}

TEST_F(RecorderRules, AnEmergencyStopStartsTheTailToo) {
  open_game();
  deliver("game/state", game_state("e_stop", kGameId, kBaseTimeS + 1), kBaseTimeS + 1);
  clock_s_ = kBaseTimeS + 3;
  recorder_->tick();
  EXPECT_FALSE(recorder_->is_recording());
}

TEST_F(RecorderRules, PlayingAgainBeforeTheTailEndsCancelsIt) {
  open_game();
  deliver("game/state", game_state("e_stop", kGameId, kBaseTimeS + 1), kBaseTimeS + 1);
  deliver("game/state", game_state("playing", kGameId, kBaseTimeS + 1.5), kBaseTimeS + 1.5);
  clock_s_ = kBaseTimeS + 10;
  recorder_->tick();
  EXPECT_TRUE(recorder_->is_recording());
}

TEST_F(RecorderRules, AStateOfAnotherGameDoesNotMoveTheTail) {
  open_game();
  deliver("game/state", game_state("finished", kOtherGameId, kBaseTimeS + 1), kBaseTimeS + 1);
  clock_s_ = kBaseTimeS + 10;
  recorder_->tick();
  EXPECT_TRUE(recorder_->is_recording());
}

TEST_F(RecorderRules, SetupBeforePlayingClosesTheFileAtOnce) {
  open_game();
  deliver("game/state", game_state("setup", kGameId, kBaseTimeS + 1), kBaseTimeS + 1);
  EXPECT_FALSE(recorder_->is_recording());
  EXPECT_EQ(topics_of(recording_path(std::string(kGameId) + ".jsonl")), (std::vector<std::string>{"game/state"}));
}

TEST_F(RecorderRules, SetupDuringTheTailKeepsTheTailButTakesNothingNew) {
  open_game();
  deliver("game/state", game_state("finished", kGameId, kBaseTimeS + 1), kBaseTimeS + 1);
  deliver("game/state", game_state("setup", kGameId, kBaseTimeS + 1.2), kBaseTimeS + 1.2);
  deliver("vision/ball", ball(1.0, kBaseTimeS + 1.3), kBaseTimeS + 1.3);
  EXPECT_TRUE(recorder_->is_recording());

  clock_s_ = kBaseTimeS + 3;
  recorder_->tick();
  EXPECT_FALSE(recorder_->is_recording());
  EXPECT_EQ(topics_of(recording_path(std::string(kGameId) + ".jsonl")),
            (std::vector<std::string>{"game/state", "game/state"}));
}

TEST_F(RecorderRules, TickDoesNothingWhileTheGameRuns) {
  open_game();
  clock_s_ = kBaseTimeS + 100;
  recorder_->tick();
  EXPECT_TRUE(recorder_->is_recording());
}

// ---- the recording variables (IF-07, key cs)

Json variable(const std::string& name, const Json& value) { return Json{{"name", name}, {"value", value}}; }

TEST_F(RecorderRules, TheTailFollowsRecordingTailSFromTheVariablesSpec) {
  make_recorder();
  deliver("cs/variables_spec",
          Json{{"variables", Json::array({variable("recording_tail_s", 5)})}, {"timestamp_s", kBaseTimeS}},
          kBaseTimeS);
  deliver("game/state", game_state("ready", kGameId, kBaseTimeS + 1), kBaseTimeS + 1);
  deliver("game/state", game_state("finished", kGameId, kBaseTimeS + 2), kBaseTimeS + 2);

  clock_s_ = kBaseTimeS + 6.9;
  recorder_->tick();
  EXPECT_TRUE(recorder_->is_recording());
  clock_s_ = kBaseTimeS + 7;
  recorder_->tick();
  EXPECT_FALSE(recorder_->is_recording());
}

TEST_F(RecorderRules, TheRecordingFolderFollowsAChangeOfTheVariable) {
  make_recorder();
  const std::filesystem::path other_folder = folder_ / "other";
  deliver("cs/variables/cs", Json{{"recording_folder", other_folder.u8string()}}, kBaseTimeS);
  deliver("game/state", game_state("ready", kGameId, kBaseTimeS + 1), kBaseTimeS + 1);

  EXPECT_TRUE(std::filesystem::exists(other_folder / (std::string(kGameId) + ".jsonl")));
  EXPECT_FALSE(std::filesystem::exists(settings_.recording_folder));
}

TEST_F(RecorderRules, ATailChangedDuringAGameAppliesToTheNextGame) {
  open_game();
  deliver("cs/variables/cs", Json{{"recording_tail_s", 10}}, kBaseTimeS + 1);
  deliver("game/state", game_state("finished", kGameId, kBaseTimeS + 2), kBaseTimeS + 2);
  clock_s_ = kBaseTimeS + 4;
  recorder_->tick();
  EXPECT_FALSE(recorder_->is_recording());  // closed after the 2 s the file opened with

  deliver("game/state", game_state("ready", kOtherGameId, kBaseTimeS + 5), kBaseTimeS + 5);
  deliver("game/state", game_state("finished", kOtherGameId, kBaseTimeS + 6), kBaseTimeS + 6);
  clock_s_ = kBaseTimeS + 8;
  recorder_->tick();
  EXPECT_TRUE(recorder_->is_recording());  // the new tail is 10 s
}

TEST_F(RecorderRules, ValuesThatAreNotValidAreIgnored) {
  make_recorder();
  deliver("cs/variables/cs", Json{{"recording_tail_s", -1}, {"recording_folder", ""}}, kBaseTimeS);
  deliver("cs/variables/cs", Json{{"recording_tail_s", "long"}, {"recording_folder", 3}}, kBaseTimeS);
  deliver("cs/variables/cs", Json{{"plot_window_s", 1}}, kBaseTimeS);
  deliver("game/state", game_state("ready", kGameId, kBaseTimeS + 1), kBaseTimeS + 1);
  deliver("game/state", game_state("finished", kGameId, kBaseTimeS + 2), kBaseTimeS + 2);

  clock_s_ = kBaseTimeS + 4;
  recorder_->tick();
  EXPECT_FALSE(recorder_->is_recording());  // still the default tail of 2 s
  EXPECT_TRUE(std::filesystem::exists(recording_path(std::string(kGameId) + ".jsonl")));
}

// ---- errors

TEST_F(RecorderRules, AFileThatCannotBeCreatedThrows) {
  const std::filesystem::path not_a_folder = folder_ / "file";
  std::ofstream(not_a_folder) << "x";
  settings_.recording_folder = not_a_folder;
  make_recorder();
  EXPECT_THROW(deliver("game/state", game_state("ready", kGameId, kBaseTimeS), kBaseTimeS), std::runtime_error);
}

TEST_F(RecorderRules, CloseFileWithoutAFileDoesNothing) {
  make_recorder();
  EXPECT_NO_THROW(recorder_->close_file());
  EXPECT_FALSE(recorder_->is_recording());
}

TEST_F(RecorderRules, OpenFileNeedsTheReadyMessageOfThatGame) {
  make_recorder();
  recorder_->open_file(kGameId);
  EXPECT_FALSE(recorder_->is_recording());
}

// ---- E-T7: two games, two files, the second keeps growing after the app closes

class RecorderET7 : public RecorderTest {
 protected:
  // The fixture publisher adds the envelope and plays the line t_s seconds after the start of the test.
  void play(const std::filesystem::path& file, double started_at_s) {
    for (const FixtureLine& line : read_fixture(file)) {
      const double at_s = started_at_s + line.t_s;
      deliver(line.topic, line.message.is_object() ? with_envelope(line.message, line.topic, at_s) : line.message,
              at_s);
    }
  }

  std::vector<std::filesystem::path> recording_files() const {
    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::directory_iterator(settings_.recording_folder)) {
      files.push_back(entry.path());
    }
    std::sort(files.begin(), files.end());
    return files;
  }

  static std::vector<std::string> game_ids_of(const std::vector<FixtureLine>& lines) {
    std::vector<std::string> game_ids;
    for (const FixtureLine& line : lines) {
      if (line.topic != "game/state" || line.message.at("state") != "ready") {
        continue;
      }
      game_ids.push_back(line.message.at("game_id").get<std::string>());
    }
    return game_ids;
  }
};

TEST_F(RecorderET7, OneFileForEachGameEachStartingWithAValidHeaderAndTheMazeData) {
  make_recorder();
  play(std::filesystem::path(ONDOS_E_T7_FIXTURE_DIR) / "input.jsonl", kBaseTimeS);

  const std::vector<std::string> game_ids = game_ids_of(read_fixture(std::filesystem::path(ONDOS_E_T7_FIXTURE_DIR) / "input.jsonl"));
  ASSERT_EQ(game_ids.size(), 2U);
  std::vector<std::filesystem::path> expected_files;
  for (const std::string& game_id : game_ids) {
    expected_files.push_back(recording_path(game_id + ".jsonl"));
  }
  std::sort(expected_files.begin(), expected_files.end());
  EXPECT_EQ(recording_files(), expected_files);

  for (const std::string& game_id : game_ids) {
    const Recording recording = read_recording(recording_path(game_id + ".jsonl"));
    EXPECT_EQ(recording.header.game_id, game_id);
    ASSERT_GT(recording.lines.size(), 0U);
    EXPECT_EQ(recording.lines.front().topic, "vision/maze");
  }
}

TEST_F(RecorderET7, TheSecondFileKeepsGrowingAfterTheAppDisconnects) {
  make_recorder();
  const std::filesystem::path fixture_dir(ONDOS_E_T7_FIXTURE_DIR);
  play(fixture_dir / "input.jsonl", kBaseTimeS);
  const std::vector<std::string> game_ids = game_ids_of(read_fixture(fixture_dir / "input.jsonl"));
  const std::filesystem::path second_file = recording_path(game_ids.at(1) + ".jsonl");
  const std::size_t rows_before_app_close = read_recording(second_file).lines.size();

  deliver("sys/online/cs_app", Json(false), kBaseTimeS + 1);
  play(fixture_dir / "after_app_close.jsonl", kBaseTimeS + 1);

  const std::vector<FixtureLine> expected = read_fixture(fixture_dir / "after_app_close.jsonl");
  const Recording recording = read_recording(second_file);
  ASSERT_GT(recording.lines.size(), rows_before_app_close);
  std::vector<double> recorded_x_mm;
  for (std::size_t i = rows_before_app_close; i < recording.lines.size(); ++i) {
    if (recording.lines[i].topic == "vision/ball") {
      recorded_x_mm.push_back(recording.lines[i].message.at("x_mm").get<double>());
    }
  }
  std::vector<double> expected_x_mm;
  for (const FixtureLine& line : expected) {
    if (line.topic == "vision/ball") {
      expected_x_mm.push_back(line.message.at("x_mm").get<double>());
    }
  }
  ASSERT_FALSE(expected_x_mm.empty());
  EXPECT_EQ(recorded_x_mm, expected_x_mm);
}

}  // namespace
}  // namespace ondos::control_station
