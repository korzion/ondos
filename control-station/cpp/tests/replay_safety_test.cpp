// The checks of E-T8 (no replay in the recording, E-R5) and E-T15 (safe replay, E-R11) with the C++ replay tool,
// Recorder and GameManager on the fake bus, with the files of the two fixtures. The run_test versions are #336.
#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "game_manager/game_manager.h"
#include "ondos/clock.h"
#include "ondos/fixture_player.h"
#include "ondos/generated/messages.h"
#include "recorder/recorder.h"
#include "replay/replayer.h"
#include "replay_test_support.h"

namespace ondos::control_station {
namespace {

namespace fs = std::filesystem;
using std::chrono::milliseconds;

constexpr milliseconds kRecorderTick{50};
constexpr milliseconds kGameManagerTick{100};
constexpr milliseconds kWorldPeriod{33};
constexpr char kLiveMaze[] = "demo";
constexpr char kReplayedMaze[] = "e-t15-b";  // maze B of E-T15/replay.jsonl

fs::path fixture(const std::string& name) { return fs::path(ONDOS_E_FIXTURES_DIR) / name; }

// The lines of a recording without its header.
std::vector<Json> read_rows(const fs::path& path) {
  std::ifstream input(path, std::ios::binary);
  std::string text;
  std::getline(input, text);
  std::vector<Json> rows;
  while (std::getline(input, text)) {
    rows.push_back(Json::parse(text));
  }
  return rows;
}

// The Recorder on a Bus, connected as in recorder/main.cpp. Its destructor closes the file.
class RecorderOnBus {
 public:
  RecorderOnBus(EventLoop& loop, const fs::path& folder)
      : loop_(loop),
        bus_(loop, std::string(kRecorderProgram)),
        recorder_(settings(folder), now_s, [this] { bus_.resubscribe(); }) {
    for (const std::string_view pattern : recorded_patterns()) {
      bus_.subscribe(std::string(pattern), [this](const ReceivedMessage& received) {
        recorder_.on_message(received.topic, received.message, received.t_recv_s);
      });
    }
    bus_.connect();
    timer_ = loop.call_every(kRecorderTick, [this] { recorder_.tick(); });
  }
  ~RecorderOnBus() {
    loop_.cancel(timer_);
    recorder_.close_file();
  }
  RecorderOnBus(const RecorderOnBus&) = delete;
  RecorderOnBus& operator=(const RecorderOnBus&) = delete;
  RecorderOnBus(RecorderOnBus&&) = delete;
  RecorderOnBus& operator=(RecorderOnBus&&) = delete;

 private:
  static RecorderSettings settings(const fs::path& folder) {
    RecorderSettings settings;
    settings.recording_folder = folder;
    return settings;
  }

  EventLoop& loop_;
  Bus bus_;
  Recorder recorder_;
  EventLoop::TimerId timer_ = 0;
};

class ReplaySafety : public ReplayTest {
 protected:
  void SetUp() override {
    ReplayTest::SetUp();
    recorder_ = std::make_unique<RecorderOnBus>(loop_, folder_);
  }

  void TearDown() override {
    recorder_.reset();
    ReplayTest::TearDown();
  }

  // Plays the file to its end.
  struct Counts {
    std::size_t sent = 0;
    std::size_t skipped = 0;
  };
  Counts replay(const fs::path& file) {
    Replayer replayer(loop_, BusOptions{}, file, 1.0);
    replayer.start([this] { loop_.stop(); });
    loop_.run();
    EXPECT_TRUE(replayer.is_finished());
    EXPECT_EQ(replayer.invalid_count(), 0U) << replayer.summary();
    return {replayer.sent_count(), replayer.skipped_count()};
  }

  // Stops the Recorder and returns the rows of the only file it wrote, none of which may come from a replay.
  std::vector<Json> recorded_live_rows() {
    recorder_.reset();
    std::vector<fs::path> files;
    for (const auto& entry : fs::directory_iterator(folder_)) {
      files.push_back(entry.path());
    }
    EXPECT_EQ(files.size(), 1U);
    std::vector<Json> rows = files.empty() ? std::vector<Json>() : read_rows(files[0]);
    EXPECT_FALSE(rows.empty());
    for (const Json& row : rows) {
      if (row.at("msg").is_object()) {
        EXPECT_NE(row.at("msg").at("writer"), "replay") << row;
      }
    }
    return rows;
  }

