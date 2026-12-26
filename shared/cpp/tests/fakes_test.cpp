// The fakes of #256 (EventLoop with virtual time, clock, in-process Bus) behave as bus.h and event_loop.h say,
// and LatestOnly keeps only the newest value.
#include <gtest/gtest.h>

#include <chrono>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "ondos/bus.h"
#include "ondos/clock.h"
#include "ondos/event_loop.h"
#include "ondos/fakes/fakes.h"
#include "ondos/generated/topics.h"
#include "ondos/latest_only.h"

namespace ondos {
namespace {

using std::chrono::milliseconds;

// Runs the loop for a virtual time (it takes no real time).
void run_for(EventLoop& loop, milliseconds duration) {
  loop.call_after(duration, [&loop] { loop.stop(); });
  loop.run();
}

Json ball_message(const std::string& writer, std::uint64_t seq) {
  return Json{{"timestamp_s", fakes::kStartTimeS}, {"seq", seq}, {"version", 1}, {"writer", writer},
              {"x_mm", 1.0}, {"y_mm", 2.0}, {"vx_mm_s", 0.0}, {"vy_mm_s", 0.0}, {"is_visible", true},
              {"is_predicted", false}, {"is_on_exit", false}, {"frame_age_ms", 5.0}, {"meas_x_mm", nullptr},
              {"meas_y_mm", nullptr}};
}

class Fakes : public ::testing::Test {
 protected:
  void SetUp() override { fakes::reset(); }
};

TEST_F(Fakes, PublishAddsTheEnvelopeAndDeliversTypedMessages) {
  EventLoop loop;
  Bus game(loop, "game_manager");
  Bus vision(loop, "vision");
  game.connect();
  vision.connect();
  std::vector<Delivered<msg::GameState>> received;
  vision.subscribe<msg::GameState>([&](const Delivered<msg::GameState>& d) { received.push_back(d); });

  msg::GameState state;
  state.state = msg::State::kPlaying;
  state.progress_pct = 40.0;
  game.publish(state);
  run_for(loop, milliseconds(10));

  ASSERT_EQ(received.size(), 1U);
  EXPECT_EQ(received[0].envelope.writer, "game_manager");
  EXPECT_EQ(received[0].envelope.seq, 0U);  // IF-03: seq starts at 0
  EXPECT_DOUBLE_EQ(received[0].envelope.timestamp_s, fakes::kStartTimeS);
  EXPECT_DOUBLE_EQ(received[0].t_recv_s, fakes::kStartTimeS);  // nothing ran between publish and delivery
  EXPECT_EQ(received[0].message.state, msg::State::kPlaying);
  EXPECT_DOUBLE_EQ(received[0].message.progress_pct, 40.0);
}

TEST_F(Fakes, RetainedMessageReachesOnlyTheNewSubscription) {
  EventLoop loop;
  Bus game(loop, "game_manager");
  Bus station(loop, "cs_app");
  game.connect();
  station.connect();
  game.publish(msg::GameState{});  // game/state is retained
  int first = 0;
  int second = 0;
  station.subscribe(std::string(topics::kGameState), [&](const ReceivedMessage& m) {
    EXPECT_TRUE(m.is_retained);
    ++first;
  });
  run_for(loop, milliseconds(10));
  station.subscribe(std::string(topics::kGameState), [&](const ReceivedMessage&) { ++second; });
  run_for(loop, milliseconds(10));
  EXPECT_EQ(first, 1);
  EXPECT_EQ(second, 1);
}

TEST_F(Fakes, ACallbackThatThrowsDoesNotStopTheBus) {
  EventLoop loop;
  Bus vision(loop, "vision");
  Bus controller(loop, "auto_controller");
  vision.connect();
  controller.connect();
  int calls = 0;
  controller.subscribe(std::string(topics::kVisionBall), [&](const ReceivedMessage&) {
    ++calls;
    throw std::runtime_error("a bug in the callback");
  });
  vision.publish(msg::VisionBall{});
  vision.publish(msg::VisionBall{});
  EXPECT_NO_THROW(run_for(loop, milliseconds(10)));
  EXPECT_EQ(calls, 2);
}

TEST_F(Fakes, UnsubscribeByIdKeepsTheOtherPanel) {
  EventLoop loop;
  Bus vision(loop, "vision");
  Bus station(loop, "cs_app");
  vision.connect();
  station.connect();
  int camera_panel = 0;
  int plot_panel = 0;
  const auto camera = station.subscribe(std::string(topics::kVisionBall), [&](const ReceivedMessage&) {
    ++camera_panel;
  });
  station.subscribe(std::string(topics::kVisionBall), [&](const ReceivedMessage&) { ++plot_panel; });
  EXPECT_TRUE(station.unsubscribe(camera));
  EXPECT_FALSE(station.unsubscribe(camera));
  vision.publish(msg::VisionBall{});
  run_for(loop, milliseconds(10));
  EXPECT_EQ(camera_panel, 0);
  EXPECT_EQ(plot_panel, 1);
  EXPECT_EQ(station.unsubscribe(std::string(topics::kVisionBall)), 1U);
}

TEST_F(Fakes, ReplayMessagesOnlyForSubscriptionsThatAcceptThem) {
  EventLoop loop;
  Bus replay(loop, "replay");
  Bus controller(loop, "auto_controller");
  replay.connect();
  controller.connect();
  int live_only = 0;
  int with_replay = 0;
  controller.subscribe(std::string(topics::kVisionBall), [&](const ReceivedMessage&) { ++live_only; });
  controller.subscribe(std::string(topics::kVisionBall), [&](const ReceivedMessage&) { ++with_replay; },
                       ReplayMessages::Accept);
  replay.publish_raw(topics::kVisionBall, ball_message("replay", 1));
  run_for(loop, milliseconds(10));
  EXPECT_EQ(live_only, 0);
  EXPECT_EQ(with_replay, 1);
}

TEST_F(Fakes, PublishWhileTheBrokerIsDownIsDroppedAndCounted) {
  EventLoop loop;
  Bus vision(loop, "vision");
  vision.connect();
  fakes::set_broker_up(false);
  EXPECT_FALSE(vision.is_connected());
  const auto before = fakes::published().size();
  const Json built = vision.publish(topics::kVisionBall, message_fields(msg::VisionBall{}));
  EXPECT_EQ(built.at("writer"), "vision");
  EXPECT_EQ(vision.dropped_while_disconnected_count(), 1U);
  EXPECT_EQ(fakes::published().size(), before);

  fakes::set_broker_up(true);
  EXPECT_TRUE(vision.is_connected());
  EXPECT_EQ(fakes::retained("sys/online/vision"), Json(true));
}

TEST_F(Fakes, RetainedTopicsWhileTheBrokerIsDownAreSentOnTheReconnect) {
  EventLoop loop;
  Bus game(loop, "game_manager");
  game.connect();
  fakes::set_broker_up(false);
  msg::GameState state;
  state.state = msg::State::kPlaying;
  game.publish(state);
  state.state = msg::State::kPaused;
  game.publish(state);  // only the newest one is kept
  game.publish(topics::kGameWarning, message_fields(msg::GameWarning{}));  // a live topic: dropped
  EXPECT_EQ(game.dropped_while_disconnected_count(), 1U);
  EXPECT_FALSE(fakes::retained(topics::kGameState).has_value());

  const auto before = fakes::published().size();
  fakes::set_broker_up(true);
  const auto log = fakes::published();
  ASSERT_EQ(log.size(), before + 2);
  EXPECT_EQ(log[before].topic, "sys/online/game_manager");
  EXPECT_EQ(log[before + 1].topic, topics::kGameState);  // right after sys/online = true
  ASSERT_TRUE(fakes::retained(topics::kGameState).has_value());
  EXPECT_EQ(fakes::retained(topics::kGameState)->at("state"), "paused");
  EXPECT_EQ(fakes::retained(topics::kGameState)->at("seq"), 1);
}

TEST_F(Fakes, TypedSubscriptionCountsMessagesItCannotRead) {
  EventLoop loop;
  BusOptions unchecked;
  unchecked.check_messages = false;
  Bus vision(loop, "vision", unchecked);
  Bus controller(loop, "auto_controller", unchecked);  // no receive checks: only the typed read sees the error
  vision.connect();
  controller.connect();
  int calls = 0;
  controller.subscribe<msg::VisionBall>([&](const Delivered<msg::VisionBall>&) { ++calls; });
  Json bad = ball_message("vision", 0);
  bad.erase("frame_age_ms");
  vision.publish_raw(topics::kVisionBall, bad);
  run_for(loop, milliseconds(10));
  EXPECT_EQ(calls, 0);
  EXPECT_EQ(controller.rejected_count(), 1U);
}

TEST_F(Fakes, OnlineOnConnectAndOfflineOnCloseOrCrash) {
  EventLoop loop;
  Bus vision(loop, "vision");
  Bus game(loop, "game_manager");
  vision.connect();
  game.connect();
  EXPECT_EQ(fakes::retained("sys/online/vision"), Json(true));
  vision.close();
  EXPECT_EQ(fakes::retained("sys/online/vision"), Json(false));
  fakes::crash(game);
  EXPECT_EQ(fakes::retained("sys/online/game_manager"), Json(false));
}

TEST_F(Fakes, ABusWithoutAnnouncementNeverPublishesSysOnline) {
  EventLoop loop;
  BusOptions silent;
  silent.announce_online = false;
  Bus commands(loop, "replay", silent);
  commands.connect();
  EXPECT_TRUE(commands.is_connected());
  commands.close();
  EXPECT_FALSE(fakes::retained("sys/online/replay").has_value());
  commands.connect();
  fakes::crash(commands);  // no Last Will
  EXPECT_FALSE(fakes::retained("sys/online/replay").has_value());
}

TEST_F(Fakes, BadMessagesAreDroppedAndCountedOnReceive) {
  EventLoop loop;
  BusOptions unchecked;
  unchecked.check_messages = false;  // a sender without checks, as another program with a bug
  Bus vision(loop, "vision", unchecked);
  Bus controller(loop, "auto_controller");
  vision.connect();
  controller.connect();
  int calls = 0;
  controller.subscribe(std::string(topics::kVisionBall), [&](const ReceivedMessage&) { ++calls; });
  Json bad = ball_message("vision", 1);
  bad.erase("frame_age_ms");
  vision.publish_raw(topics::kVisionBall, bad);
  run_for(loop, milliseconds(10));
  EXPECT_EQ(calls, 0);
  EXPECT_EQ(controller.rejected_count(), 1U);
}

TEST_F(Fakes, PublishingABadMessageThrows) {
  EventLoop loop;
  Bus vision(loop, "vision");
  vision.connect();
  EXPECT_THROW(vision.publish(topics::kVisionBall, Json{{"x_mm", "near the exit"}}), std::invalid_argument);
  EXPECT_THROW(vision.publish("vision/balls", Json::object()), std::invalid_argument);
  EXPECT_THROW(Bus(loop, "simulator"), std::invalid_argument);
  Json bad = ball_message("vision", 1);
  bad.erase("frame_age_ms");
  EXPECT_THROW(vision.publish_raw(topics::kVisionBall, bad), std::invalid_argument);
}

TEST_F(Fakes, PublishRawTakesABoolOnSysOnline) {
  // Fixtures such as auto-controller/fixtures/D-T4/input.jsonl replay sys/online/<program> lines, as bus.py allows.
  EventLoop loop;
  Bus replay(loop, "replay");
  replay.connect();
  EXPECT_NO_THROW(replay.publish_raw("sys/online/vision", Json(false)));
  EXPECT_EQ(fakes::retained("sys/online/vision"), Json(false));
  EXPECT_THROW(replay.publish_raw("sys/online/vision", Json{{"is_online", true}}), std::invalid_argument);
  EXPECT_THROW(replay.publish_raw("sys/online/vision", Json(1)), std::invalid_argument);
}

TEST_F(Fakes, EnvelopeFieldsInPublishThrow) {
  EventLoop loop;
  Bus vision(loop, "vision");
  vision.connect();
  for (const char* field : {"timestamp_s", "seq", "version", "writer"}) {
    Json fields = message_fields(msg::VisionBall{});
    fields[field] = 1;
    EXPECT_THROW(vision.publish(topics::kVisionBall, fields), std::invalid_argument) << field;
  }
}

TEST_F(Fakes, SeqCountsFromZero) {
  EventLoop loop;
  Bus vision(loop, "vision");
  vision.connect();
  EXPECT_EQ(vision.publish(msg::VisionBall{}).at("seq"), 0);
  EXPECT_EQ(vision.publish(msg::VisionBall{}).at("seq"), 1);
}

TEST_F(Fakes, RepeatedDeliveryIsDropped) {
  EventLoop loop;
  Bus vision(loop, "vision");
  Bus controller(loop, "auto_controller");
  vision.connect();
  controller.connect();
  int calls = 0;
  controller.subscribe(std::string(topics::kVisionBall), [&](const ReceivedMessage&) { ++calls; });
  vision.publish_raw(topics::kVisionBall, ball_message("vision", 7));
  vision.publish_raw(topics::kVisionBall, ball_message("vision", 7));
  vision.publish_raw(topics::kVisionBall, ball_message("vision", 8));
  vision.publish_raw(topics::kVisionBall, ball_message("vision", 7));  // late repeat, still in the last 32
  run_for(loop, milliseconds(10));
  EXPECT_EQ(calls, 2);
}

// #357: the real Bus checks repeats per subscription identifier, so the FakeBus checks them per pattern.
TEST_F(Fakes, OverlappingPatternsEachGetTheSameJsonAndJpegOnce) {
  EventLoop loop;
  Bus vision(loop, "vision");
  Bus station(loop, "cs_app");
  vision.connect();
  station.connect();
  std::vector<std::string> ball_calls;
  std::vector<std::string> image_calls;
  const auto record = [&](const std::string& name) {
    return [&, name](const ReceivedMessage& m) {
      (m.topic == topics::kVisionImage ? image_calls : ball_calls).push_back(name);
    };
  };
  station.subscribe(std::string(topics::kVisionBall), record("ball"));
  station.subscribe(std::string(topics::kVisionImage), record("image"));
  station.subscribe("vision/#", record("all"));
  station.subscribe("vision/#", record("all, second callback"));
  vision.publish_raw(topics::kVisionBall, ball_message("vision", 7));
  vision.publish_raw(topics::kVisionBall, ball_message("vision", 7));  // a repeat for every pattern
  vision.publish_jpeg(topics::kVisionImage, {0xFF, 0xD8, 0xFF});
  run_for(loop, milliseconds(10));
  EXPECT_EQ(ball_calls, (std::vector<std::string>{"ball", "all", "all, second callback"}));
  EXPECT_EQ(image_calls, (std::vector<std::string>{"image", "all", "all, second callback"}));
}

TEST_F(Fakes, AMessageSeenByOnePatternIsNewForAPatternSubscribedLater) {
  EventLoop loop;
  Bus vision(loop, "vision");
  Bus station(loop, "cs_app");
  vision.connect();
  station.connect();
  int old_balls = 0;
  int new_balls = 0;
  int old_images = 0;
  int new_images = 0;
  station.subscribe(std::string(topics::kVisionBall), [&](const ReceivedMessage&) { ++old_balls; });
  station.subscribe(std::string(topics::kVisionImage), [&](const ReceivedMessage&) { ++old_images; });
  vision.publish_raw(topics::kVisionBall, ball_message("vision", 7));
  vision.publish_jpeg(topics::kVisionImage, {0xFF, 0xD8, 0xFF});
  run_for(loop, milliseconds(10));
  station.subscribe("vision/#", [&](const ReceivedMessage& m) {
    ++(m.topic == topics::kVisionImage ? new_images : new_balls);
  });
  vision.publish_raw(topics::kVisionBall, ball_message("vision", 7));  // the same message again
  vision.publish_jpeg(topics::kVisionImage, {0xFF, 0xD8, 0xFF});      // a JPEG has no envelope, so no repeat
  run_for(loop, milliseconds(10));
  EXPECT_EQ(old_balls, 1);  // a repeat for the old pattern
  EXPECT_EQ(new_balls, 1);  // new for the new pattern, as with the real Bus
  EXPECT_EQ(old_images, 2);
  EXPECT_EQ(new_images, 1);
}

TEST_F(Fakes, APatternSubscribedAgainStartsWithNoRepeats) {
  EventLoop loop;
  Bus vision(loop, "vision");
  Bus controller(loop, "auto_controller");
  vision.connect();
  controller.connect();
  int calls = 0;
  const auto id = controller.subscribe(std::string(topics::kVisionBall), [&](const ReceivedMessage&) { ++calls; });
  vision.publish_raw(topics::kVisionBall, ball_message("vision", 7));
  run_for(loop, milliseconds(10));
  ASSERT_TRUE(controller.unsubscribe(id));
  // The real Bus gives the pattern a new identifier with empty repeat lists.
  controller.subscribe(std::string(topics::kVisionBall), [&](const ReceivedMessage&) { ++calls; });
  vision.publish_raw(topics::kVisionBall, ball_message("vision", 7));
  run_for(loop, milliseconds(10));
  EXPECT_EQ(calls, 2);
}

TEST_F(Fakes, LatestKeepsTheNewestMessageButNoJpeg) {
  EventLoop loop;
  Bus vision(loop, "vision");
  Bus station(loop, "cs_app");
  vision.connect();
  station.connect();
  int images = 0;
  station.subscribe("vision/#", [&](const ReceivedMessage& m) { images += m.topic == "vision/image" ? 1 : 0; });
  vision.publish(msg::VisionBall{});
  vision.publish(msg::VisionBall{});
  vision.publish_jpeg(topics::kVisionImage, {0xFF, 0xD8, 0xFF});
  run_for(loop, milliseconds(10));
  ASSERT_TRUE(station.latest(topics::kVisionBall).has_value());
  EXPECT_EQ(station.latest(topics::kVisionBall)->message.at("seq"), 1);
  EXPECT_EQ(images, 1);
  EXPECT_FALSE(station.latest(topics::kVisionImage).has_value());
}

TEST_F(Fakes, RetainedCsVariablesAreIgnoredLiveOnesArrive) {
  EventLoop loop;
  Bus station(loop, "cs_app");
  Bus vision(loop, "vision");
  station.connect();
  vision.connect();
  int live = 0;
  vision.subscribe(topics::cs_variables("vision"), [&](const ReceivedMessage&) { ++live; });
  station.publish(topics::cs_variables("vision"), Json{{"lost_timeout_ms", 500}});
  run_for(loop, milliseconds(10));
  int late = 0;
  vision.subscribe(topics::cs_variables("vision"), [&](const ReceivedMessage&) { ++late; });
  run_for(loop, milliseconds(10));
  EXPECT_EQ(live, 1);
  EXPECT_EQ(late, 0);  // bus fix 3
}

TEST_F(Fakes, TimersRunInVirtualTime) {
  EventLoop loop;
  int ticks = 0;
  double fired_at = 0.0;
  loop.call_every(milliseconds(250), [&] { ++ticks; });
  loop.call_after(milliseconds(10000), [&] { fired_at = now_s(); });
  run_for(loop, milliseconds(1000));
  EXPECT_EQ(ticks, 4);
  EXPECT_DOUBLE_EQ(now_s(), fakes::kStartTimeS + 1.0);
  run_for(loop, milliseconds(10000));
  EXPECT_DOUBLE_EQ(fired_at, fakes::kStartTimeS + 10.0);
}

TEST_F(Fakes, CancelledTimerDoesNotRun) {
  EventLoop loop;
  bool ran = false;
  const auto timer = loop.call_after(milliseconds(100), [&] { ran = true; });
  loop.cancel(timer);
  run_for(loop, milliseconds(500));
  EXPECT_FALSE(ran);
}

TEST_F(Fakes, PostFromAHelperThreadRunsInTheLoopThread) {
  EventLoop loop;
  bool ran_in_loop = false;
  std::thread helper([&] {
    loop.post([&] {
      ran_in_loop = loop.is_loop_thread();
      loop.stop();
    });
  });
  loop.run();
  helper.join();
  EXPECT_TRUE(ran_in_loop);
  EXPECT_FALSE(loop.is_loop_thread());
  EXPECT_EQ(loop.queue_wait().task_count, 1U);
}

TEST_F(Fakes, LatestOnlyHandsOverOnlyTheNewestValue) {
  EventLoop loop;
  std::vector<int> handled;
  LatestOnly<int> frames(loop, [&](int frame) { handled.push_back(frame); });
  frames.offer(1);
  frames.offer(2);
  frames.offer(3);
  run_for(loop, milliseconds(10));
  EXPECT_EQ(handled, std::vector<int>{3});
  EXPECT_EQ(frames.dropped_count(), 2U);
}

}  // namespace
}  // namespace ondos
