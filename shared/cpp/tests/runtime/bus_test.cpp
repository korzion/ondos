// The real Bus (#267) against a real Mosquitto broker of the test's own (test_broker.h). Each check waits for an
// event with a time limit instead of sleeping, so the tests stay fast and do not depend on the machine's speed.
#include <gtest/gtest.h>

#include <chrono>
#include <functional>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "ondos/bus.h"
#include "ondos/event_loop.h"
#include "ondos/generated/messages.h"
#include "ondos/generated/topics.h"
#include "test_broker.h"
#include "test_proxy.h"

namespace ondos {
namespace {

using std::chrono::milliseconds;

constexpr milliseconds kWait{3000};
constexpr milliseconds kReconnectWait{15000};  // the reconnect delay grows up to 5 s
constexpr milliseconds kPoll{5};

// Runs the loop until done() is true or the time is up; returns done().
bool run_until(EventLoop& loop, const std::function<bool()>& done, milliseconds limit = kWait) {
  if (done()) {
    return true;
  }
  bool is_done = false;
  const auto poll = loop.call_every(kPoll, [&] {
    if (done()) {
      is_done = true;
      loop.stop();
    }
  });
  const auto timeout = loop.call_after(limit, [&] { loop.stop(); });
  loop.run();
  loop.cancel(poll);
  loop.cancel(timeout);
  return is_done;
}

// MQTT writes a string as two length bytes and the text. In the CONNECT packet the client id and the Last Will topic
// are longer, so the bytes of a user name appear nowhere else.
std::string mqtt_string(const std::string& text) {
  const auto size = static_cast<unsigned>(text.size());
  return std::string{static_cast<char>(size >> 8), static_cast<char>(size & 0xFF)} + text;
}

bool contains(const std::string& bytes, const std::string& part) { return bytes.find(part) != std::string::npos; }

Json ball_message(const std::string& writer, std::uint64_t seq) {
  return Json{{"timestamp_s", 1797256800.0}, {"seq", seq}, {"version", 1}, {"writer", writer},
              {"x_mm", 1.0}, {"y_mm", 2.0}, {"vx_mm_s", 0.0}, {"vy_mm_s", 0.0}, {"is_visible", true},
              {"is_predicted", false}, {"is_on_exit", false}, {"frame_age_ms", 5.0}, {"meas_x_mm", nullptr},
              {"meas_y_mm", nullptr}};
}

class RuntimeBus : public ::testing::Test {
 protected:
  void SetUp() override {
    if (!testing::TestBroker::is_available()) {
      GTEST_SKIP() << "no mosquitto program found by CMake";
    }
    broker_.start();
  }

  [[nodiscard]] BusOptions options() const {
    BusOptions options;
    options.host = "127.0.0.1";
    options.port = broker_.port();
    return options;
  }

  void connect(Bus& bus) {
    bus.connect();
    ASSERT_TRUE(run_until(loop_, [&] { return bus.is_connected(); }));
  }

  // Returns when the broker has handled every earlier SUBSCRIBE of the bus: the broker handles one client's packets
  // in order, and the bus's own sys/online topic is retained since its connect.
  void settle(Bus& bus, const std::string& program) {
    bool is_seen = false;
    const auto id = bus.subscribe(topics::sys_online(program), [&](const ReceivedMessage&) { is_seen = true; });
    ASSERT_TRUE(run_until(loop_, [&] { return is_seen; }));
    bus.unsubscribe(id);
  }

  // Returns when the broker holds the retained message the bus published on the topic: the bus subscribes to it
  // itself, on the same connection, after the publish. Another connection's SUBSCRIBE has no order with it.
  void wait_retained(Bus& bus, std::string_view topic) {
    bool is_held = false;
    const auto id = bus.subscribe(std::string(topic), [&](const ReceivedMessage& m) { is_held = m.is_retained; });
    ASSERT_TRUE(run_until(loop_, [&] { return is_held; }));
    bus.unsubscribe(id);
  }

