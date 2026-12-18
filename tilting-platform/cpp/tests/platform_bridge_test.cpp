// PlatformBridge with the fake bus, the fake serial port and virtual time: the Python tests of the bridge, and the
// rules of IF-02 and IF-07 written as tests.
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <initializer_list>
#include <limits>
#include <string>
#include <vector>

#include "bridge_fixture.h"
#include "ondos/generated/topics.h"

namespace ondos::bridge {
namespace {

using std::chrono::milliseconds;
using Names = std::vector<std::string>;

constexpr double kMaxAge_ms = constants::kGameStateMaxAgeMs;
constexpr double kTooOld_ms = kMaxAge_ms + 100.0;
const Names kNothing;

Bytes joined(std::initializer_list<Bytes> parts) {
  Bytes all;
  for (const Bytes& part : parts) {
    all.insert(all.end(), part.begin(), part.end());
  }
  return all;
}

// The frame of any bytes as a payload (framing of a packet struct is frame_packet).
Bytes frame_payload(const Bytes& payload) {
  Bytes with_crc(payload.size() + 2);
  Bytes framed(payload.size() + payload.size() / 254 + 5);
  framed.resize(ondos::frame(payload.data(), payload.size(), with_crc.data(), framed.data()));
  return framed;
}

serial::PlatformState platform_state_packet() {
  serial::PlatformState packet{};
  packet.tilt_x_deg = 1.5F;
  packet.tilt_y_deg = -2.0F;
  packet.applied_tilt_x_deg = 1.0F;
  packet.applied_tilt_y_deg = -1.0F;
  packet.source = static_cast<std::uint8_t>(ondos::PlatformSource::Ai);
  packet.mode = static_cast<std::uint8_t>(ondos::Mode::Ai);
  packet.mode_button_presses = 3;
  packet.is_laptop_connected = 1;
  return packet;
}

serial::GloveDataFwd glove_data_packet() {
  serial::GloveDataFwd packet{};
  packet.seq = 7;
  packet.hand_tilt_x_deg = 4.5F;
  packet.hand_tilt_y_deg = -3.5F;
  packet.az_m_s2 = 9.5F;
  packet.is_calibrated = 1;
  packet.rssi_dbm = -61;
  return packet;
}

class PlatformBridgeStartTest : public PlatformBridgeTest {};
class SerialToBusTest : public PlatformBridgeTest {
 protected:
  void SetUp() override {
    PlatformBridgeTest::SetUp();
    start_bridge();
  }

