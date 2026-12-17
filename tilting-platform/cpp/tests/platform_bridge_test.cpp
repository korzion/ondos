// PlatformBridge with the fake bus, the fake serial port and virtual time: the Python tests of the bridge, and the
// rules of IF-02 and IF-07 written as tests.
#include <gtest/gtest.h>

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

}  // namespace
}  // namespace ondos::bridge