  testing::TestBroker broker_;
  EventLoop loop_;
};

TEST_F(RuntimeBus, ConnectSaysOnlineAndCloseSaysOffline) {
  Bus station(loop_, "cs_app", options());
  Bus vision(loop_, "vision", options());
  std::vector<Json> online;
  station.subscribe(topics::sys_online("vision"), [&](const ReceivedMessage& m) { online.push_back(m.message); });
  connect(station);
  connect(vision);
  ASSERT_TRUE(run_until(loop_, [&] { return !online.empty() && online.back() == Json(true); }));
  vision.close();
  EXPECT_FALSE(vision.is_connected());
  EXPECT_TRUE(run_until(loop_, [&] { return online.back() == Json(false); }));
}

// The replay tool: one Bus waits for commands, a second one says "online" only while a file plays.
TEST_F(RuntimeBus, ABusWithoutAnnouncementLeavesSysOnlineToTheOtherBusOfTheProgram) {
  Bus station(loop_, "cs_app", options());
  std::vector<Json> online;
  station.subscribe(topics::sys_online("replay"), [&](const ReceivedMessage& m) { online.push_back(m.message); });
  connect(station);
  settle(station, "cs_app");
  BusOptions silent = options();
  silent.announce_online = false;
  Bus commands(loop_, "replay", silent);
  connect(commands);

  Bus player(loop_, "replay", options());
  connect(player);
  player.close();
  ASSERT_TRUE(run_until(loop_, [&] { return !online.empty() && online.back() == Json(false); }));
  EXPECT_EQ(online, (std::vector<Json>{Json(true), Json(false)}));  // nothing from the first Bus before it
  EXPECT_TRUE(commands.is_connected());                             // two connections of one program live together

  commands.close();
  Bus vision(loop_, "vision", options());  // its own message proves that an earlier one of commands had arrived
  connect(vision);
  settle(station, "vision");
  EXPECT_EQ(online.size(), 2U);
}

TEST_F(RuntimeBus, PublishedMessagesArriveWithTheEnvelopeInTheLoopThread) {
  Bus game(loop_, "game_manager", options());
  Bus vision(loop_, "vision", options());
  connect(game);
  connect(vision);
  std::vector<Delivered<msg::GameState>> received;
  bool is_in_loop_thread = true;
  vision.subscribe<msg::GameState>([&](const Delivered<msg::GameState>& d) {
    is_in_loop_thread = is_in_loop_thread && loop_.is_loop_thread();
    received.push_back(d);
  });
  settle(vision, "vision");

  msg::GameState state;
  state.state = msg::State::kPlaying;
  game.publish(state);
  game.publish(state);
  ASSERT_TRUE(run_until(loop_, [&] { return received.size() == 2; }));
  EXPECT_EQ(received[0].envelope.writer, "game_manager");
  EXPECT_EQ(received[0].envelope.seq, 0U);
  EXPECT_EQ(received[1].envelope.seq, 1U);
  EXPECT_EQ(received[1].message.state, msg::State::kPlaying);
  EXPECT_TRUE(is_in_loop_thread);
  ASSERT_TRUE(vision.latest(topics::kGameState).has_value());
  EXPECT_EQ(vision.latest(topics::kGameState)->message.at("seq"), 1);
}

TEST_F(RuntimeBus, RetainedMessageReachesOnlyTheNewSubscription) {
  Bus game(loop_, "game_manager", options());
  Bus vision(loop_, "vision", options());
  connect(game);
  connect(vision);
  game.publish(msg::GameState{});
  wait_retained(game, topics::kGameState);
  int first = 0;
  int second = 0;
  vision.subscribe(std::string(topics::kGameState), [&](const ReceivedMessage& m) { first += m.is_retained ? 1 : 0; });
  ASSERT_TRUE(run_until(loop_, [&] { return first == 1; }));
  vision.subscribe(std::string(topics::kGameState), [&](const ReceivedMessage&) { ++second; });
  ASSERT_TRUE(run_until(loop_, [&] { return second == 1; }));
  settle(vision, "vision");
  EXPECT_EQ(first, 1);
  EXPECT_EQ(second, 1);
}

TEST_F(RuntimeBus, PublishWhileTheBrokerIsDownIsDroppedThenTheBusReconnects) {
  Bus vision(loop_, "vision", options());
  Bus controller(loop_, "auto_controller", options());
  int balls = 0;
  controller.subscribe(std::string(topics::kVisionBall), [&](const ReceivedMessage&) { ++balls; });
  connect(vision);
  connect(controller);

  broker_.stop();
  ASSERT_TRUE(run_until(loop_, [&] { return !vision.is_connected() && !controller.is_connected(); }));
  EXPECT_NO_THROW(vision.publish(msg::VisionBall{}));
  EXPECT_EQ(vision.dropped_while_disconnected_count(), 1U);

  broker_.start();
  ASSERT_TRUE(run_until(loop_, [&] { return vision.is_connected() && controller.is_connected(); }, kReconnectWait));
  settle(controller, "auto_controller");  // the subscription made before the restart is back
  vision.publish(msg::VisionBall{});
  EXPECT_TRUE(run_until(loop_, [&] { return balls == 1; }));
}

TEST_F(RuntimeBus, RetainedTopicsWhileTheBrokerIsDownAreSentOnTheReconnect) {
  Bus game(loop_, "game_manager", options());
  connect(game);
  broker_.stop();  // the test broker keeps nothing over a restart
  ASSERT_TRUE(run_until(loop_, [&] { return !game.is_connected(); }));
  msg::GameState state;
  state.state = msg::State::kPlaying;
  game.publish(state);
  state.state = msg::State::kPaused;
  game.publish(state);
  game.publish(msg::GameWarning{});  // a live topic: dropped
  EXPECT_EQ(game.dropped_while_disconnected_count(), 1U);

  broker_.start();
  ASSERT_TRUE(run_until(loop_, [&] { return game.is_connected(); }, kReconnectWait));
  Json held;
  game.subscribe(std::string(topics::kGameState), [&](const ReceivedMessage& m) {
    if (m.is_retained) {
      held = m.message;
    }
  });
  ASSERT_TRUE(run_until(loop_, [&] { return !held.is_null(); }));
  EXPECT_EQ(held.at("state"), "paused");
  EXPECT_EQ(held.at("seq"), 1);
}

// libmosquitto sends a QoS 1 message the broker never acknowledged again after the reconnect; the retained message
// kept while disconnected is newer and must be the one the broker holds at the end (review of #353).
TEST_F(RuntimeBus, AnOlderRetainedMessageSentAgainDoesNotReplaceTheKeptOne) {
  testing::TestProxy proxy(broker_.port());
  BusOptions through_proxy = options();
  through_proxy.port = proxy.port();
  Bus game(loop_, "game_manager", through_proxy);
  connect(game);
  msg::GameState state;
  state.state = msg::State::kPlaying;
  proxy.lose_client_data();
  game.publish(state);  // never reaches the broker: libmosquitto keeps it to send again
  proxy.cut();
  ASSERT_TRUE(run_until(loop_, [&] { return !game.is_connected(); }));
  state.state = msg::State::kPaused;
  game.publish(state);  // kept for the reconnect
  proxy.reopen();
  ASSERT_TRUE(run_until(loop_, [&] { return game.is_connected(); }, kReconnectWait));

  Json held;
  game.subscribe(std::string(topics::kGameState), [&](const ReceivedMessage& m) {
    if (m.is_retained) {
      held = m.message;
    }
  });
  ASSERT_TRUE(run_until(loop_, [&] { return !held.is_null(); }));
  EXPECT_EQ(held.at("state"), "paused");
  EXPECT_EQ(held.at("seq"), 1);
}

// close() sends sys/online = false; when the broker never acknowledges it, libmosquitto sends it again on the next
// connect, after the new true. The bus must still say online at the end (review of #353).
TEST_F(RuntimeBus, OnlineIsTrueAfterACloseTheBrokerNeverAcknowledged) {
  testing::TestProxy proxy(broker_.port());
  BusOptions through_proxy = options();
  through_proxy.port = proxy.port();
  Bus game(loop_, "game_manager", through_proxy);
  connect(game);
  proxy.lose_client_data();
  game.close();  // waits 2 s for the acknowledgement that never comes
  proxy.reopen();
  connect(game);

  Json online;
  game.subscribe(topics::sys_online("game_manager"), [&](const ReceivedMessage& m) {
    if (m.is_retained) {
      online = m.message;
    }
  });
  ASSERT_TRUE(run_until(loop_, [&] { return !online.is_null(); }));
  EXPECT_EQ(online, Json(true));
}

// The ACL of the station broker knows a program by the user name in its CONNECT packet (bus fix 1).
TEST_F(RuntimeBus, TheUserNameIsTheProgramId) {
  testing::TestProxy proxy(broker_.port());
  BusOptions through_proxy = options();
  through_proxy.port = proxy.port();
  Bus vision(loop_, "vision", through_proxy);
  connect(vision);
  EXPECT_TRUE(contains(proxy.bytes_from_clients(), mqtt_string("vision")));
}

TEST_F(RuntimeBus, TheUserNameOfTheOptionsReplacesTheProgramId) {
  testing::TestProxy proxy(broker_.port());
  BusOptions through_proxy = options();
  through_proxy.port = proxy.port();
  through_proxy.username = "launcher";
  Bus vision(loop_, "vision", through_proxy);
  connect(vision);
  EXPECT_TRUE(contains(proxy.bytes_from_clients(), mqtt_string("launcher")));
  EXPECT_FALSE(contains(proxy.bytes_from_clients(), mqtt_string("vision")));
}

TEST_F(RuntimeBus, ACallbackThatThrowsDoesNotStopTheBus) {
  Bus vision(loop_, "vision", options());
  Bus controller(loop_, "auto_controller", options());
  connect(vision);
  connect(controller);
  int calls = 0;
  controller.subscribe(std::string(topics::kVisionBall), [&](const ReceivedMessage&) {
    ++calls;
    throw std::runtime_error("a bug in the callback");
  });
  settle(controller, "auto_controller");
  vision.publish(msg::VisionBall{});
  vision.publish(msg::VisionBall{});
  EXPECT_TRUE(run_until(loop_, [&] { return calls == 2; }));
}

TEST_F(RuntimeBus, APayloadThatIsNoObjectWithoutChecksDoesNotStopTheBus) {
  BusOptions unchecked = options();
  unchecked.check_messages = false;
  Bus game(loop_, "game_manager", unchecked);
  Bus station(loop_, "cs_app", unchecked);
  connect(game);
  connect(station);
  std::vector<Json> received;
  station.subscribe(std::string(topics::kGameWarning),
                    [&](const ReceivedMessage& m) { received.push_back(m.message); });
  settle(station, "cs_app");
  game.publish_raw(topics::kGameWarning, Json(5));
  game.publish_raw(topics::kGameWarning, Json(6));
  ASSERT_TRUE(run_until(loop_, [&] { return received.size() == 2; }));
  EXPECT_EQ(received[0], Json(5));
  EXPECT_EQ(received[1], Json(6));
}

TEST_F(RuntimeBus, TypedSubscriptionCountsMessagesItCannotRead) {
  BusOptions unchecked = options();
  unchecked.check_messages = false;
  Bus vision(loop_, "vision", unchecked);
  Bus controller(loop_, "auto_controller", unchecked);
  connect(vision);
  connect(controller);
  int calls = 0;
  controller.subscribe<msg::VisionBall>([&](const Delivered<msg::VisionBall>&) { ++calls; });
  settle(controller, "auto_controller");
  Json bad = ball_message("vision", 0);
  bad.erase("frame_age_ms");
  vision.publish_raw(topics::kVisionBall, bad);
  ASSERT_TRUE(run_until(loop_, [&] { return controller.rejected_count() == 1; }));
  EXPECT_EQ(calls, 0);
}

TEST_F(RuntimeBus, ConnectsWhenTheBrokerStartsLater) {
  broker_.stop();
  Bus vision(loop_, "vision", options());
  vision.connect();
  EXPECT_FALSE(run_until(loop_, [&] { return vision.is_connected(); }, milliseconds(300)));
  broker_.start();
  EXPECT_TRUE(run_until(loop_, [&] { return vision.is_connected(); }, kReconnectWait));
}

TEST_F(RuntimeBus, ReplayMessagesOnlyForSubscriptionsThatAcceptThem) {
  Bus replay(loop_, "replay", options());
  Bus controller(loop_, "auto_controller", options());
  connect(replay);
  connect(controller);
  int live_only = 0;
  int with_replay = 0;
  controller.subscribe(std::string(topics::kVisionBall), [&](const ReceivedMessage&) { ++live_only; });
  controller.subscribe(std::string(topics::kVisionBall), [&](const ReceivedMessage&) { ++with_replay; },
                       ReplayMessages::Accept);
  settle(controller, "auto_controller");
  replay.publish_raw(topics::kVisionBall, ball_message("replay", 0));
  ASSERT_TRUE(run_until(loop_, [&] { return with_replay == 1; }));
  EXPECT_EQ(live_only, 0);
}

TEST_F(RuntimeBus, BadMessagesAreDroppedAndCountedOnReceive) {
  BusOptions unchecked = options();
  unchecked.check_messages = false;  // a sender without checks, as another program with a bug
  Bus vision(loop_, "vision", unchecked);
  Bus controller(loop_, "auto_controller", options());
  connect(vision);
  connect(controller);
  int calls = 0;
  controller.subscribe(std::string(topics::kVisionBall), [&](const ReceivedMessage&) { ++calls; });
  settle(controller, "auto_controller");
  Json bad = ball_message("vision", 0);
  bad.erase("frame_age_ms");
  vision.publish_raw(topics::kVisionBall, bad);
  ASSERT_TRUE(run_until(loop_, [&] { return controller.rejected_count() == 1; }));
  EXPECT_EQ(calls, 0);
}

TEST_F(RuntimeBus, RetainedCsVariablesAreIgnoredLiveOnesArrive) {
  Bus station(loop_, "cs_app", options());
  Bus vision(loop_, "vision", options());
  connect(station);
  connect(vision);
  int live = 0;
  vision.subscribe(topics::cs_variables("vision"), [&](const ReceivedMessage&) { ++live; });
  settle(vision, "vision");
  station.publish(topics::cs_variables("vision"), Json{{"lost_timeout_ms", 500}});
  ASSERT_TRUE(run_until(loop_, [&] { return live == 1; }));
  int late = 0;
  vision.subscribe(topics::cs_variables("vision"), [&](const ReceivedMessage&) { ++late; });
  settle(vision, "vision");
  EXPECT_EQ(late, 0);  // bus fix 3
}

TEST_F(RuntimeBus, ResubscribeDeliversTheRetainedMessagesAgain) {
  Bus game(loop_, "game_manager", options());
  Bus recorder(loop_, "recorder", options());
  connect(game);
  connect(recorder);
  game.publish(msg::GameState{});
  wait_retained(game, topics::kGameState);
  int retained = 0;
  recorder.subscribe(std::string(topics::kGameState),
                     [&](const ReceivedMessage& m) { retained += m.is_retained ? 1 : 0; });
  ASSERT_TRUE(run_until(loop_, [&] { return retained == 1; }));
  recorder.resubscribe();
  EXPECT_TRUE(run_until(loop_, [&] { return retained == 2; }));
}

TEST_F(RuntimeBus, ClearRetainedRemovesTheRetainedMessage) {
  Bus game(loop_, "game_manager", options());
  connect(game);
  game.publish(msg::GameState{});
  game.clear_retained(topics::kGameState);
  int calls = 0;
  game.subscribe(std::string(topics::kGameState), [&](const ReceivedMessage&) { ++calls; });
  settle(game, "game_manager");  // the same connection: the publish and the clear came first
  EXPECT_EQ(calls, 0);
}

TEST_F(RuntimeBus, UnsubscribeByIdKeepsTheOtherPanel) {
  Bus vision(loop_, "vision", options());
  Bus station(loop_, "cs_app", options());
  connect(vision);
  connect(station);
  int closed_panel = 0;
  int open_panel = 0;
  const auto closed = station.subscribe(std::string(topics::kVisionBall), [&](const ReceivedMessage&) {
    ++closed_panel;
  });
  station.subscribe(std::string(topics::kVisionBall), [&](const ReceivedMessage&) { ++open_panel; });
  settle(station, "cs_app");
  EXPECT_TRUE(station.unsubscribe(closed));
  EXPECT_FALSE(station.unsubscribe(closed));
  vision.publish(msg::VisionBall{});
  ASSERT_TRUE(run_until(loop_, [&] { return open_panel == 1; }));
  EXPECT_EQ(closed_panel, 0);
}

// ------------------------------------------------------------------ overlapping subscriptions (#357)
// Mosquitto sends one copy of a message per matching subscription; each copy reaches only the callbacks of its own
// pattern, so a message that matches two patterns reaches each callback once.

// Counts what each callback of a station bus got, per topic.
struct Counts {
  std::map<std::string, std::map<std::string, int>> by_pattern;  // pattern -> topic -> deliveries
  int of(const std::string& pattern, std::string_view topic) {
    return by_pattern[pattern][std::string(topic)];
  }
};

class RuntimeBusOverlap : public RuntimeBus {
 protected:
  // One callback per pattern on the station bus; Counts keeps what each got.
  void subscribe_each(Bus& station, const std::vector<std::string>& patterns) {
    for (const auto& pattern : patterns) {
      ids_[pattern] = station.subscribe(pattern, [this, pattern](const ReceivedMessage& m) {
        ++counts_.by_pattern[pattern][m.topic];
      });
    }
  }