  std::unique_ptr<RecorderOnBus> recorder_;
};

TEST_F(ReplaySafety, NoReplayedMessageIsInTheRecordingOfALiveGame) {
  const std::vector<Json> replayed = read_rows(fixture("E-T8/replay.jsonl"));
  FixturePlayer(loop_, fixture("E-T8/input.jsonl"), BusOptions{}).play();
  FixturePlayer(loop_, fixture("E-T8/live.jsonl"), BusOptions{}).play();
  EXPECT_EQ(replay(fixture("E-T8/replay.jsonl")).sent, replayed.size());
  FixturePlayer(loop_, fixture("E-T8/live.jsonl"), BusOptions{}).play();
  run_for(milliseconds(100));

  std::set<double> replayed_x_mm;
  for (const Json& row : replayed) {
    replayed_x_mm.insert(row.at("msg").at("x_mm").get<double>());
  }
  std::size_t live_platform_rows = 0;
  for (const Json& row : recorded_live_rows()) {
    if (row.at("topic") == "vision/ball") {
      EXPECT_EQ(replayed_x_mm.count(row.at("msg").at("x_mm").get<double>()), 0U) << row;
    }
    live_platform_rows += row.at("topic") == "platform/state" ? 1U : 0U;
  }
  EXPECT_EQ(live_platform_rows, 2U);  // before and after the replay
}

// A live game in simple mode: GameManager, the Recorder, and this class in the place of Vision and the bridge.
class SafeReplay : public ReplaySafety {
 protected:
  SafeReplay()
      : game_bus_(loop_, std::string(kGameManagerProgram)),
        vision_(loop_, "vision"),
        bridge_(loop_, "bridge"),
        game_manager_([this](std::string_view topic, Json fields) { game_bus_.publish(topic, std::move(fields)); },
                      now_s) {}

  void SetUp() override {
    ReplaySafety::SetUp();
    subscribe_game_manager();
    game_bus_.connect();
    loop_.call_every(kGameManagerTick, [this] { game_manager_.tick(now_s()); });
    vision_.connect();
    bridge_.connect();
    publish_maze();
    world_timer_ = loop_.call_every(kWorldPeriod, [this] { publish_world(); });
  }

  // As game_manager/main.cpp, without cs/variables/game.
  void subscribe_game_manager() {
    game_bus_.subscribe<msg::CsCommand>([this](const auto& m) { game_manager_.on_command(m); });
    game_bus_.subscribe<msg::VisionBall>([this](const auto& m) { game_manager_.on_ball(m); });
    game_bus_.subscribe<msg::VisionMaze>([this](const auto& m) { game_manager_.on_maze(m); });
    game_bus_.subscribe<msg::PlanDistanceMap>([this](const auto& m) { game_manager_.on_distance_map(m); });
    game_bus_.subscribe<msg::PlanRoute>([this](const auto& m) { game_manager_.on_route(m); });
    game_bus_.subscribe<msg::VisionEditState>([this](const auto& m) { game_manager_.on_edit_state(m); });
    game_bus_.subscribe<msg::PlatformState>([this](const auto& m) { game_manager_.on_platform_state(m); });
    game_bus_.subscribe<msg::GloveState>([this](const auto& m) { game_manager_.on_glove_state(m); });
    game_bus_.subscribe(topics::sys_online("vision"), [this](const ReceivedMessage& m) {
      game_manager_.on_online("vision", m.message.get<bool>());
    });
  }

  void publish_maze() {
    msg::VisionMaze maze;
    maze.maze_id = kLiveMaze;
    maze.cell_size_mm = 40.0;
    maze.rows = 2;
    maze.cols = 2;
    maze.origin_x_mm = -40.0;
    maze.origin_y_mm = -40.0;
    maze.walls = {{0, 0}, {0, 0}};
    maze.wall_thickness_mm = 4.0;
    maze.wall_height_mm = 10.0;
    maze.start_cell = Cell{0, 0};
    maze.exit_cell = Cell{0, 1};
    maze.exit_x_mm = 20.0;
    maze.exit_y_mm = -20.0;
    maze.exit_radius_mm = 8.0;
    maze.ball_diameter_mm = 12.0;
    vision_.publish(maze);
    msg::PlanDistanceMap distance_map;
    distance_map.maze_id = kLiveMaze;
    distance_map.rows = 2;
    distance_map.cols = 2;
    distance_map.steps = {{1, 0}, {2, 1}};
    vision_.publish(distance_map);
  }

