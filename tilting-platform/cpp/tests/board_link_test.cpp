// BoardLink: the reconnect, and the e_stop that may not have arrived. No bus: the link talks to a fake serial port.
#include <gtest/gtest.h>

#include <chrono>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "board_link.h"
#include "bridge_fixture.h"
#include "fake_serial_link.h"
#include "ondos/fakes/fakes.h"

namespace ondos::bridge {
namespace {

using std::chrono::milliseconds;
using Names = std::vector<std::string>;

const Bytes kHostStateFrame = {0x03, 0x1E, 0x02, 0x03, 0x9C, 0xF2, 0x00};  // computed by Python (shared/protocol)
const Bytes kHostStatePayload = {0x1E, 0x02, 0x00};
constexpr milliseconds kLongerThanMinReportDelay{150};
constexpr milliseconds kShorterThanMinReportDelay{50};

// What the bridge logs while it exists (log.h writes to std::clog).
class LogCapture {
 public:
  LogCapture() : previous_(std::clog.rdbuf(text_.rdbuf())) {}
  ~LogCapture() { std::clog.rdbuf(previous_); }
  LogCapture(const LogCapture&) = delete;
  LogCapture& operator=(const LogCapture&) = delete;

  [[nodiscard]] std::string text() const { return text_.str(); }

 private:
  std::ostringstream text_;
  std::streambuf* previous_;
};

class BoardLinkTest : public ::testing::Test {
 protected:
  void SetUp() override { fakes::reset(); }

  void open_link() {
    BoardLinkHandlers handlers;
    handlers.on_payload = [this](const Bytes& payload) { payloads_.push_back(payload); };
    handlers.on_reconnected = [this] {
      ++reconnected_count_;
      link_->send(host_state_packet(msg::State::kReady, msg::Mode::kAi));  // the bridge sends Settings here
    };
    link_ = std::make_unique<BoardLink>(loop_, "COM5", ports_.opener(), std::move(handlers));
    link_->open();
  }

  void lose_port_and_reconnect() {
    ports_.pull_cable();
    run_for(loop_, kReconnectInterval);
  }

  // The board reports is_e_stop = true after a time on the latest port.
  void report_e_stop_after(milliseconds time) {
    run_for(loop_, time);
    link_->report_e_stop_state(true);
  }

  Names written_names() { return names_of(ports_.take_written()); }

