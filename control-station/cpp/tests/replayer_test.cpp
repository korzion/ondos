// The Replayer: times, pause, safe replay, invalid lines and the summary. Virtual time (ondos::shared_fakes).
#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

#include "ondos/clock.h"
#include "replay/replayer.h"
#include "replay_test_support.h"

namespace ondos::control_station {
namespace {

using std::chrono::milliseconds;

constexpr double kStartDelayS = 0.3;       // sys/online/replay = true comes this long before the first line
constexpr double kTimeToleranceS = 0.002;  // timers have whole milliseconds
constexpr double kClockToleranceS = 1e-5;

double timestamp_s(const ReceivedMessage& received) { return received.message.at("timestamp_s").get<double>(); }

class ReplayerTest : public ReplayTest {
 protected:
  Replayer& start(const std::vector<Json>& lines, double speed = 1.0) {
    received_.clear();
    finished_count_ = 0;
    replayer_ = std::make_unique<Replayer>(loop_, BusOptions{}, write_recording(lines), speed);
    replayer_->start([this] { ++finished_count_; });
    return *replayer_;
  }

  std::unique_ptr<Replayer> replayer_;
  int finished_count_ = 0;
};

TEST_F(ReplayerTest, TheGapsAreDividedByTheSpeedAndTimestampsFollowTheReplayClock) {
  const std::vector<double> recorded_s = {0.0, 0.4, 1.0};
  for (const double speed : {0.5, 1.0, 2.0}) {
    SCOPED_TRACE(speed);
    const double start_s = now_s() + kStartDelayS;
    start({ball_line(recorded_s[0]), ball_line(recorded_s[1]), ball_line(recorded_s[2])}, speed);
    run_for(milliseconds(5000));

    const auto balls = received_on(topics::kVisionBall);
    ASSERT_EQ(balls.size(), recorded_s.size());
    for (std::size_t i = 0; i < balls.size(); ++i) {
      const double expected_s = start_s + recorded_s[i] / speed;
      EXPECT_NEAR(balls[i].t_recv_s, expected_s, kTimeToleranceS);
      EXPECT_NEAR(timestamp_s(balls[i]), expected_s, kTimeToleranceS);
    }
  }
}

// The Recorder writes the retained messages first, all with the arrival time of its start: they can be minutes old.
TEST_F(ReplayerTest, AnOldRetainedFirstMessageDoesNotMoveTheOtherTimestamps) {
  constexpr double kAgeS = 215.5;
  Json old_state =
      line(0.0, topics::kVisionEditState,
           Json{{"state", "clear"}, {"maze_id", "demo"}, {"game_id", nullptr}, {"reason", nullptr}});
  old_state["msg"]["timestamp_s"] = kRecordedStartS - kAgeS;
  for (const double speed : {0.5, 1.0, 2.0}) {
    SCOPED_TRACE(speed);
    const double start_s = now_s() + kStartDelayS;
    Replayer& replayer = start({old_state, ball_line(0.02), ball_line(1.0), ball_line(2.0)}, speed);
    run_for(milliseconds(1000));
    replayer.pause();
    run_for(milliseconds(500));
    replayer.resume();
    run_for(milliseconds(5000));

    const auto states = received_on(topics::kVisionEditState);
    ASSERT_EQ(states.size(), 1U);
    EXPECT_NEAR(timestamp_s(states[0]), start_s - kAgeS / speed, kTimeToleranceS);  // it is still an old message
    const auto balls = received_on(topics::kVisionBall);
    ASSERT_EQ(balls.size(), 3U);
    for (const ReceivedMessage& ball : balls) {
      EXPECT_NEAR(timestamp_s(ball), ball.t_recv_s, kTimeToleranceS);
    }

    start({old_state, ball_line(0.02), ball_line(1.0), ball_line(2.0)}, speed);
    replayer_->seek(1.5, [](bool) {});
    run_for(milliseconds(5000));
    const auto sought_balls = received_on(topics::kVisionBall);
    ASSERT_FALSE(sought_balls.empty());
    EXPECT_NEAR(timestamp_s(sought_balls.back()), sought_balls.back().t_recv_s, kTimeToleranceS);
  }
}

TEST_F(ReplayerTest, EveryMessageSaysReplayIsNotRetainedAndKeepsItsOtherFields) {
  start({warning_line(0.0, 40.0),
         line(0.1, topics::kVisionEditState,
              Json{{"state", "clear"}, {"maze_id", "demo"}, {"game_id", nullptr}, {"reason", nullptr}})});
  run_for(milliseconds(1000));

  EXPECT_EQ(replayer_->sent_count(), 2U) << replayer_->summary();
  for (const fakes::PublishedMessage& published : fakes::published()) {
    if (published.message.is_object()) {
      EXPECT_EQ(published.message.at("writer"), "replay");
      EXPECT_EQ(published.message.at("seq"), 7);
      EXPECT_FALSE(published.is_retained) << published.topic;
    }
  }
  EXPECT_FALSE(fakes::retained(topics::kVisionEditState).has_value());  // a retained topic when it is live
  const auto warnings = received_on(topics::kGameWarning);
  ASSERT_EQ(warnings.size(), 1U);
  EXPECT_EQ(warnings[0].message.at("intensity_pct"), 40.0);
}

TEST_F(ReplayerTest, SysOnlineReplayIsTrueOnlyWhileTheFilePlays) {
  start({ball_line(0.0), ball_line(0.5)});
  run_for(milliseconds(100));
  EXPECT_EQ(replay_online_states(), (std::vector<bool>{true}));
  EXPECT_TRUE(received_on(topics::kVisionBall).empty());
  run_for(milliseconds(500));
  EXPECT_EQ(replay_online_states(), (std::vector<bool>{true}));
  EXPECT_FALSE(replayer_->is_finished());
  run_for(milliseconds(1000));
  EXPECT_EQ(replay_online_states(), (std::vector<bool>{true, false}));
  EXPECT_TRUE(replayer_->is_finished());
  EXPECT_EQ(finished_count_, 1);
}

TEST_F(ReplayerTest, ATopicIsSkippedWhileItsRealWriterIsOnline) {
  Bus vision(loop_, "vision");
  vision.connect();
  start({ball_line(0.0), warning_line(0.1), ball_line(0.5), ball_line(1.0)});
  loop_.call_after(milliseconds(1000), [&vision] { vision.close(); });  // after the second ball line
  run_for(milliseconds(3000));
  EXPECT_EQ(replayer_->sent_count(), 2U);  // the warning and the last ball
  EXPECT_EQ(replayer_->skipped_count(), 2U);
  EXPECT_EQ(received_on(topics::kVisionBall).size(), 1U);
}

TEST_F(ReplayerTest, WhilePausedNothingIsSentAndThePausedTimeShiftsTheTimestamps) {
  const double start_s = now_s() + kStartDelayS;
  Replayer& replayer = start({ball_line(0.0), ball_line(0.4), ball_line(0.6)});
  run_for(milliseconds(500));  // 0.2 s into the recording
  replayer.pause();
  run_for(milliseconds(1000));
  replayer.pause();  // a repeat changes nothing
  run_for(milliseconds(1000));
  EXPECT_EQ(received_on(topics::kVisionBall).size(), 1U);
  replayer.resume();
  replayer.resume();
  run_for(milliseconds(1000));

  const auto balls = received_on(topics::kVisionBall);
  ASSERT_EQ(balls.size(), 3U);
  EXPECT_NEAR(balls[1].t_recv_s, start_s + 0.4 + 2.0, kTimeToleranceS);
  EXPECT_NEAR(timestamp_s(balls[1]), balls[1].t_recv_s, kTimeToleranceS);
  EXPECT_NEAR(timestamp_s(balls[2]) - timestamp_s(balls[1]), 0.2, kClockToleranceS);
}

TEST_F(ReplayerTest, APauseBeforeTheFirstLineHoldsIt) {
  Replayer& replayer = start({ball_line(0.0)});
  replayer.pause();
  run_for(milliseconds(1000));
  EXPECT_TRUE(received_on(topics::kVisionBall).empty());
  replayer.resume();
  run_for(milliseconds(10));
  const auto balls = received_on(topics::kVisionBall);
  ASSERT_EQ(balls.size(), 1U);
  EXPECT_NEAR(timestamp_s(balls[0]), balls[0].t_recv_s, kTimeToleranceS);
}

TEST_F(ReplayerTest, StopEndsTheReplayAtOnceAlsoWhileItStartsOrIsPaused) {
  for (const bool is_started : {false, true}) {
    for (const bool is_paused : {false, true}) {
      SCOPED_TRACE(::testing::Message() << "started " << is_started << ", paused " << is_paused);
      Replayer& replayer = start({ball_line(0.0), ball_line(1.0)});
      run_for(milliseconds(is_started ? 500 : 1));
      if (is_paused) {
        replayer.pause();
      }
      replayer.stop();
      replayer.stop();
      run_for(milliseconds(3000));
      EXPECT_EQ(received_on(topics::kVisionBall).size(), is_started ? 1U : 0U);
      EXPECT_EQ(finished_count_, 1);
      EXPECT_EQ(replay_online_states(), (std::vector<bool>{true, false}));
    }
  }
}

TEST_F(ReplayerTest, InvalidLinesAreSkippedCountedAndLoggedOncePerTopic) {
  Json without_timestamp = ball_line(0.0);
  without_timestamp["msg"].erase("timestamp_s");
  Json retired = warning_line(0.1);
  retired["topic"] = "vision/retired_topic";
  ::testing::internal::CaptureStdout();
  start({without_timestamp, retired, warning_line(0.2, 101.0), warning_line(0.3, 150.0), ball_line(0.4)});
  run_for(milliseconds(2000));
  const std::string log = ::testing::internal::GetCapturedStdout();

  EXPECT_EQ(replayer_->sent_count(), 1U);
  EXPECT_EQ(replayer_->invalid_count(), 4U);
  const std::vector<InvalidLine>& first = replayer_->first_invalid_lines();
  ASSERT_EQ(first.size(), 3U);
  EXPECT_EQ(first[0].line_number, 2U);  // line 1 is the header
  EXPECT_EQ(first[1].topic, "vision/retired_topic");
  EXPECT_EQ(first[2].line_number, 4U);
  EXPECT_NE(log.find("invalid message not replayed: line 4: game/warning: "), std::string::npos) << log;
  EXPECT_EQ(log.find("line 5: "), std::string::npos) << log;
  const std::string expected_start =
      "replayed 1 messages, skipped 0 (real writer online), 4 invalid (line 2: vision/ball: ";
  EXPECT_EQ(replayer_->summary().substr(0, expected_start.size()), expected_start);

  // An invalid first line does not move the replay clock, so the ball is fresh when it arrives.
  const auto balls = received_on(topics::kVisionBall);
  ASSERT_EQ(balls.size(), 1U);
  EXPECT_NEAR(timestamp_s(balls[0]), balls[0].t_recv_s, kTimeToleranceS);
}

TEST_F(ReplayerTest, DamagedLinesAreSkippedAndTheRestIsPlayed) {
  const std::filesystem::path file = folder_ / "damaged.jsonl";
  std::ofstream(file, std::ios::binary) << header().dump() << "\n{\"t_recv_s\":\n"
                                        << ball_line(0.0).dump() << "\nnot JSON\n"
                                        << ball_line(0.2).dump() << "\n{\"t_recv";
  ::testing::internal::CaptureStdout();
  replayer_ = std::make_unique<Replayer>(loop_, BusOptions{}, file, 1.0);
  replayer_->start([this] { ++finished_count_; });
  run_for(milliseconds(2000));
  const std::string log = ::testing::internal::GetCapturedStdout();

  EXPECT_EQ(received_on(topics::kVisionBall).size(), 2U);
  EXPECT_EQ(finished_count_, 1);
  EXPECT_EQ(replayer_->invalid_count(), 3U);
  ASSERT_EQ(replayer_->first_invalid_lines().size(), 1U);
  EXPECT_EQ(replayer_->first_invalid_lines()[0].line_number, 2U);
  EXPECT_NE(log.find("invalid message not replayed: line 2: "), std::string::npos) << log;
}

// Windows does not delete an open file.
TEST_F(ReplayerTest, TheFileIsClosedWhenTheReplayEnds) {
  const std::filesystem::path file = write_recording({ball_line(0.0), ball_line(5.0)});
  Replayer replayer(loop_, BusOptions{}, file, 1.0);
  replayer.start({});
  run_for(milliseconds(500));
  replayer.stop();
  std::error_code error;
  EXPECT_TRUE(std::filesystem::remove(file, error)) << error.message();
}

TEST_F(ReplayerTest, TheSummaryWithoutInvalidLinesDoesNotMentionThem) {
  start({ball_line(0.0)});
  run_for(milliseconds(1000));
  EXPECT_EQ(replayer_->summary(), "replayed 1 messages, skipped 0 (real writer online)");
}

TEST_F(ReplayerTest, ARecordingWithoutALineToPlayEndsWithoutGoingOnline) {
  start({game_state_line(0.0)});
  run_for(milliseconds(1000));
  EXPECT_FALSE(replayer_->has_lines());
  EXPECT_TRUE(replayer_->is_finished());
  EXPECT_EQ(finished_count_, 1);
  EXPECT_TRUE(replay_online_states().empty());
}

TEST_F(ReplayerTest, WithoutABrokerItEndsAfterFiveSecondsWithAReason) {
  fakes::set_broker_up(false);
  BusOptions options;
  options.host = "127.0.0.1";
  options.port = 1884;
  Replayer replayer(loop_, options, write_recording({ball_line(0.0)}), 1.0);
  replayer.start([this] { ++finished_count_; });
  run_for(milliseconds(4900));
  EXPECT_FALSE(replayer.is_finished());
  EXPECT_FALSE(replayer.failure().has_value());
  run_for(milliseconds(200));
  EXPECT_TRUE(replayer.is_finished());
  ASSERT_TRUE(replayer.failure().has_value());
  EXPECT_NE(replayer.failure()->find("no broker at 127.0.0.1:1884"), std::string::npos) << *replayer.failure();

  fakes::set_broker_up(true);  // a broker that comes later does not start it again
  run_for(milliseconds(1000));
  EXPECT_EQ(finished_count_, 1);
  EXPECT_EQ(replayer.sent_count(), 0U);
}

TEST_F(ReplayerTest, ABrokerThatAnswersWithinFiveSecondsIsInTime) {
  fakes::set_broker_up(false);
  start({ball_line(0.0)});
  run_for(milliseconds(4000));
  fakes::set_broker_up(true);
  run_for(milliseconds(1000));
  EXPECT_EQ(replayer_->sent_count(), 1U);
  EXPECT_FALSE(replayer_->failure().has_value());
  EXPECT_EQ(finished_count_, 1);
}

TEST_F(ReplayerTest, AFileThatIsNotARecordingAndAnUnknownSpeedAreRefused) {
  const std::filesystem::path recording = write_recording({ball_line(0.0)});
  const std::filesystem::path no_header = folder_ / "no_header.jsonl";
  std::ofstream(no_header) << ball_line(0.0).dump() << '\n';
  EXPECT_THROW(Replayer(loop_, BusOptions{}, no_header, 1.0), std::runtime_error);
  EXPECT_THROW(Replayer(loop_, BusOptions{}, folder_ / "missing.jsonl", 1.0), std::runtime_error);
  EXPECT_THROW(Replayer(loop_, BusOptions{}, recording, 3.0), std::invalid_argument);
}

// A recording for the seeks: vision/edit_state (retained) at the start and at 6 s, and a ball every 0.5 s
// with x_mm = its time.
class ReplayerSeekTest : public ReplayerTest {
 protected:
  static constexpr int kBallCount = 21;  // up to 10 s