  void publish_world() {
    msg::VisionEditState edit_state;
    edit_state.state = msg::EditState::kClear;
    edit_state.maze_id = kLiveMaze;
    vision_.publish(edit_state);
    msg::VisionBall ball;
    ball.x_mm = -20.0;
    ball.y_mm = -20.0;
    ball.is_visible = true;
    vision_.publish(ball);
    msg::PlanRoute route;
    route.maze_id = kLiveMaze;
    route.status = msg::RouteStatus::kValid;
    route.ball_cell = Cell{0, 0};
    route.distance_to_exit_cells = 1;
    vision_.publish(route);
    msg::PlatformState platform;
    platform.is_laptop_connected = true;
    bridge_.publish(platform);
    msg::GloveState glove;
    glove.is_connected = true;
    bridge_.publish(glove);
  }

  void stop_vision_and_platform() {
    loop_.cancel(world_timer_);
    vision_.close();
    bridge_.close();
    run_for(milliseconds(2000));
  }

  void command(msg::Command cmd, std::optional<msg::Mode> mode = std::nullopt) {
    msg::CsCommand command;
    command.cmd = cmd;
    command.mode = mode;
    observer_.publish(command);
    run_for(milliseconds(300));
  }

  [[nodiscard]] Json last_state() const {
    const auto states = received_on(topics::kGameState);
    return states.empty() ? Json{{"state", "none"}} : states.back().message;
  }

  // The fields of game/state that a replayed message could change. elapsed_s runs on by itself.
  static Json game_fields(const Json& state) {
    Json fields;
    for (const char* name : {"state", "mode", "game_id", "maze_id", "result", "cell", "distance_to_exit_cells"}) {
      fields[name] = state.at(name);
    }
    return fields;
  }

  // How many lines of each topic the tool may send while these programs are online: never game/state (IF-09), and no
  // topic whose real writer is online. From the file, without asking the tool.
  static std::map<std::string, std::size_t> sendable_lines(const std::set<std::string>& online) {
    std::map<std::string, std::size_t> sendable;
    for (const Json& row : read_rows(fixture("E-T15/replay.jsonl"))) {
      const auto topic = row.at("topic").get<std::string>();
      if (topic != "game/state" && online.count(row.at("msg").at("writer").get<std::string>()) == 0) {
        ++sendable[topic];
      }
    }
    return sendable;
  }

  static std::size_t total(const std::map<std::string, std::size_t>& counts) {
    std::size_t sum = 0;
    for (const auto& [topic, count] : counts) {
      sum += count;
    }
    return sum;
  }

  void replay_and_check(const std::set<std::string>& online) {
    const Json fields_before = game_fields(last_state());
    received_.clear();
    const Counts counts = replay(fixture("E-T15/replay.jsonl"));
    run_for(milliseconds(500));  // the last messages and the game/state after them arrive

    std::map<std::string, std::size_t> sent;
    for (const ReceivedMessage& received : received_) {
      if (!received.message.is_object()) {
        continue;
      }
      const auto writer = received.message.at("writer").get<std::string>();
      if (writer == "replay") {
        ++sent[received.topic];
      } else {  // nobody passes a replayed message on as a live one
        EXPECT_NE(received.message.value("maze_id", Json()), Json(kReplayedMaze)) << received.message;
      }
    }
    const auto expected = sendable_lines(online);
    EXPECT_EQ(sent, expected);
    EXPECT_EQ(counts.sent, total(expected));
    EXPECT_EQ(counts.skipped, total(sendable_lines({})) - total(expected));

    const auto states = received_on(topics::kGameState);
    EXPECT_FALSE(states.empty());
    for (const ReceivedMessage& state : states) {
      EXPECT_EQ(game_fields(state.message), fields_before);
    }
  }

  Bus game_bus_;
  Bus vision_;
  Bus bridge_;
  GameManager game_manager_;
  EventLoop::TimerId world_timer_ = 0;
};

TEST_F(SafeReplay, AReplayDuringALiveGameChangesNeitherTheGameNorItsRecording) {
  run_for(milliseconds(500));
  command(msg::Command::kSetMode, msg::Mode::kSimple);
  command(msg::Command::kStart);
  ASSERT_EQ(last_state().at("state"), "playing") << last_state();
  {
    SCOPED_TRACE("live game");
    replay_and_check({"vision", "bridge", "game_manager"});
  }
  stop_vision_and_platform();
  ASSERT_EQ(last_state().at("state"), "paused") << last_state();
  {
    SCOPED_TRACE("Vision and the platform offline");
    replay_and_check({"game_manager"});
  }
  for (const Json& row : recorded_live_rows()) {
    if (row.at("msg").is_object()) {
      EXPECT_NE(row.at("msg").value("maze_id", Json()), Json(kReplayedMaze)) << row;
    }
  }
}

}  // namespace
}  // namespace ondos::control_station