  EventLoop loop_;
  FakeSerialPorts ports_;
  std::vector<Bytes> payloads_;
  int reconnected_count_ = 0;
  std::unique_ptr<BoardLink> link_;
};

TEST_F(BoardLinkTest, EveryOpenStartsWithAZeroByte) {
  open_link();
  lose_port_and_reconnect();
  ASSERT_EQ(ports_.open_count(), 2U);
  EXPECT_EQ(ports_.port(0).written, Bytes{0x00});
  EXPECT_EQ(ports_.port(1).written.front(), 0x00);
}

TEST_F(BoardLinkTest, AFailedFirstOpenThrowsAndKeepsNothing) {
  ports_.set_can_open(false);
  BoardLink link(loop_, "COM5", ports_.opener(), {});
  EXPECT_THROW(link.open(), std::system_error);
  EXPECT_FALSE(link.send(host_state_packet(msg::State::kReady, msg::Mode::kAi)));
  run_for(loop_, milliseconds(5000));  // no reconnect is tried: the bridge does not start
  EXPECT_EQ(ports_.open_attempt_count(), 1U);
}

TEST_F(BoardLinkTest, APacketIsWrittenToTheOpenPort) {
  open_link();
  ports_.take_written();
  EXPECT_TRUE(link_->send(host_state_packet(msg::State::kPlaying, msg::Mode::kGlove)));
  EXPECT_EQ(ports_.take_written(), (Bytes{0x03, 0x1E, 0x02, 0x03, 0x9C, 0xF2, 0x00}));
}

TEST_F(BoardLinkTest, BytesFromTheBoardGiveTheirPayloads) {
  open_link();
  ports_.deliver(kHostStateFrame);
  ASSERT_EQ(payloads_.size(), 1U);
  EXPECT_EQ(payloads_[0], kHostStatePayload);
}

TEST_F(BoardLinkTest, ALostPortIsOpenedAgainAfterOneSecond) {
  open_link();
  ports_.pull_cable();
  run_for(loop_, milliseconds(999));
  EXPECT_EQ(ports_.open_attempt_count(), 1U);
  run_for(loop_, milliseconds(2));
  EXPECT_EQ(ports_.open_attempt_count(), 2U);
  EXPECT_EQ(reconnected_count_, 1);
}

TEST_F(BoardLinkTest, TheReconnectIsTriedOnceASecondUntilThePortOpens) {
  open_link();
  ports_.set_can_open(false);
  ports_.pull_cable();
  run_for(loop_, milliseconds(3500));
  EXPECT_EQ(ports_.open_attempt_count(), 4U);  // the first open, then three tries
  EXPECT_EQ(reconnected_count_, 0);

  ports_.set_can_open(true);
  run_for(loop_, kReconnectInterval);
  EXPECT_EQ(ports_.open_count(), 2U);
  EXPECT_EQ(reconnected_count_, 1);
  run_for(loop_, milliseconds(5000));
  EXPECT_EQ(ports_.open_attempt_count(), 5U);  // no more tries once it is open
}

TEST_F(BoardLinkTest, ReadingContinuesOnTheNewPort) {
  open_link();
  lose_port_and_reconnect();
  ports_.deliver(kHostStateFrame);
  ASSERT_EQ(payloads_.size(), 1U);
  EXPECT_EQ(payloads_[0], kHostStatePayload);
}

TEST_F(BoardLinkTest, AHalfFrameOfTheOldPortIsDropped) {
  open_link();
  const Bytes first_half(kHostStateFrame.begin(), kHostStateFrame.begin() + 3);
  const Bytes second_half(kHostStateFrame.begin() + 3, kHostStateFrame.end());
  ports_.deliver(first_half);
  lose_port_and_reconnect();
  ports_.deliver(second_half);
  EXPECT_TRUE(payloads_.empty());
  ports_.deliver(kHostStateFrame);
  EXPECT_EQ(payloads_.size(), 1U);
}

TEST_F(BoardLinkTest, PacketsAreDroppedWhileThePortIsLostAndNeverSentLater) {
  open_link();
  ports_.pull_cable();
  EXPECT_FALSE(link_->send(command_packet(ondos::SerialCommand::ClearEStop)));
  EXPECT_FALSE(link_->send(host_state_packet(msg::State::kReady, msg::Mode::kAi)));
  ports_.take_written();
  run_for(loop_, kReconnectInterval);
  EXPECT_EQ(written_names(), Names{"HostState"});  // only the one the handler sent after the reconnect
  EXPECT_EQ(ports_.port(1).written.front(), 0x00);
}

TEST_F(BoardLinkTest, CloseStopsTheReconnect) {
  open_link();
  ports_.pull_cable();
  link_->close();
  run_for(loop_, milliseconds(5000));
  EXPECT_EQ(ports_.open_attempt_count(), 1U);
}

TEST_F(BoardLinkTest, DestroyingTheLinkStopsTheReconnect) {
  open_link();
  ports_.pull_cable();
  link_.reset();
  run_for(loop_, milliseconds(5000));
  EXPECT_EQ(ports_.open_attempt_count(), 1U);
}

// ---- a port that stays open but sends nothing (seen on the real board on 21 Dec)

TEST_F(BoardLinkTest, APortThatGoesSilentIsOpenedAgain) {
  open_link();
  ports_.deliver(kHostStateFrame);
  LogCapture log;
  run_for(loop_, kSilentPortTimeout + kReconnectInterval + milliseconds(50));
  EXPECT_EQ(ports_.open_count(), 2U);
  EXPECT_FALSE(ports_.port(0).is_open);
  EXPECT_EQ(reconnected_count_, 1);
  EXPECT_NE(log.text().find("no packet"), std::string::npos);
}

TEST_F(BoardLinkTest, APortThatStaysSilentIsOpenedAgainAndAgain) {
  open_link();
  ports_.deliver(kHostStateFrame);
  run_for(loop_, 2 * (kSilentPortTimeout + kReconnectInterval) + milliseconds(100));
  EXPECT_EQ(ports_.open_count(), 3U);
}

TEST_F(BoardLinkTest, ABoardThatSendsKeepsItsPort) {
  open_link();
  for (int i = 0; i < 4; ++i) {
    ports_.deliver(kHostStateFrame);
    run_for(loop_, kSilentPortTimeout - milliseconds(500));
  }
  EXPECT_EQ(ports_.open_attempt_count(), 1U);
}

TEST_F(BoardLinkTest, BytesWithoutACompletePacketDoNotCount) {
  open_link();
  ports_.deliver(kHostStateFrame);
  run_for(loop_, kSilentPortTimeout - milliseconds(500));
  ports_.deliver(Bytes{0x05, 0x01, 0x02, 0x00});
  run_for(loop_, milliseconds(600));
  EXPECT_FALSE(ports_.port(0).is_open);
}

TEST_F(BoardLinkTest, ABoardThatNeverSentAPacketIsLeftAlone) {
  open_link();
  run_for(loop_, 2 * kSilentPortTimeout);
  EXPECT_EQ(ports_.open_attempt_count(), 1U);
}

TEST_F(BoardLinkTest, ClosingTheLinkStopsTheSilenceCheck) {
  open_link();
  ports_.deliver(kHostStateFrame);
  link_->close();
  run_for(loop_, 2 * kSilentPortTimeout);
  EXPECT_EQ(ports_.open_attempt_count(), 1U);
}

TEST_F(BoardLinkTest, AnUnconfirmedEStopGoesFirstAfterASilentPort) {
  open_link();
  ports_.deliver(kHostStateFrame);
  link_->send_e_stop();  // the silent board never reports it
  ports_.take_written();
  run_for(loop_, kSilentPortTimeout + kReconnectInterval + milliseconds(50));
  EXPECT_EQ(written_names(), (Names{"Command:e_stop", "HostState"}));
}

// ---- the e_stop

TEST_F(BoardLinkTest, AnEStopOnAnOpenPortIsWrittenAtOnce) {
  open_link();
  ports_.take_written();
  link_->send_e_stop();
  EXPECT_EQ(ports_.take_written(), (Bytes{0x02, 0x22, 0x03, 0x8B, 0x7D, 0x00}));
}

TEST_F(BoardLinkTest, AnEStopSavedWhileThePortIsLostGoesFirstAfterReconnecting) {
  open_link();
  ports_.pull_cable();
  link_->send_e_stop();
  ports_.take_written();
  run_for(loop_, kReconnectInterval);
  const Bytes written = ports_.take_written();
  EXPECT_EQ(written.front(), 0x00);
  EXPECT_EQ(names_of(written), (Names{"Command:e_stop", "HostState"}));  // the HostState stands for Settings
}

TEST_F(BoardLinkTest, AnEStopThatCannotBeSentAndTheSavedOneAfterReconnectingAreLogged) {
  open_link();
  ports_.pull_cable();
  LogCapture log;
  link_->send_e_stop();
  EXPECT_NE(log.text().find("e_stop not sent, the serial port is not available"), std::string::npos);
  EXPECT_EQ(log.text().find("sent the saved e_stop"), std::string::npos);
  run_for(loop_, kReconnectInterval);
  EXPECT_NE(log.text().find("sent the saved e_stop after reconnecting"), std::string::npos);
}

TEST_F(BoardLinkTest, AnEStopOnAnOpenPortLogsNothing) {
  open_link();
  LogCapture log;
  link_->send_e_stop();
  EXPECT_TRUE(log.text().empty());
}

TEST_F(BoardLinkTest, AnEStopWrittenToAPortThatFailsBeforeTheBoardReportedGoesFirstAfterReconnecting) {
  open_link();
  link_->send_e_stop();
  ports_.take_written();
  ports_.pull_cable();  // write() only queues: the bytes may have been lost with the port
  run_for(loop_, kReconnectInterval);
  EXPECT_EQ(written_names(), (Names{"Command:e_stop", "HostState"}));
}

TEST_F(BoardLinkTest, AnEStopConfirmedByTheBoardIsNotSentAgain) {
  open_link();
  link_->send_e_stop();
  report_e_stop_after(kLongerThanMinReportDelay);
  ports_.take_written();
  lose_port_and_reconnect();
  EXPECT_EQ(written_names(), Names{"HostState"});
}

TEST_F(BoardLinkTest, AReportWithinTheMinimumDelayDoesNotConfirmTheEStop) {
  open_link();
  link_->send_e_stop();
  report_e_stop_after(kShorterThanMinReportDelay);  // the board may have sent it before the command reached it
  ports_.take_written();
  lose_port_and_reconnect();
  EXPECT_EQ(written_names(), (Names{"Command:e_stop", "HostState"}));
}

TEST_F(BoardLinkTest, ASecondReportAfterTheMinimumDelayConfirmsTheEStop) {
  open_link();
  link_->send_e_stop();
  link_->report_e_stop_state(true);  // too early
  report_e_stop_after(kLongerThanMinReportDelay);
  ports_.take_written();
  lose_port_and_reconnect();
  EXPECT_EQ(written_names(), Names{"HostState"});
}

TEST_F(BoardLinkTest, AReportThatIsNotEStopNeverConfirms) {
  open_link();
  link_->send_e_stop();
  run_for(loop_, kLongerThanMinReportDelay);
  link_->report_e_stop_state(false);
  ports_.take_written();
  lose_port_and_reconnect();
  EXPECT_EQ(written_names(), (Names{"Command:e_stop", "HostState"}));
}

TEST_F(BoardLinkTest, AReportThatCameBeforeTheEStopDoesNotCountEither) {
  open_link();
  link_->report_e_stop_state(true);  // the button was already pressed
  link_->send_e_stop();
  link_->report_e_stop_state(true);  // the next report may still be the old one
  ports_.take_written();
  lose_port_and_reconnect();
  EXPECT_EQ(written_names(), (Names{"Command:e_stop", "HostState"}));
}

TEST_F(BoardLinkTest, TheEStopStaysUnconfirmedWhenTheReopenedPortFailsAgain) {
  open_link();
  link_->send_e_stop();
  lose_port_and_reconnect();
  ports_.take_written();
  lose_port_and_reconnect();  // the second port fails before the board reported
  EXPECT_EQ(written_names(), (Names{"Command:e_stop", "HostState"}));
}

TEST_F(BoardLinkTest, TheEStopIsConfirmedOnTheReopenedPort) {
  open_link();
  link_->send_e_stop();
  lose_port_and_reconnect();
  report_e_stop_after(kLongerThanMinReportDelay);
  ports_.take_written();
  lose_port_and_reconnect();
  EXPECT_EQ(written_names(), Names{"HostState"});
}

TEST_F(BoardLinkTest, AClearEStopIsNeverSentLaterAndNeverCancelsTheEStop) {
  open_link();
  ports_.pull_cable();
  link_->send_e_stop();
  EXPECT_FALSE(link_->send(command_packet(ondos::SerialCommand::ClearEStop)));
  link_->report_e_stop_state(false);
  ports_.take_written();
  run_for(loop_, kReconnectInterval);
  EXPECT_EQ(written_names(), (Names{"Command:e_stop", "HostState"}));
}

TEST_F(BoardLinkTest, SendingAnEStopTwiceIsHarmless) {
  open_link();
  ports_.take_written();
  link_->send_e_stop();
  link_->send_e_stop();
  EXPECT_EQ(written_names(), (Names{"Command:e_stop", "Command:e_stop"}));
  report_e_stop_after(kLongerThanMinReportDelay);
  ports_.take_written();
  lose_port_and_reconnect();
  EXPECT_EQ(written_names(), Names{"HostState"});
}

}  // namespace
}  // namespace ondos::bridge