  // vision publishes a vision/status after what it published before; once the callback of `pattern` has it, every
  // copy of the earlier messages has arrived too: one publisher's messages reach a client in order.
  void wait_marker(Bus& vision, const std::string& pattern) {
    const int before = counts_.of(pattern, topics::kVisionStatus);
    vision.publish(msg::VisionStatus{});
    ASSERT_TRUE(run_until(loop_, [&] { return counts_.of(pattern, topics::kVisionStatus) > before; }));
  }

  Counts counts_;
  std::map<std::string, SubscriptionId> ids_;
};

const std::vector<std::uint8_t> kJpeg{0xFF, 0xD8, 0xFF, 0xE0, 1, 2, 3, 0xFF, 0xD9};

TEST_F(RuntimeBusOverlap, AJpegMatchingTwoPatternsReachesEachCallbackOnce) {
  Bus vision(loop_, "vision", options());
  Bus station(loop_, "cs_app", options());
  subscribe_each(station, {std::string(topics::kVisionImage), "vision/#"});
  connect(vision);
  connect(station);
  settle(station, "cs_app");
  for (int i = 0; i < 3; ++i) {
    vision.publish_jpeg(topics::kVisionImage, kJpeg);
  }
  wait_marker(vision, "vision/#");
  EXPECT_EQ(counts_.of(std::string(topics::kVisionImage), topics::kVisionImage), 3);
  EXPECT_EQ(counts_.of("vision/#", topics::kVisionImage), 3);
}

TEST_F(RuntimeBusOverlap, PartlyOverlappingPatternsEachGetAJpegOnce) {
  // Neither pattern covers the other, but both match vision/image.
  Bus vision(loop_, "vision", options());
  Bus station(loop_, "cs_app", options());
  subscribe_each(station, {"+/image", "vision/+"});
  connect(vision);
  connect(station);
  settle(station, "cs_app");
  vision.publish_jpeg(topics::kVisionImage, kJpeg);
  wait_marker(vision, "vision/+");
  EXPECT_EQ(counts_.of("+/image", topics::kVisionImage), 1);
  EXPECT_EQ(counts_.of("vision/+", topics::kVisionImage), 1);
}

TEST_F(RuntimeBusOverlap, AJsonMessageMatchingTwoPatternsReachesEachCallbackOnce) {
  // The second copy is for the other pattern, so the repeat filter must not drop it.
  Bus vision(loop_, "vision", options());
  Bus station(loop_, "cs_app", options());
  subscribe_each(station, {std::string(topics::kVisionBall), "vision/#"});
  connect(vision);
  connect(station);
  settle(station, "cs_app");
  for (int i = 0; i < 3; ++i) {
    vision.publish(msg::VisionBall{});
  }
  wait_marker(vision, "vision/#");
  EXPECT_EQ(counts_.of(std::string(topics::kVisionBall), topics::kVisionBall), 3);
  EXPECT_EQ(counts_.of("vision/#", topics::kVisionBall), 3);
}

TEST_F(RuntimeBusOverlap, AReplayMessageReachesOnlyTheOverlappingPatternThatAcceptsReplay) {
  Bus replay(loop_, "replay", options());
  Bus vision(loop_, "vision", options());
  Bus station(loop_, "cs_app", options());
  int live_only = 0;
  int with_replay = 0;
  station.subscribe(std::string(topics::kVisionBall), [&](const ReceivedMessage&) { ++live_only; });
  station.subscribe("vision/#", [&](const ReceivedMessage& m) { with_replay += m.topic == topics::kVisionBall; },
                    ReplayMessages::Accept);
  connect(replay);
  connect(vision);
  connect(station);
  settle(station, "cs_app");
  replay.publish_raw(topics::kVisionBall, ball_message("replay", 0));
  ASSERT_TRUE(run_until(loop_, [&] { return with_replay == 1; }));
  // The broker queued both copies of the replay message before this one, so once it arrives, both have.
  vision.publish(msg::VisionBall{});
  ASSERT_TRUE(run_until(loop_, [&] { return live_only == 1 && with_replay == 2; }));
  EXPECT_EQ(live_only, 1);  // only the live message
}

TEST_F(RuntimeBusOverlap, TheRetainedMessageForANewPatternReachesOnlyTheNewCallback) {
  Bus game(loop_, "game_manager", options());
  Bus station(loop_, "cs_app", options());
  connect(game);
  game.publish(msg::GameState{});
  wait_retained(game, topics::kGameState);
  subscribe_each(station, {"game/#"});
  connect(station);
  ASSERT_TRUE(run_until(loop_, [&] { return counts_.of("game/#", topics::kGameState) == 1; }));
  subscribe_each(station, {std::string(topics::kGameState)});
  ASSERT_TRUE(run_until(loop_, [&] { return counts_.of(std::string(topics::kGameState), topics::kGameState) == 1; }));
  settle(station, "cs_app");
  EXPECT_EQ(counts_.of("game/#", topics::kGameState), 1);  // not again for the older pattern
  EXPECT_EQ(counts_.of(std::string(topics::kGameState), topics::kGameState), 1);
}

TEST_F(RuntimeBusOverlap, AfterUnsubscribeTheOtherPatternStillGetsEachMessageOnce) {
  Bus vision(loop_, "vision", options());
  Bus station(loop_, "cs_app", options());
  subscribe_each(station, {std::string(topics::kVisionImage), "vision/#"});
  connect(vision);
  connect(station);
  settle(station, "cs_app");
  EXPECT_TRUE(station.unsubscribe(ids_.at(std::string(topics::kVisionImage))));
  settle(station, "cs_app");
  vision.publish_jpeg(topics::kVisionImage, kJpeg);
  wait_marker(vision, "vision/#");
  EXPECT_EQ(counts_.of("vision/#", topics::kVisionImage), 1);
  EXPECT_EQ(counts_.of(std::string(topics::kVisionImage), topics::kVisionImage), 0);
}

TEST_F(RuntimeBusOverlap, AfterAReconnectEachCallbackStillGetsAJpegOnce) {
  testing::TestProxy proxy(broker_.port());
  BusOptions through_proxy = options();
  through_proxy.port = proxy.port();
  Bus vision(loop_, "vision", options());
  Bus station(loop_, "cs_app", through_proxy);
  subscribe_each(station, {std::string(topics::kVisionImage), "vision/#"});
  connect(vision);
  connect(station);
  settle(station, "cs_app");
  proxy.cut();
  ASSERT_TRUE(run_until(loop_, [&] { return !station.is_connected(); }));
  proxy.reopen();
  ASSERT_TRUE(run_until(loop_, [&] { return station.is_connected(); }));  // subscribed again with the identifiers
  settle(station, "cs_app");
  vision.publish_jpeg(topics::kVisionImage, kJpeg);
  wait_marker(vision, "vision/#");
  EXPECT_EQ(counts_.of(std::string(topics::kVisionImage), topics::kVisionImage), 1);
  EXPECT_EQ(counts_.of("vision/#", topics::kVisionImage), 1);
}

}  // namespace
}  // namespace ondos