  static std::vector<Json> seek_lines() {
    std::vector<Json> lines;
    for (int index = 0; index < kBallCount; ++index) {
      const double at_s = index * 0.5;
      if (index == 0) {
        lines.push_back(maze_line(at_s, "first"));
      } else if (at_s == 6.0) {
        lines.push_back(maze_line(at_s, "second"));
      }
      lines.push_back(ball_line(at_s));
      lines.back()["msg"]["x_mm"] = at_s;
    }
    return lines;
  }

  static Json maze_line(double at_s, const char* maze_id) {
    return line(at_s, topics::kVisionEditState,
                Json{{"state", "clear"}, {"maze_id", maze_id}, {"game_id", nullptr}, {"reason", nullptr}});
  }

  void seek(double position_s) {
    replayer_->seek(position_s, [this](bool is_done) { results_.push_back(is_done); });
  }

  // x_mm of the balls since the last call: the recorded times that were played.
  std::vector<double> played_balls() {
    std::vector<double> times;
    for (const ReceivedMessage& received : received_on(topics::kVisionBall)) {
      times.push_back(received.message.at("x_mm").get<double>());
    }
    received_.clear();
    return times;
  }

  std::vector<bool> results_;
};

TEST_F(ReplayerSeekTest, ForwardPlaysOnFromThePositionWithTheTimestampsOfTheReplayClock) {
  for (const double speed : {0.5, 1.0, 2.0}) {
    SCOPED_TRACE(speed);
    results_.clear();
    start(seek_lines(), speed);
    run_for(milliseconds(400));
    received_.clear();
    seek(8.0);
    EXPECT_TRUE(results_.empty());  // never from inside the call
    const double sought_s = now_s();
    run_for(milliseconds(6000));
    EXPECT_EQ(results_, std::vector<bool>{true});
    const auto balls = received_on(topics::kVisionBall);
    // 7.0 and 7.5 are at most 1 s old: only the last one is sent again.
    ASSERT_EQ(balls.size(), 6U);
    EXPECT_DOUBLE_EQ(balls[0].message.at("x_mm").get<double>(), 7.5);
    for (std::size_t i = 1; i < balls.size(); ++i) {
      const double recorded_s = balls[i].message.at("x_mm").get<double>();
      EXPECT_DOUBLE_EQ(recorded_s, 7.5 + static_cast<double>(i) * 0.5);
      const double expected_s = sought_s + (recorded_s - 8.0) / speed;
      EXPECT_NEAR(balls[i].t_recv_s, expected_s, kTimeToleranceS);
      EXPECT_NEAR(timestamp_s(balls[i]), expected_s, kTimeToleranceS);
    }
    EXPECT_EQ(finished_count_, 1);
  }
}

TEST_F(ReplayerSeekTest, BackPlaysTheLinesAgain) {
  start(seek_lines());
  run_for(milliseconds(9000));
  received_.clear();
  seek(1.0);
  run_for(milliseconds(1100));
  EXPECT_EQ(played_balls(), (std::vector<double>{0.5, 1.0, 1.5, 2.0}));
  EXPECT_EQ(results_, std::vector<bool>{true});
}

TEST_F(ReplayerSeekTest, TheLastRetainedMessageIsSentAgainHoweverOldItIs) {
  start(seek_lines());
  run_for(milliseconds(9000));
  received_.clear();
  seek(5.0);
  run_for(milliseconds(10));
  auto states = received_on(topics::kVisionEditState);
  ASSERT_EQ(states.size(), 1U);
  EXPECT_EQ(states[0].message.at("maze_id"), "first");
  EXPECT_NEAR(timestamp_s(states[0]), now_s() - 5.0, 0.02);
  received_.clear();
  seek(9.0);
  run_for(milliseconds(10));
  states = received_on(topics::kVisionEditState);
  ASSERT_EQ(states.size(), 1U);
  EXPECT_EQ(states[0].message.at("maze_id"), "second");
}

TEST_F(ReplayerSeekTest, APausedReplayShowsThePositionAndStaysPaused) {
  Replayer& replayer = start(seek_lines());
  run_for(milliseconds(500));
  replayer.pause();
  received_.clear();
  seek(5.0);
  run_for(milliseconds(3000));
  EXPECT_EQ(played_balls(), std::vector<double>{5.0});  // the line at the position itself
  replayer.resume();
  run_for(milliseconds(1100));
  const auto balls = received_on(topics::kVisionBall);
  ASSERT_EQ(balls.size(), 2U);
  EXPECT_NEAR(timestamp_s(balls[1]), balls[1].t_recv_s, kTimeToleranceS);
  EXPECT_EQ(played_balls(), (std::vector<double>{5.5, 6.0}));  // no line twice
}

TEST_F(ReplayerSeekTest, APausedReplayShowsTheMazeAndTheFirstBallAtTheStart) {
  std::vector<Json> lines = seek_lines();
  lines[1]["t_recv_s"] = lines[1].at("t_recv_s").get<double>() + 0.022;  // as in a real recording: one frame later
  Replayer& replayer = start(lines);
  run_for(milliseconds(9000));
  replayer.pause();
  received_.clear();
  seek(0.0);
  run_for(milliseconds(1000));
  const auto states = received_on(topics::kVisionEditState);
  ASSERT_EQ(states.size(), 1U);
  EXPECT_EQ(states[0].message.at("maze_id"), "first");
  EXPECT_EQ(played_balls(), std::vector<double>{0.0});
  EXPECT_EQ(results_, std::vector<bool>{true});
}

TEST_F(ReplayerSeekTest, ASeekBeforeTheFirstLineSkipsWhatIsBeforeIt) {
  start(seek_lines());
  run_for(milliseconds(50));  // connected, the first line has not come yet
  seek(3.0);
  run_for(milliseconds(200));
  EXPECT_TRUE(received_on(topics::kVisionBall).empty());
  EXPECT_TRUE(results_.empty());
  run_for(milliseconds(700));
  EXPECT_EQ(played_balls(), (std::vector<double>{2.5, 3.0, 3.5}));
  EXPECT_EQ(results_, std::vector<bool>{true});
}

TEST_F(ReplayerSeekTest, BeyondTheEndAPlayingReplayEndsAndAPausedOneWaits) {
  start(seek_lines());
  run_for(milliseconds(500));
  seek(60.0);
  run_for(milliseconds(10));
  EXPECT_EQ(finished_count_, 1);
  EXPECT_EQ(results_, std::vector<bool>{true});

  Replayer& paused = start(seek_lines());
  run_for(milliseconds(500));
  paused.pause();
  seek(60.0);
  run_for(milliseconds(1000));
  EXPECT_FALSE(paused.is_finished());
  received_.clear();
  seek(9.0);  // and it can go back from there
  paused.resume();
  run_for(milliseconds(100));
  EXPECT_EQ(played_balls(), (std::vector<double>{8.5, 9.0}));
}

TEST_F(ReplayerSeekTest, ALongSeekIsDoneInPartsAndPauseResumeAndStopWorkMeanwhile) {
  std::vector<Json> lines;
  constexpr int kManyLines = 5000;  // several parts
  for (int index = 0; index < kManyLines; ++index) {
    lines.push_back(ball_line(index * 0.01));
  }
  Replayer& replayer = start(lines);
  run_for(milliseconds(400));
  seek(45.0);
  replayer.pause();
  replayer.resume();
  EXPECT_TRUE(replayer.is_seeking());
  received_.clear();
  run_for(milliseconds(105));
  EXPECT_FALSE(replayer.is_seeking());
  EXPECT_NEAR(static_cast<double>(received_.size()), 12.0, 1.0);  // the last one again, then 100 per second

  seek(1.0);
  replayer.stop();
  run_for(milliseconds(100));
  EXPECT_EQ(results_, (std::vector<bool>{true, false}));
  EXPECT_EQ(finished_count_, 1);
}

TEST_F(ReplayerSeekTest, AnInvalidLineThatIsReadTwiceCountsOnce) {
  std::vector<Json> lines = seek_lines();
  lines.insert(lines.begin() + 2, warning_line(0.1, 101.0));
  start(lines);
  run_for(milliseconds(1000));
  EXPECT_EQ(replayer_->invalid_count(), 1U);
  seek(0.0);
  run_for(milliseconds(1000));
  EXPECT_EQ(replayer_->invalid_count(), 1U);
}

}  // namespace
}  // namespace ondos::control_station
