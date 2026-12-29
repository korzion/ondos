// A VisionNode on the fakes of shared/cpp (#256) for the node tests: their virtual clock and in-process broker, a
// station Bus that sends cs/command and cs/variables/vision as the Control Station does, a game Bus for game/state, and
// frames given at chosen times. EditMonitor runs in the loop, so the edit states come at fixed points. There is no
// camera: opening one fails and is counted, and the frames come from the test.
//
// The parts are the real ones (they all exist now); the frames are synthetic camera frames of the synthetic plate
// (camera_frames.h), and the maze files are the six team mazes (maze_layouts.h).
#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "camera_frames.h"
#include "maze_layouts.h"
#include "ondos/bus.h"
#include "ondos/cell.h"
#include "ondos/clock.h"
#include "ondos/event_loop.h"
#include "ondos/fakes/fakes.h"
#include "ondos/generated/messages.h"
#include "ondos/generated/topics.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"
#include "ondos/message.h"
#include "ondos/vision/vision_config.h"
#include "ondos/vision/vision_node.h"
#include "ondos/vision/vision_variables.h"
#include "temp_folder.h"

namespace ondos::vision::tests {

constexpr double kFramePeriodS = 1.0 / 30.0;
constexpr double kArrivalDelayS = 0.02;  // the frames are this old when Vision gets them

inline const VisionConfig& synthetic_config() {
  static const VisionConfig config = load_vision_config(ONDOS_SYNTHETIC_PLATE_CONFIG);
  return config;
}

// A camera frame of the maze with the ball (when given) under the default pose and light.
inline cv::Mat frame_of(const MazeGrid& maze, std::optional<BoardPoint> ball_mm = std::nullopt) {
  return camera_frame(maze, synthetic_config(), CameraPose{}, Lighting{}, ball_mm);
}

// A frame without the markers: the calibrator sees nothing.
inline cv::Mat grey_frame() {
  const VisionConfig& config = synthetic_config();
  return cv::Mat(config.frame_height_px, config.frame_width_px, CV_8UC3, cv::Scalar::all(128));
}

inline const std::vector<MazeGrid>& team_mazes() {
  static const std::vector<MazeGrid> mazes = all_mazes();
  return mazes;
}

// Resets the fakes before the buses of a rig are made (fakes::reset needs the old ones gone).
struct FakesReset {
  FakesReset() { fakes::reset(); }
};

class NodeRig {
 public:
  explicit NodeRig(VisionNodeOptions options = {}, bool has_maze_files = true) : options_(std::move(options)) {
    options_.maze_files_dir = folder_.path() / "maze_files";
    std::filesystem::create_directories(options_.maze_files_dir);
    if (has_maze_files) {
      for (const MazeGrid& maze : team_mazes()) {
        maze.save(options_.maze_files_dir / (maze.maze_id() + ".json"));
      }
    }
    options_.is_edit_monitor_threaded = false;
    options_.is_camera_opening_threaded = false;
    options_.open_camera = [this](int camera_index, const CameraSettings&) -> std::unique_ptr<Camera> {
      opened_cameras.push_back(camera_index);
      return nullptr;  // no camera: the frames come from the test
    };
    vision_bus_.connect();
    station_bus_.connect();
    game_bus_.connect();
  }

  // The folder of this test (TempFolder gives one per test): clips and variables files of the test go in here.
  [[nodiscard]] const std::filesystem::path& folder() const { return folder_.path(); }
  // The options of the node; changes apply until the node is made (the first node(), start() or run_until()).
  VisionNodeOptions& options() { return options_; }

  // The node, made at the first use so that a test can change the variables first.
  VisionNode& node() {
    if (!node_) {
      node_ = std::make_unique<VisionNode>(
          loop_, synthetic_config(), variables,
          [this](std::string_view topic, const Json& fields) { return vision_bus_.publish(topic, fields); }, options_);
      subscribe_inputs(vision_bus_, *node_);
    }
    return *node_;
  }

  // From the start on, vision/image is published and its decoded pictures are kept in images.
  void publish_images() {
    options_.publish_image = [this](std::vector<std::uint8_t> jpeg) {
      images.push_back(cv::imdecode(jpeg, cv::IMREAD_COLOR));
      vision_bus_.publish_jpeg(topics::kVisionImage, std::move(jpeg));
    };
  }