  void deliver(const Bytes& frames) {
    ports_.deliver(frames);
    run_queued();
  }
};
class BusToSerialTest : public SerialToBusTest {
 protected:
  void SetUp() override {
    SerialToBusTest::SetUp();
    ports_.take_written();
  }
};

// ---- start and stop

TEST_F(PlatformBridgeStartTest, StartWritesAZeroByteThenSettings) {
  start_bridge();
  const Bytes written = ports_.take_written();
  EXPECT_EQ(written.front(), 0x00);
  EXPECT_EQ(names_of(written), Names{"Settings"});
}

TEST_F(PlatformBridgeStartTest, StartPublishesBothSpecsWithTheDefaults) {
  start_bridge();
  const auto platform = published_on(topics::variables_spec(kPlatformKey));
  const auto glove = published_on(topics::variables_spec(kGloveKey));
  ASSERT_EQ(platform.size(), 1U);
  ASSERT_EQ(glove.size(), 1U);
  EXPECT_EQ(platform[0]["writer"], "bridge");
  EXPECT_EQ(platform[0]["variables"].size(), 4U);
  EXPECT_EQ(glove[0]["variables"].size(), 3U);
  EXPECT_EQ(platform[0]["variables"][0]["value"], 12.0);
  EXPECT_TRUE(fakes::retained(topics::variables_spec(kPlatformKey)).has_value());
}

TEST_F(PlatformBridgeStartTest, APortThatCannotBeOpenedThrowsBeforeAnythingIsPublished) {
  ports_.set_can_open(false);
  make_bridge(make_config());
  EXPECT_THROW(bridge_->start(), std::system_error);
  run_queued();
  EXPECT_TRUE(published_on(topics::variables_spec(kPlatformKey)).empty());
  EXPECT_TRUE(published_on(topics::variables_spec(kGloveKey)).empty());
  run_for(milliseconds(3000));
  EXPECT_EQ(ports_.open_attempt_count(), 1U);  // no reconnect, no Settings timer
}

TEST_F(PlatformBridgeStartTest, ARetainedOldGameStateOfAPastRunDoesNothing) {
  game_manager_.send_message(game_state_message(msg::State::kPlaying, msg::Mode::kAi), 60000.0);
  start_bridge();  // the broker hands the retained message to the new subscription
  EXPECT_EQ(names_of(ports_.take_written()), Names{"Settings"});  // no HostState
  send_ai_target(1.0, 1.0);
  EXPECT_EQ(names_of(ports_.take_written()), kNothing);
}

TEST_F(PlatformBridgeStartTest, ARetainedFreshGameStateIsUsedByItsTimestampNotItsRetainFlag) {
  game_manager_.send_message(game_state_message(msg::State::kPlaying, msg::Mode::kAi));
  start_bridge();
  EXPECT_EQ(names_of(ports_.take_written()), (Names{"Settings", "HostState"}));
}

TEST_F(PlatformBridgeStartTest, SettingsAreSentAgainEverySecondWithTheCurrentValues) {
  start_bridge();
  ports_.take_written();
  send_variables(kPlatformKey, {{"max_tilt_deg", 5.0}});
  ports_.take_written();

  run_for(milliseconds(3000));
  const auto payloads = payloads_of(ports_.take_written());
  ASSERT_EQ(payloads.size(), 3U);
  for (const Bytes& payload : payloads) {
    const auto settings = read_packet<serial::Settings>(payload);
    ASSERT_TRUE(settings.has_value());
    EXPECT_EQ(value_of(settings->max_tilt_deg), 5.0F);
  }
}

TEST_F(PlatformBridgeStartTest, StopEndsTheSettingsResendAndClosesThePort) {
  start_bridge();
  run_for(milliseconds(1000));
  ports_.take_written();
  bridge_->stop();
  run_for(milliseconds(5000));
  EXPECT_TRUE(ports_.take_written().empty());
  EXPECT_FALSE(ports_.latest().is_open);
}

TEST_F(PlatformBridgeStartTest, StopEndsTheReconnect) {
  start_bridge();
  ports_.pull_cable();
  bridge_->stop();
  run_for(milliseconds(5000));
  EXPECT_EQ(ports_.open_attempt_count(), 1U);
}

TEST_F(PlatformBridgeStartTest, ASettingsPacketThatIsSentAfterAReconnectCarriesTheCurrentValues) {
  start_bridge();
  send_variables(kGloveKey, {{"vibration_intensity_pct", 40}});
  ports_.pull_cable();
  ports_.take_written();
  run_for(kReconnectInterval);
  const auto payloads = payloads_of(ports_.take_written());
  ASSERT_EQ(payloads.size(), 1U);
  EXPECT_EQ(read_packet<serial::Settings>(payloads[0])->vibration_intensity_pct, 40);
}

// ---- serial -> bus

TEST_F(SerialToBusTest, APlatformStateBecomesPlatformStateOnTheBus) {
  deliver(frame_packet(platform_state_packet()));
  const auto published = published_on(topics::kPlatformState);
  ASSERT_EQ(published.size(), 1U);
  EXPECT_EQ(published[0]["writer"], "bridge");
  EXPECT_EQ(published[0]["tilt_x_deg"], 1.5);
  EXPECT_EQ(published[0]["tilt_y_deg"], -2.0);
  EXPECT_EQ(published[0]["applied_tilt_x_deg"], 1.0);
  EXPECT_EQ(published[0]["source"], "ai");
  EXPECT_EQ(published[0]["mode"], "ai");
  EXPECT_EQ(published[0]["mode_button_presses"], 3);
  EXPECT_EQ(published[0]["is_e_stop"], false);
  EXPECT_EQ(published[0]["is_laptop_connected"], true);
  EXPECT_EQ(published[0]["fault"], "none");
}

TEST_F(SerialToBusTest, GloveDataBecomesGloveStateWithTheLatestStatusAndWithoutSeq) {
  serial::GloveStatusFwd status{};
  status.battery_pct = 80;
  status.firmware_version = 7;
  deliver(joined({frame_packet(status), frame_packet(glove_data_packet())}));
  const auto published = published_on(topics::kGloveState);
  ASSERT_EQ(published.size(), 1U);  // the status alone publishes nothing
  EXPECT_EQ(published[0]["hand_tilt_x_deg"], 4.5);
  EXPECT_EQ(published[0]["hand_tilt_y_deg"], -3.5);
  EXPECT_EQ(published[0]["az_m_s2"], 9.5);
  EXPECT_EQ(published[0]["rssi_dbm"], -61);
  EXPECT_EQ(published[0]["is_calibrated"], true);
  EXPECT_EQ(published[0]["is_connected"], true);
  EXPECT_EQ(published[0]["battery_pct"], 80);
  EXPECT_EQ(published[0]["firmware_version"], 7);
}

TEST_F(SerialToBusTest, GloveStateBeforeAnyStatusHasBatteryAndFirmwareZero) {
  deliver(frame_packet(glove_data_packet()));
  const auto published = published_on(topics::kGloveState);
  ASSERT_EQ(published.size(), 1U);
  EXPECT_EQ(published[0]["battery_pct"], 0);
  EXPECT_EQ(published[0]["firmware_version"], 0);
}

TEST_F(SerialToBusTest, ANewerStatusIsUsedByTheNextGloveState) {
  serial::GloveStatusFwd status{};
  status.battery_pct = 80;
  deliver(joined({frame_packet(status), frame_packet(glove_data_packet())}));
  status.battery_pct = 75;
  deliver(joined({frame_packet(status), frame_packet(glove_data_packet())}));
  const auto published = published_on(topics::kGloveState);
  ASSERT_EQ(published.size(), 2U);
  EXPECT_EQ(published[1]["battery_pct"], 75);
}

TEST_F(SerialToBusTest, AnUnknownPacketTypeIsDroppedAndTheNextPacketIsRead) {
  const Bytes unknown = frame_payload(Bytes{99, 1, 2});
  deliver(joined({unknown, frame_packet(platform_state_packet())}));
  EXPECT_EQ(published_on(topics::kPlatformState).size(), 1U);
}

TEST_F(SerialToBusTest, APacketOfTheWrongSizeIsDroppedAndTheNextPacketIsRead) {
  const Bytes short_frame = frame_payload(Bytes{serial::MSG_PLATFORM_STATE, 1, 2, 3});
  deliver(joined({short_frame, frame_packet(platform_state_packet())}));
  EXPECT_EQ(published_on(topics::kPlatformState).size(), 1U);
}

TEST_F(SerialToBusTest, AnUnknownEnumCodeIsDroppedAndTheNextPacketIsRead) {
  serial::PlatformState bad = platform_state_packet();
  bad.fault = 42;
  deliver(joined({frame_packet(bad), frame_packet(platform_state_packet())}));
  EXPECT_EQ(published_on(topics::kPlatformState).size(), 1U);
}

TEST_F(SerialToBusTest, AValueTheBusRefusesDoesNotEndTheLoop) {
  serial::PlatformState bad = platform_state_packet();
  bad.tilt_x_deg = std::numeric_limits<float>::quiet_NaN();  // Bus::publish throws std::invalid_argument
  serial::GloveDataFwd glove = glove_data_packet();
  EXPECT_NO_THROW(deliver(joined({frame_packet(bad), frame_packet(platform_state_packet()), frame_packet(glove)})));
  EXPECT_EQ(published_on(topics::kPlatformState).size(), 1U);
  EXPECT_EQ(published_on(topics::kGloveState).size(), 1U);
}

TEST_F(SerialToBusTest, AFrameWithABrokenCrcIsDroppedAndTheNextPacketIsRead) {
  Bytes broken = frame_packet(platform_state_packet());
  broken[3] ^= 0x01;
  deliver(joined({broken, frame_packet(platform_state_packet())}));
  EXPECT_EQ(published_on(topics::kPlatformState).size(), 1U);
}

// ---- the game state and the gate, end to end through the bus

TEST_F(BusToSerialTest, AFreshGameStateSendsHostState) {
  send_game_state(msg::State::kPlaying, msg::Mode::kAi);
  EXPECT_EQ(take_sent(), Names{"HostState"});
}

TEST_F(BusToSerialTest, HostStateHoldsTheStateAndTheModeOfTheGameState) {
  send_game_state(msg::State::kPaused, msg::Mode::kSimple);
  const auto payloads = payloads_of(ports_.take_written());
  ASSERT_EQ(payloads.size(), 1U);
  const auto host_state = read_packet<serial::HostState>(payloads[0]);
  ASSERT_TRUE(host_state.has_value());
  EXPECT_EQ(host_state->state, static_cast<std::uint8_t>(ondos::State::Paused));
  EXPECT_EQ(host_state->mode, static_cast<std::uint8_t>(ondos::Mode::Simple));
}

TEST_F(BusToSerialTest, AnOldGameStateSendsNoHostState) {
  send_game_state(msg::State::kPlaying, msg::Mode::kGlove, 5000.0);
  EXPECT_EQ(take_sent(), kNothing);
}

TEST_F(BusToSerialTest, AGameStateFromTheFutureIsFresh) {
  send_game_state(msg::State::kPlaying, msg::Mode::kGlove, -2000.0);
  EXPECT_EQ(take_sent(), Names{"HostState"});
}

TEST_F(BusToSerialTest, ANewerAndThenAnOlderGameStateClosesTheGate) {
  send_game_state(msg::State::kPlaying, msg::Mode::kAi);
  send_ai_target(1.0, -1.0);
  EXPECT_EQ(take_sent(), (Names{"HostState", "TargetTilt"}));

  send_game_state(msg::State::kPlaying, msg::Mode::kAi, 5000.0);  // the last one counts, though it is older
  send_ai_target(1.0, -1.0);
  EXPECT_EQ(take_sent(), kNothing);
}

TEST_F(BusToSerialTest, TheGateClosesWhenNoNewGameStateComes) {
  send_game_state(msg::State::kPlaying, msg::Mode::kAi);
  take_sent();
  fakes::advance_s(kTooOld_ms / 1000.0);
  send_ai_target(1.0, -1.0);
  EXPECT_EQ(take_sent(), kNothing);
}

TEST_F(BusToSerialTest, ATargetOfTheTopicsModeInPlayingIsSent) {
  send_game_state(msg::State::kPlaying, msg::Mode::kAi);
  send_ai_target(1.5, -2.0);
  const auto payloads = payloads_of(ports_.take_written());
  ASSERT_EQ(payloads.size(), 2U);
  const auto target = read_packet<serial::TargetTilt>(payloads[1]);
  ASSERT_TRUE(target.has_value());
  EXPECT_EQ(value_of(target->target_tilt_x_deg), 1.5F);
  EXPECT_EQ(value_of(target->target_tilt_y_deg), -2.0F);
}

TEST_F(BusToSerialTest, TheControlTargetNeedsSimpleMode) {
  send_game_state(msg::State::kPlaying, msg::Mode::kSimple);
  send_control_target(1.0, 1.0);
  send_ai_target(1.0, 1.0);
  EXPECT_EQ(take_sent(), (Names{"HostState", "TargetTilt"}));
}

TEST_F(BusToSerialTest, ATargetInAnotherModeThanTheGameStatesIsNotSent) {
  send_game_state(msg::State::kPlaying, msg::Mode::kGlove);
  send_ai_target(1.0, 1.0);
  send_control_target(1.0, 1.0);
  EXPECT_EQ(take_sent(), Names{"HostState"});
}

TEST_F(BusToSerialTest, ATargetIsNotSentInAStateThatIsNotPlaying) {
  for (const msg::State state : {msg::State::kSetup, msg::State::kReady, msg::State::kPaused, msg::State::kFinished,
                                 msg::State::kEStop}) {
    send_game_state(state, msg::Mode::kAi);
    send_ai_target(1.0, 1.0);
  }
  EXPECT_EQ(take_sent(), (Names(5, "HostState")));
}

TEST_F(BusToSerialTest, ATargetOfAnotherMazeOrWithANullMazeIsNotSent) {
  send_game_state(msg::State::kPlaying, msg::Mode::kAi);
  send_ai_target(1.0, 1.0, "other");
  EXPECT_EQ(take_sent(), Names{"HostState"});
  send_game_state(msg::State::kPlaying, msg::Mode::kAi, 0.0, std::nullopt);
  send_ai_target(1.0, 1.0);
  EXPECT_EQ(take_sent(), Names{"HostState"});
}

TEST_F(BusToSerialTest, ATargetThatDoesNotFitAFloat32IsNotSent) {
  send_game_state(msg::State::kPlaying, msg::Mode::kAi);
  send_ai_target(1e300, 1.0);
  EXPECT_EQ(take_sent(), Names{"HostState"});
}

TEST_F(BusToSerialTest, AReplayTargetIsNeverSent) {
  send_game_state(msg::State::kPlaying, msg::Mode::kAi);
  msg::AiTargetTilt target;
  target.model_version = "test";
  target.maze_id = "m1";
  replay_.send_message(target);
  run_queued();
  EXPECT_EQ(take_sent(), Names{"HostState"});
}

TEST_F(BusToSerialTest, AReplayGameStateIsNeverUsed) {
  replay_.send_message(game_state_message(msg::State::kPlaying, msg::Mode::kAi));
  run_queued();
  EXPECT_EQ(take_sent(), kNothing);
}

// ---- warnings

TEST_F(BusToSerialTest, AWarningNeedsAFreshGameStateInGloveMode) {
  send_game_state(msg::State::kPlaying, msg::Mode::kGlove, 5000.0);
  send_warning(msg::WarningKind::kNotMoving, 50.0);
  EXPECT_EQ(take_sent(), kNothing);

  send_game_state(msg::State::kPlaying, msg::Mode::kGlove);
  send_warning(msg::WarningKind::kNotMoving, 50.0);
  EXPECT_EQ(take_sent(), (Names{"HostState", "Warning"}));

  fakes::advance_s(kTooOld_ms / 1000.0);  // the same game/state ages while no new one comes
  send_warning(msg::WarningKind::kNotMoving, 50.0);
  EXPECT_EQ(take_sent(), kNothing);
}

TEST_F(BusToSerialTest, AWarningIsSentInGloveModeInAnyState) {
  send_game_state(msg::State::kPaused, msg::Mode::kGlove);
  send_warning(msg::WarningKind::kAwayFromExit, 80.0);
  EXPECT_EQ(take_sent(), (Names{"HostState", "Warning"}));
}

TEST_F(BusToSerialTest, AWarningIsNotSentInAiOrSimpleMode) {
  send_game_state(msg::State::kPlaying, msg::Mode::kAi);
  send_warning(msg::WarningKind::kNotMoving, 50.0);
  send_game_state(msg::State::kPlaying, msg::Mode::kSimple);
  send_warning(msg::WarningKind::kNotMoving, 50.0);
  EXPECT_EQ(take_sent(), (Names{"HostState", "HostState"}));
}

TEST_F(BusToSerialTest, WarningIntensityRoundsLikePythonsRound) {
  send_game_state(msg::State::kPlaying, msg::Mode::kGlove);
  take_sent();
  std::vector<std::uint8_t> sent;
  for (const double intensity : {0.5, 1.5, 2.5, 50.5, 99.5}) {
    send_warning(msg::WarningKind::kNotMoving, intensity);
    const auto payloads = payloads_of(ports_.take_written());
    ASSERT_EQ(payloads.size(), 1U);
    sent.push_back(read_packet<serial::Warning>(payloads[0])->intensity_pct);
  }
  EXPECT_EQ(sent, (std::vector<std::uint8_t>{0, 2, 2, 50, 100}));
}

// ---- commands

TEST_F(BusToSerialTest, ThreeCommandsAreForTheBoard) {
  send_command(msg::Command::kEStop);
  send_command(msg::Command::kClearEStop);
  send_command(msg::Command::kCalibrateGlove);
  EXPECT_EQ(take_sent(), (Names{"Command:e_stop", "Command:clear_e_stop", "Command:calibrate_glove"}));
}

TEST_F(BusToSerialTest, TheOtherCommandsAreNotForTheBridge) {
  for (const msg::Command command :
       {msg::Command::kStart, msg::Command::kPause, msg::Command::kResume, msg::Command::kStop,
        msg::Command::kNewGame, msg::Command::kSetMode, msg::Command::kReadMaze, msg::Command::kCalibrateCamera,
        msg::Command::kReplay, msg::Command::kReplayPause, msg::Command::kReplayResume, msg::Command::kReplayStop}) {
    send_command(command);
  }
  EXPECT_EQ(take_sent(), kNothing);
}

TEST_F(BusToSerialTest, ACalibrateGloveWhileThePortIsLostIsNeverSentLater) {
  ports_.pull_cable();
  send_command(msg::Command::kCalibrateGlove);
  send_command(msg::Command::kClearEStop);
  ports_.take_written();
  run_for(kReconnectInterval);
  EXPECT_EQ(take_sent(), Names{"Settings"});
}

// ---- the e_stop, end to end

TEST_F(BusToSerialTest, AnEStopSavedWhileThePortIsLostGoesFirstAfterReconnecting) {
  ports_.pull_cable();
  send_command(msg::Command::kEStop);
  ports_.take_written();
  run_for(kReconnectInterval);
  const Bytes written = ports_.take_written();
  EXPECT_EQ(written.front(), 0x00);
  EXPECT_EQ(names_of(written), (Names{"Command:e_stop", "Settings"}));
}

TEST_F(BusToSerialTest, SliderMessagesMeanwhileDoNotGoBeforeTheSavedEStop) {
  ports_.pull_cable();
  send_command(msg::Command::kEStop);
  for (int move = 0; move < 8; ++move) {
    send_variables(kPlatformKey, {{"max_tilt_deg", static_cast<double>(move)}});
    run_for(milliseconds(100));
  }
  ports_.take_written();
  run_for(kReconnectInterval);
  const Names sent = take_sent();
  ASSERT_GE(sent.size(), 2U);
  EXPECT_EQ(sent[0], "Command:e_stop");
  EXPECT_EQ(sent[1], "Settings");
}

TEST_F(BusToSerialTest, AnEStopOnAPortThatFailsBeforeTheBoardReportedIsSentFirstAfterReconnecting) {
  send_command(msg::Command::kEStop);
  ports_.take_written();
  ports_.pull_cable();
  run_for(kReconnectInterval);
  EXPECT_EQ(take_sent(), (Names{"Command:e_stop", "Settings"}));
}

TEST_F(BusToSerialTest, AnEStopTheBoardReportedIsNotSentAgain) {
  send_command(msg::Command::kEStop);
  run_for(milliseconds(250));
  serial::PlatformState state = platform_state_packet();
  state.is_e_stop = 1;
  ports_.deliver(frame_packet(state));
  run_queued();
  ports_.take_written();
  ports_.pull_cable();
  run_for(kReconnectInterval);
  EXPECT_EQ(take_sent(), Names{"Settings"});
}

TEST_F(BusToSerialTest, AReportWithinTheMinimumDelayDoesNotConfirmTheEStop) {
  send_command(msg::Command::kEStop);
  run_for(milliseconds(50));
  serial::PlatformState state = platform_state_packet();
  state.is_e_stop = 1;
  ports_.deliver(frame_packet(state));
  run_queued();
  ports_.take_written();
  ports_.pull_cable();
  run_for(kReconnectInterval);
  EXPECT_EQ(take_sent(), (Names{"Command:e_stop", "Settings"}));
}

// ---- variables (IF-07)

TEST_F(BusToSerialTest, AChangedVariableSendsSettingsOnceAndRepublishesTheSpec) {
  send_variables(kPlatformKey, {{"max_tilt_deg", 9.0}});
  EXPECT_EQ(take_sent(), Names{"Settings"});
  const auto specs = published_on(topics::variables_spec(kPlatformKey));
  ASSERT_EQ(specs.size(), 2U);  // the one of start and the new one
  EXPECT_EQ(specs[1]["variables"][0]["value"], 9.0);
}

TEST_F(BusToSerialTest, SeveralChangesInOneMessageSendOneSettings) {
  send_variables(kPlatformKey, {{"max_tilt_deg", 9.0}, {"glove_gain", 2.0}, {"max_tilt_speed_deg_s", 90.0}});
  EXPECT_EQ(take_sent(), Names{"Settings"});
}

TEST_F(BusToSerialTest, NoChangeSendsNoSettingsButTheSpecIsPublishedAgain) {
  send_variables(kPlatformKey, {{"max_tilt_deg", 12.0}});
  EXPECT_EQ(take_sent(), kNothing);
  EXPECT_EQ(published_on(topics::variables_spec(kPlatformKey)).size(), 2U);
}

TEST_F(BusToSerialTest, ADroppedValueSnapsBackInTheSpec) {
  send_variables(kPlatformKey, {{"max_tilt_deg", "twelve"}});
  EXPECT_EQ(take_sent(), kNothing);
  const auto specs = published_on(topics::variables_spec(kPlatformKey));
  ASSERT_EQ(specs.size(), 2U);
  EXPECT_EQ(specs[1]["variables"][0]["value"], 12.0);
}

TEST_F(BusToSerialTest, AClampedValueIsInTheSpecAndInSettings) {
  send_variables(kPlatformKey, {{"max_tilt_speed_deg_s", 500}});
  const auto payloads = payloads_of(ports_.take_written());
  ASSERT_EQ(payloads.size(), 1U);
  EXPECT_EQ(value_of(read_packet<serial::Settings>(payloads[0])->max_tilt_speed_deg_s), 120.0F);
  const auto specs = published_on(topics::variables_spec(kPlatformKey));
  EXPECT_EQ(specs.back()["variables"][1]["value"], 120.0);
}

TEST_F(BusToSerialTest, TheGloveKeyChangesTheGloveVariablesAndItsOwnSpec) {
  send_variables(kGloveKey, {{"is_vibration_enabled", false}, {"vibration_intensity_pct", 40}});
  EXPECT_EQ(take_sent(), Names{"Settings"});
  EXPECT_EQ(published_on(topics::variables_spec(kGloveKey)).size(), 2U);
  EXPECT_EQ(published_on(topics::variables_spec(kPlatformKey)).size(), 1U);
}

TEST_F(BusToSerialTest, ARetainedCsVariablesMessageIsIgnored) {
  send_variables(kPlatformKey, {{"max_tilt_deg", 9.0}});
  take_sent();
  // The broker keeps cs/variables (retained); a bridge that starts later must not take it (bus fix 3).
  bridge_.reset();
  PlatformBridgeConfig config = make_config();
  config.variables_file = folder_.path() / "another_file.json";
  make_bridge(config);
  bridge_->start();
  run_queued();
  const auto payloads = payloads_of(ports_.take_written());
  ASSERT_FALSE(payloads.empty());
  EXPECT_EQ(value_of(read_packet<serial::Settings>(payloads[0])->max_tilt_deg), 12.0F);
}

// ---- replies (IF-07)

class ReplyTest : public BusToSerialTest {
 protected:
  static constexpr milliseconds kLongerThanMinReportDelay{150};
  static constexpr milliseconds kJustAfterTimeout{constants::kEStopConfirmTimeoutMs + 1};

  void SetUp() override {
    BusToSerialTest::SetUp();
    // Where each write to the port happens among the replies: how many replies existed at the time.
    ports_.set_on_write([this] { replies_before_write_.push_back(replies().size()); });
  }

  [[nodiscard]] static std::vector<Json> replies() { return published_on(topics::sys_reply(kProgramName)); }

  [[nodiscard]] static std::vector<std::string> results() {
    std::vector<std::string> results;
    for (const Json& reply : replies()) {
      results.push_back(reply.at("result").get<std::string>());
    }
    return results;
  }

  // The board reports the E-stop (or its end) after the bridge has sent a command.
  void report_e_stop(bool is_e_stop) {
    serial::PlatformState state = platform_state_packet();
    state.is_e_stop = is_e_stop ? 1 : 0;
    ports_.deliver(frame_packet(state));
    run_queued();
  }

  void report_glove(bool is_calibrated) {
    serial::GloveDataFwd data = glove_data_packet();
    data.is_calibrated = is_calibrated ? 1 : 0;
    ports_.deliver(frame_packet(data));
    run_queued();
  }

  std::vector<std::size_t> replies_before_write_;
};

const Names kAcceptedThenDone{"accepted", "done"};
const Names kAcceptedThenFailed{"accepted", "failed"};

TEST_F(ReplyTest, AnEStopIsAcceptedAfterItIsWrittenAndDoneWhenThePlatformReportsIt) {
  send_command(msg::Command::kEStop, "req-1");
  EXPECT_EQ(take_sent(), Names{"Command:e_stop"});
  EXPECT_EQ(replies_before_write_, std::vector<std::size_t>{0U});  // the reply came after the write
  ASSERT_EQ(replies().size(), 1U);
  const Json accepted = replies()[0];
  EXPECT_EQ(accepted["writer"], "bridge");
  EXPECT_EQ(accepted["request_id"], "req-1");
  EXPECT_EQ(accepted["cmd"], "e_stop");
  EXPECT_EQ(accepted["result"], "accepted");
  EXPECT_TRUE(accepted["reason"].is_null());

  run_for(kLongerThanMinReportDelay);
  report_e_stop(true);
  EXPECT_EQ(results(), kAcceptedThenDone);
  EXPECT_EQ(replies()[1]["cmd"], "e_stop");
  EXPECT_TRUE(replies()[1]["reason"].is_null());
  run_for(kJustAfterTimeout);
  EXPECT_EQ(results().size(), 2U);  // no failed after done
}

// The bridge replies before it publishes: the Bus throws for a NaN tilt, and the confirmation must not be lost.
TEST_F(ReplyTest, AnEStopIsDoneEvenWhenTheBusRefusesThePlatformState) {
  send_command(msg::Command::kEStop, "req-1");
  run_for(kLongerThanMinReportDelay);
  serial::PlatformState state = platform_state_packet();
  state.is_e_stop = 1;
  state.tilt_x_deg = std::numeric_limits<float>::quiet_NaN();
  ports_.deliver(frame_packet(state));
  run_queued();
  EXPECT_TRUE(published_on(topics::kPlatformState).empty());  // refused by the Bus
  EXPECT_EQ(results(), kAcceptedThenDone);
}

TEST_F(ReplyTest, ACalibrationIsDoneEvenWhenTheBusRefusesTheGloveState) {
  report_glove(false);
  send_command(msg::Command::kCalibrateGlove, "req-1");
  const auto glove_states_before = published_on(topics::kGloveState).size();
  serial::GloveDataFwd data = glove_data_packet();
  data.is_calibrated = 1;
  data.hand_tilt_x_deg = std::numeric_limits<float>::quiet_NaN();
  ports_.deliver(frame_packet(data));
  run_queued();
  EXPECT_EQ(published_on(topics::kGloveState).size(), glove_states_before);  // refused by the Bus
  EXPECT_EQ(results(), kAcceptedThenDone);
}

TEST_F(ReplyTest, AnEStopFailsWithoutAReport) {
  send_command(msg::Command::kEStop, "req-1");
  run_for(kJustAfterTimeout);
  EXPECT_EQ(results(), kAcceptedThenFailed);
  EXPECT_EQ(replies()[1]["reason"], "no report from the platform");
}

TEST_F(ReplyTest, AnEStopThatTheBoardDoesNotReportSaysSo) {
  send_command(msg::Command::kEStop, "req-1");
  run_for(kLongerThanMinReportDelay);
  report_e_stop(false);
  run_for(kJustAfterTimeout);
  EXPECT_EQ(results(), kAcceptedThenFailed);
  EXPECT_EQ(replies()[1]["reason"], "the platform does not report the E-stop");
}

TEST_F(ReplyTest, AClearEStopIsAcceptedAndDoneWhenThePlatformReportsNoEStop) {
  send_command(msg::Command::kClearEStop, "req-1");
  EXPECT_EQ(take_sent(), Names{"Command:clear_e_stop"});
  EXPECT_EQ(replies_before_write_.size(), 1U);
  run_for(kLongerThanMinReportDelay);
  report_e_stop(false);
  EXPECT_EQ(results(), kAcceptedThenDone);
  EXPECT_EQ(replies()[1]["cmd"], "clear_e_stop");
}

TEST_F(ReplyTest, AClearEStopFailsWhileThePlatformStillReportsTheEStop) {
  send_command(msg::Command::kClearEStop, "req-1");
  run_for(kLongerThanMinReportDelay);
  report_e_stop(true);
  run_for(kJustAfterTimeout);
  EXPECT_EQ(results(), kAcceptedThenFailed);
  EXPECT_EQ(replies()[1]["reason"], "the platform still reports the E-stop");
}

TEST_F(ReplyTest, TwoEStopsAtOnceEachGetTheirOwnReplies) {
  send_command(msg::Command::kEStop, "req-1");
  run_for(milliseconds(500));
  send_command(msg::Command::kClearEStop, "req-2");
  run_for(kLongerThanMinReportDelay);
  report_e_stop(true);  // done for req-1, a contradiction for req-2
  run_for(milliseconds(1000));
  std::vector<std::string> lines;
  for (const Json& reply : replies()) {
    lines.push_back(reply.at("request_id").get<std::string>() + " " + reply.at("result").get<std::string>());
  }
  EXPECT_EQ(lines, (Names{"req-1 accepted", "req-2 accepted", "req-1 done", "req-2 failed"}));
}

TEST_F(ReplyTest, AnEStopWhileThePortIsLostIsAcceptedWithTheReasonAndDoneAfterTheReconnect) {
  ports_.pull_cable();
  run_for(milliseconds(500));  // the port is back 500 ms after the command
  send_command(msg::Command::kEStop, "req-1");
  ASSERT_EQ(replies().size(), 1U);
  EXPECT_EQ(replies()[0]["result"], "accepted");
  EXPECT_EQ(replies()[0]["reason"], "the serial port is not available, the e_stop is sent first after reconnecting");

  run_for(milliseconds(650));  // the e_stop is written at 500 ms, the board reports at 650 ms
  EXPECT_EQ(take_sent().front(), "Command:e_stop");
  report_e_stop(true);
  EXPECT_EQ(results(), kAcceptedThenDone);
}

// The port comes back one second after it was lost, which is also the time of the wait, and the board needs more time
// after the written e_stop to report it: a port lost at the moment of the command can never be answered with done.
TEST_F(ReplyTest, AnEStopWhileThePortIsLostFailsIfTheReconnectComesAtTheTimeout) {
  ports_.pull_cable();
  send_command(msg::Command::kEStop, "req-1");
  run_for(kJustAfterTimeout);
  EXPECT_EQ(results(), kAcceptedThenFailed);
  EXPECT_EQ(replies()[1]["reason"], "no report from the platform");
  EXPECT_EQ(names_of(ports_.take_written()).front(), "Command:e_stop");  // the e_stop still reaches the board
}

TEST_F(ReplyTest, AClearEStopOrACalibrationWhileThePortIsLostIsRejectedOnceAndNeverSent) {
  ports_.pull_cable();
  send_command(msg::Command::kClearEStop, "req-1");
  send_command(msg::Command::kCalibrateGlove, "req-2");
  ASSERT_EQ(replies().size(), 2U);
  for (const Json& reply : replies()) {
    EXPECT_EQ(reply["result"], "rejected");
    EXPECT_EQ(reply["reason"], "the serial port is not available");
  }
  EXPECT_EQ(replies()[0]["cmd"], "clear_e_stop");
  EXPECT_EQ(replies()[1]["cmd"], "calibrate_glove");
  run_for(milliseconds(5000));
  EXPECT_EQ(replies().size(), 2U);  // no later reply
  const Names sent = take_sent();
  EXPECT_EQ(std::count(sent.begin(), sent.end(), "Command:clear_e_stop"), 0);
  EXPECT_EQ(std::count(sent.begin(), sent.end(), "Command:calibrate_glove"), 0);
}

TEST_F(ReplyTest, ACalibrationOfAnUncalibratedGloveIsDoneWhenTheGloveReportsCalibrated) {
  report_glove(false);
  send_command(msg::Command::kCalibrateGlove, "req-1");
  EXPECT_EQ(take_sent(), Names{"Command:calibrate_glove"});
  EXPECT_EQ(results(), Names{"accepted"});
  report_glove(false);
  EXPECT_EQ(results(), Names{"accepted"});
  report_glove(true);
  EXPECT_EQ(results(), kAcceptedThenDone);
  EXPECT_EQ(replies()[1]["cmd"], "calibrate_glove");
  run_for(milliseconds(60000));
  EXPECT_EQ(results().size(), 2U);  // it never fails
}

TEST_F(ReplyTest, ACalibrationOfACalibratedGloveStopsAtAccepted) {
  report_glove(true);
  send_command(msg::Command::kCalibrateGlove, "req-1");
  report_glove(false);
  report_glove(true);
  EXPECT_EQ(results(), Names{"accepted"});
}

TEST_F(ReplyTest, ACalibrationWithoutAKnownGloveStopsAtAccepted) {
  send_command(msg::Command::kCalibrateGlove, "req-1");
  report_glove(true);
  EXPECT_EQ(results(), Names{"accepted"});
}

TEST_F(ReplyTest, AnotherProgramsCommandGetsNoReply) {
  for (const msg::Command command :
       {msg::Command::kStart, msg::Command::kPause, msg::Command::kResume, msg::Command::kStop,
        msg::Command::kNewGame, msg::Command::kSetMode, msg::Command::kReadMaze, msg::Command::kCalibrateCamera,
        msg::Command::kSetTarget, msg::Command::kReplay, msg::Command::kReplayPause, msg::Command::kReplayResume,
        msg::Command::kReplayStop}) {
    send_command(command, "req-1");
  }
  EXPECT_TRUE(replies().empty());
}

TEST_F(ReplyTest, WithoutARequestIdTheBridgeSendsNoReplyAndDoesTheSameElse) {
  send_command(msg::Command::kEStop);
  send_command(msg::Command::kClearEStop);
  send_command(msg::Command::kCalibrateGlove);
  ports_.pull_cable();
  send_command(msg::Command::kClearEStop);
  run_for(milliseconds(5000));
  EXPECT_TRUE(replies().empty());
  EXPECT_EQ(take_sent().front(), "Command:e_stop");
}

TEST_F(ReplyTest, StoppingTheBridgeCancelsTheOpenWaitsWithoutAReply) {
  send_command(msg::Command::kEStop, "req-1");
  bridge_->stop();
  run_for(kJustAfterTimeout);
  EXPECT_EQ(results(), Names{"accepted"});
}

// ---- the replies to cs/variables/<key>

class VariablesReplyTest : public ReplyTest {
 protected:
  // The index of the first message on a topic among everything the bus received since the start.
  static std::size_t position_of(std::string_view topic, std::size_t from = 0) {
    const auto published = fakes::published();
    for (std::size_t i = from; i < published.size(); ++i) {
      if (published[i].topic == topic) {
        return i;
      }
    }
    return published.size();
  }
};

TEST_F(VariablesReplyTest, AChangedValueIsDoneWithoutAReasonAndAfterSettingsAndTheSpec) {
  send_variables(kPlatformKey, {{"max_tilt_deg", 9.0}, {"request_id", "var-1"}});
  EXPECT_EQ(take_sent(), Names{"Settings"});
  EXPECT_EQ(replies_before_write_.size(), 1U);
  EXPECT_EQ(replies_before_write_[0], 0U);  // Settings before the reply
  ASSERT_EQ(replies().size(), 1U);
  const Json reply = replies()[0];
  EXPECT_EQ(reply["writer"], "bridge");
  EXPECT_EQ(reply["request_id"], "var-1");
  EXPECT_TRUE(reply["cmd"].is_null());
  EXPECT_EQ(reply["result"], "done");
  EXPECT_TRUE(reply["reason"].is_null());
  const std::string spec_topic = topics::variables_spec(kPlatformKey);
  const std::size_t new_spec = position_of(spec_topic, position_of(spec_topic) + 1);
  EXPECT_LT(new_spec, position_of(topics::sys_reply(kProgramName)));  // the spec before the reply
}

TEST_F(VariablesReplyTest, ALimitedValueIsDoneWithTheReasonInPlainNumbers) {
  send_variables(kPlatformKey, {{"max_tilt_deg", 20}, {"request_id", "var-1"}});
  send_variables(kPlatformKey, {{"max_tilt_deg", 20.5}, {"request_id", "var-2"}});
  send_variables(kPlatformKey, {{"max_tilt_deg", 1e300}, {"request_id", "var-3"}});
  send_variables(kGloveKey, {{"vibration_intensity_pct", 1e300}, {"request_id", "var-4"}});
  ASSERT_EQ(replies().size(), 4U);
  for (const Json& reply : replies()) {
    EXPECT_EQ(reply["result"], "done");
  }
  EXPECT_EQ(replies()[0]["reason"], "max_tilt_deg: 20 limited to 15");
  EXPECT_EQ(replies()[1]["reason"], "max_tilt_deg: 20.5 limited to 15");
  EXPECT_EQ(replies()[2]["reason"], "max_tilt_deg: 1e+300 limited to 15");
  EXPECT_EQ(replies()[3]["reason"], "vibration_intensity_pct: 1e+300 limited to 100");
}

TEST_F(VariablesReplyTest, AWrongTypeIsRejectedWithTheReasonAndNothingIsSent) {
  send_variables(kPlatformKey, {{"max_tilt_deg", "twelve"}, {"request_id", "var-1"}});
  EXPECT_EQ(take_sent(), kNothing);
  ASSERT_EQ(replies().size(), 1U);
  EXPECT_EQ(replies()[0]["result"], "rejected");
  EXPECT_EQ(replies()[0]["reason"], "max_tilt_deg: expected a number, refused");
  EXPECT_TRUE(replies()[0]["cmd"].is_null());
}

TEST_F(VariablesReplyTest, OneGoodAndOneBadValueAreDoneWithTheBadOneAsTheReason) {
  send_variables(kPlatformKey, {{"max_tilt_deg", 9.0}, {"glove_gain", "high"}, {"request_id", "var-1"}});
  EXPECT_EQ(take_sent(), Names{"Settings"});
  ASSERT_EQ(replies().size(), 1U);
  EXPECT_EQ(replies()[0]["result"], "done");
  EXPECT_EQ(replies()[0]["reason"], "glove_gain: expected a number, refused");
}

TEST_F(VariablesReplyTest, SeveralTextsAreJoinedWithASemicolon) {
  send_variables(kPlatformKey, {{"max_tilt_deg", 20}, {"glove_gain", "high"}, {"request_id", "var-1"}});
  ASSERT_EQ(replies().size(), 1U);
  EXPECT_EQ(replies()[0]["reason"], "max_tilt_deg: 20 limited to 15; glove_gain: expected a number, refused");
}

TEST_F(VariablesReplyTest, TheSameValueAsBeforeIsDoneAndSendsNoSettings) {
  send_variables(kPlatformKey, {{"max_tilt_deg", 12.0}, {"request_id", "var-1"}});
  EXPECT_EQ(take_sent(), kNothing);
  ASSERT_EQ(replies().size(), 1U);
  EXPECT_EQ(replies()[0]["result"], "done");
  EXPECT_TRUE(replies()[0]["reason"].is_null());
}

TEST_F(VariablesReplyTest, AMessageWithoutAVariableOfTheKeyIsRejected) {
  send_variables(kPlatformKey, {{"request_id", "var-1"}});  // the Bus refuses a name that is not of the key
  ASSERT_EQ(replies().size(), 1U);
  EXPECT_EQ(replies()[0]["result"], "rejected");
  EXPECT_EQ(replies()[0]["reason"], "no variable of the key platform in the message");
}

TEST_F(VariablesReplyTest, WhileThePortIsLostTheReasonSaysTheSettingsAreSentAfterReconnecting) {
  ports_.pull_cable();
  send_variables(kPlatformKey, {{"max_tilt_deg", 9.0}, {"request_id", "var-1"}});
  send_variables(kPlatformKey, {{"max_tilt_deg", 20}, {"request_id", "var-2"}});
  send_variables(kPlatformKey, {{"max_tilt_deg", "x"}, {"request_id", "var-3"}});
  ASSERT_EQ(replies().size(), 3U);
  EXPECT_EQ(replies()[0]["result"], "done");
  EXPECT_EQ(replies()[0]["reason"], "the serial port is not available, the settings are sent after reconnecting");
  EXPECT_EQ(replies()[1]["reason"],
            "max_tilt_deg: 20 limited to 15; the serial port is not available, the settings are sent after "
            "reconnecting");
  EXPECT_EQ(replies()[2]["result"], "rejected");  // nothing changed, so nothing is waiting for the port
  EXPECT_EQ(replies()[2]["reason"], "max_tilt_deg: expected a number, refused");
}

TEST_F(VariablesReplyTest, WithoutARequestIdOrWithANullOneThereIsNoReply) {
  send_variables(kPlatformKey, {{"max_tilt_deg", 9.0}});
  send_variables(kPlatformKey, {{"max_tilt_deg", 8.0}, {"request_id", nullptr}});
  send_variables(kGloveKey, {{"vibration_intensity_pct", "x"}, {"request_id", nullptr}});
  EXPECT_TRUE(replies().empty());
  EXPECT_EQ(published_on(topics::variables_spec(kPlatformKey)).size(), 3U);  // the rest is as before
}

TEST_F(VariablesReplyTest, TheGloveKeyIsAnsweredToo) {
  send_variables(kGloveKey, {{"is_vibration_enabled", false}, {"request_id", "var-1"}});
  ASSERT_EQ(replies().size(), 1U);
  EXPECT_EQ(replies()[0]["result"], "done");
}

}  // namespace
}  // namespace ondos::bridge