  void start() { node().start(); }

  // ---- what happens at t_s seconds after the start
  void frame_at(double t_s, cv::Mat frame) {
    at(t_s, [this, frame = std::move(frame)] { node().on_frame(frame, now_s() - kArrivalDelayS); });
  }
  // One frame every kFramePeriodS from t_s on; the time after the last one.
  double frames_from(double t_s, const std::vector<cv::Mat>& frames) {
    for (const cv::Mat& frame : frames) {
      frame_at(t_s, frame);
      t_s += kFramePeriodS;
    }
    return t_s;
  }
  void command_at(double t_s, msg::Command cmd, std::optional<std::string> request_id) {
    at(t_s, [this, cmd, request_id] {
      msg::CsCommand command;
      command.cmd = cmd;
      command.request_id = request_id;
      station_bus_.publish(command);
    });
  }
  void set_target_at(double t_s, Cell cell, std::optional<std::string> request_id) {
    at(t_s, [this, cell, request_id] { station_bus_.publish(set_target_command(cell, request_id)); });
  }
  // set_target with target_cell = null. The bus schema does not allow it yet (#375), so the node gets it directly.
  void clear_target_at(double t_s, std::optional<std::string> request_id) {
    at(t_s, [this, request_id] {
      Delivered<msg::CsCommand> command;
      command.message = set_target_command(std::nullopt, request_id);
      node().on_command(command);
    });
  }
  void variables_at(double t_s, Json values) {
    at(t_s, [this, values = std::move(values)] { station_bus_.publish(topics::cs_variables(kConfigKey), values); });
  }
  void game_state_at(double t_s, msg::State state, std::optional<std::string> game_id = std::nullopt) {
    at(t_s, [this, state, game_id] {
      msg::GameState game_state;
      game_state.state = state;
      game_state.game_id = game_id;
      game_bus_.publish(game_state);
    });
  }
  // Runs any task then.
  void at(double t_s, std::function<void()> task) {
    const double delay_s = start_s_ + t_s - now_s();
    loop_.call_after(std::chrono::milliseconds(static_cast<long long>(std::lround(std::max(0.0, delay_s) * 1000.0))),
                     std::move(task));
  }
  // Runs the loop (the node started) until t_s.
  void run_until(double t_s) {
    if (!is_started_) {
      start();
      is_started_ = true;
    }
    at(t_s, [this] { loop_.stop(); });
    loop_.run();
  }

  // ---- what Vision published, oldest first
  [[nodiscard]] static std::vector<Json> messages(std::string_view topic) {
    std::vector<Json> found;
    for (const fakes::PublishedMessage& published : fakes::published()) {
      if (published.topic == topic) {
        found.push_back(published.message);
      }
    }
    return found;
  }
  // The sys/reply/vision messages of one request: (result, reason) in order.
  [[nodiscard]] static std::vector<std::pair<std::string, std::optional<std::string>>> replies(
      const std::string& request_id) {
    std::vector<std::pair<std::string, std::optional<std::string>>> found;
    for (const Json& reply : messages(topics::sys_reply(kProgramId))) {
      if (reply.at("request_id") == request_id) {
        const Json& reason = reply.at("reason");
        found.emplace_back(reply.at("result").get<std::string>(),
                           reason.is_null() ? std::nullopt : std::optional<std::string>(reason.get<std::string>()));
      }
    }
    return found;
  }

  VisionVariables variables;
  std::vector<int> opened_cameras;
  std::vector<cv::Mat> images;  // publish_images()

 private:
  static msg::CsCommand set_target_command(std::optional<Cell> cell, std::optional<std::string> request_id) {
    msg::CsCommand command;
    command.cmd = msg::Command::kSetTarget;
    command.target_cell = cell;
    command.request_id = std::move(request_id);
    return command;
  }

  FakesReset reset_;
  TempFolder folder_;
  EventLoop loop_;
  Bus vision_bus_{loop_, std::string(kProgramId)};
  Bus station_bus_{loop_, "cs_app"};
  Bus game_bus_{loop_, "game_manager"};
  VisionNodeOptions options_;
  double start_s_ = now_s();
  std::unique_ptr<VisionNode> node_;
  bool is_started_ = false;
};

}  // namespace ondos::vision::tests
