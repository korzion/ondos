// C-T6 Wall hits (C-R6): at least 80 % of the labelled wall hits are found and at most 1 false hit per minute.
// Inputs: vision/fixtures/C-T6/README.md.
//
// As in vision/run_test.py. A recording: every vision/maze sets the maze and every vision/ball sample goes to
// EventDetector. A clip (recorded, or the synthetic one of c_t6_simulation.h): played through the whole of Vision
// (clip_run.h), the detected hits are the wall_hit messages of vision/event. Then the detected hits are matched with
// the labelled ones.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "c_t6_simulation.h"
#include "c_tests.h"
#include "clip_run.h"
#include "input_fields.h"
#include "ondos/generated/topics.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"
#include "ondos/test_suite.h"
#include "ondos/vision/ball_state.h"
#include "ondos/vision/clip_writer.h"
#include "ondos/vision/event_detector.h"
#include "ondos/vision/vision_variables.h"
#include "test_inputs.h"

namespace ondos::vision::requirement_tests {
namespace {

using tests::field;
using tests::number;
using tests::python_repr;
using tests::whole_number;

constexpr const char* kSyntheticMazeFile = "vision/fixtures/C-T6/maze.json";  // the plate of the simulated game
constexpr double kSPerMin = 60.0;
constexpr double kPercent = 100.0;
constexpr std::size_t kNumberTextSize = 64;
constexpr std::array<const char*, 4> kWallSides = {"n", "e", "s", "w"};  // IF-04 wall_side
constexpr std::array<const char*, 3> kGameKinds = {"recording", "clip", "synthetic_clip"};
// The fields of a maze file (IF-04): a vision/maze message has them besides its envelope.
constexpr std::array<const char*, 15> kMazeFileFields = {
    "maze_id",           "cell_size_mm",   "rows",       "cols",      "origin_x_mm", "origin_y_mm", "walls",
    "wall_thickness_mm", "wall_height_mm", "start_cell", "exit_cell", "exit_x_mm",   "exit_y_mm",   "exit_radius_mm",
    "ball_diameter_mm",
};

std::string formatted(const char* spec, double value) {
  char text[kNumberTextSize];
  std::snprintf(text, sizeof(text), spec, value);
  return text;
}

struct Hit {
  double t_s = 0.0;
  std::string wall_side;
};

struct Game {
  std::string kind;
  std::string name;
  std::string labelled_by = "the simulation";
  std::vector<Hit> labels;          // of a clip: t_s holds the frame number until the clip is played
  std::vector<Json> recording;      // kind recording
  std::filesystem::path clip_dir;   // kind clip
  Json synthetic;                   // kind synthetic_clip
};

struct Inputs {
  std::vector<Game> games;
  Json changed;
  double match_window_s = 0.0;
  double min_found_fraction = 0.0;
  double max_false_hits_per_min = 0.0;
  int read_maze_after_frames = 0;
};

// The hits Vision found in a game, the hits it had to find, and the minutes it was watching.
struct PlayedGame {
  std::vector<Hit> labels;
  std::vector<Hit> detected;
  double minutes = 0.0;
};

// The hits of a labels file; each hit has time_field (t_s, or frame for a clip) and a wall_side.
std::vector<Hit> label_list(const Json& labels, const std::string& time_field) {
  if (!labels.is_object() || !labels.contains("hits") || !labels.at("hits").is_array()) {
    throw tests::InputError("a hits file must be an object with a list of hits");
  }
  std::vector<Hit> hits;
  for (const Json& hit : labels.at("hits")) {
    const bool has_side = hit.is_object() && hit.contains("wall_side") && hit.at("wall_side").is_string() &&
                          std::find(kWallSides.begin(), kWallSides.end(),
                                    hit.at("wall_side").get<std::string>()) != kWallSides.end();
    if (!has_side) {
      throw tests::InputError("each hit needs a wall_side out of n, e, s, w, got " + python_repr(hit));
    }
    Hit read;
    read.wall_side = hit.at("wall_side").get<std::string>();
    if (time_field == "frame") {
      read.t_s = whole_number(hit, "frame", 0);
    } else {
      read.t_s = number(hit, "t_s", 0.0);
    }
    hits.push_back(read);
  }
  return hits;
}

// One game of params.json, with its files read.
Game read_game(const TestContext& t, const Json& game) {
  std::vector<std::string> kinds;
  for (const char* kind : kGameKinds) {
    if (game.is_object() && game.contains(kind)) {
      kinds.emplace_back(kind);
    }
  }
  if (kinds.size() != 1) {
    throw tests::InputError("a game needs exactly one of recording, clip, synthetic_clip, got " + python_repr(game));
  }
  Game read;
  read.kind = kinds[0];
  if (read.kind == "synthetic_clip") {
    const Json& synthetic = game.at(read.kind);
    if (!synthetic.is_object()) {
      throw tests::InputError("synthetic_clip must be an object, got " + python_repr(synthetic));
    }
    for (const char* name : {"game_s", "still_s", "noise_sigma"}) {
      number(synthetic, name, 0.0);
    }
    read.synthetic = synthetic;
    read.name = "synthetic clip (seed " + std::to_string(whole_number(synthetic, "seed", 0)) + ")";
    return read;
  }
  if (!game.at(read.kind).is_string() || !game.contains("hits") || !game.at("hits").is_string()) {
    throw tests::InputError(read.kind + " and hits must be file or folder names, got " + python_repr(game));
  }
  read.name = game.at(read.kind).get<std::string>();
  std::ifstream labels_file(input_path(t, game.at("hits").get<std::string>()), std::ios::binary);
  if (!labels_file) {
    throw std::runtime_error(game.at("hits").get<std::string>() + ": cannot be read");
  }
  const Json labels = Json::parse(labels_file);
  read.labels = label_list(labels, read.kind == "clip" ? "frame" : "t_s");
  read.labelled_by = labels.contains("labelled_by") && labels.at("labelled_by").is_string()
                         ? labels.at("labelled_by").get<std::string>()
                         : "?";
  if (read.kind == "recording") {
    read.recording = read_jsonl(input_path(t, read.name));
    return read;
  }
  read.clip_dir = input_path(t, read.name);
  std::error_code error;
  if (!std::filesystem::is_directory(read.clip_dir, error)) {
    throw tests::InputError("clip folder " + read.name + " not found");
  }
  const std::size_t frame_count = clip_frame_count(read.clip_dir);
  const bool is_past_the_end = std::any_of(read.labels.begin(), read.labels.end(), [frame_count](const Hit& hit) {
    return hit.t_s >= static_cast<double>(frame_count);
  });
  if (is_past_the_end) {
    throw tests::InputError(read.name + ": a labelled frame is past the last frame of the clip (" +
                            std::to_string(static_cast<int>(frame_count) - 1) + ")");
  }
  return read;
}

Inputs read_inputs(const TestContext& t) {
  const Json params = t.load_json("params.json");
  if (!params.is_object()) {
    throw tests::InputError("params.json must be a JSON object");
  }
  if (!params.contains("games") || !params.at("games").is_array() || params.at("games").empty()) {
    throw tests::InputError("games must be a list of at least one game");
  }
  Inputs inputs;
  for (const Json& game : params.at("games")) {
    inputs.games.push_back(read_game(t, game));
  }
  inputs.changed = field(params, "variables");
  vision_variables(inputs.changed);  // throws InputError for a change that is not taken
  inputs.match_window_s = number(params, "match_window_s", 0.0);
  inputs.min_found_fraction = number(params, "min_found_fraction", 0.0);
  inputs.max_false_hits_per_min = number(params, "max_false_hits_per_min", 0.0);
  const bool has_clip = std::any_of(inputs.games.begin(), inputs.games.end(),
                                    [](const Game& game) { return game.kind != "recording"; });
  if (has_clip) {
    inputs.read_maze_after_frames = whole_number(params, "read_maze_after_frames", 0);
  }
  return inputs;
}

// MazeGrid of a recorded vision/maze message: its maze file fields, read the way a maze file is read.
MazeGrid recorded_maze(const Json& message) {
  Json fields = Json::object();
  for (const char* name : kMazeFileFields) {
    if (message.contains(name)) {
      fields[name] = message.at(name);
    }
  }
  return MazeGrid::from_json(fields);
}

std::optional<double> measurement(const Json& value) {
  return value.is_null() ? std::nullopt : std::optional<double>(value.get<double>());
}

// Wall hits EventDetector finds in a recording, and the minutes of ball samples. A hit's t_s is the Recorder's
// t_recv_s of its vision/ball message, from the start_time_s of the header.
std::vector<Hit> recording_hits(const std::vector<Json>& recording, const VisionVariables& variables,
                                double& minutes) {
  const double start_s = recording.at(0).at("start_time_s").get<double>();
  EventDetector detector(variables);
  std::optional<MazeGrid> maze;
  std::vector<Hit> hits;
  std::vector<double> ball_times_s;
  for (std::size_t i = 1; i < recording.size(); ++i) {
    const Json& line = recording[i];
    const Json& message = line.at("msg");
    const std::string topic = line.at("topic").get<std::string>();
    if (topic == topics::kVisionMaze) {
      maze = recorded_maze(message);
    } else if (topic == topics::kVisionBall && maze) {
      const double t_recv_s = line.at("t_recv_s").get<double>();
      ball_times_s.push_back(t_recv_s);
      BallState state;
      state.x_mm = message.at("x_mm").get<double>();
      state.y_mm = message.at("y_mm").get<double>();
      state.vx_mm_s = message.at("vx_mm_s").get<double>();
      state.vy_mm_s = message.at("vy_mm_s").get<double>();
      state.is_visible = message.at("is_visible").get<bool>();
      state.is_predicted = message.at("is_predicted").get<bool>();
      state.meas_x_mm = measurement(message.at("meas_x_mm"));
      state.meas_y_mm = measurement(message.at("meas_y_mm"));
      for (const msg::VisionEvent& hit : detector.update(state, *maze).wall_hits) {
        hits.push_back({t_recv_s - start_s, std::string(to_string(hit.wall_side.value()))});
      }
    }
  }
  minutes = ball_times_s.size() > 1 ? (ball_times_s.back() - ball_times_s.front()) / kSPerMin : 0.0;
  return hits;
}

// Plays a clip through Vision: the wall hits of vision/event, with the time of their frame from the first frame, and
// the minutes from the first vision/maze to the last frame. Throws InputError when Vision publishes no maze, so no wall
// hit can be found.
void play_game_clip(const std::filesystem::path& clip_dir, const ClipSetup& setup, const std::vector<Hit>& frame_labels,
                    PlayedGame& played) {
  const ClipPlayback playback = play_clip(clip_dir, setup);
  const std::vector<double>& times_s = playback.frame_times_s;
  const std::vector<TimedMessage> mazes = playback.of(topics::kVisionMaze);
  if (mazes.empty()) {
    throw tests::InputError("Vision published no maze for the clip " + clip_dir.filename().u8string() + " (" +
                            std::to_string(times_s.size()) + " frames)");
  }
  for (const TimedMessage& event : playback.of(topics::kVisionEvent)) {
    if (event.message.at("kind").get<std::string>() == msg::to_string(msg::EventKind::kWallHit)) {
      played.detected.push_back(
          {times_s.at(event.frame), event.message.at("wall_side").get<std::string>()});
    }
  }
  for (const Hit& label : frame_labels) {
    played.labels.push_back({times_s.at(static_cast<std::size_t>(label.t_s)), label.wall_side});
  }
  played.minutes = (times_s.back() - (mazes.front().t_s - playback.start_s)) / kSPerMin;
}

// ASSUMPTION (#242, as in vision/run_test.py): until a game is recorded with the camera, the synthetic clip of
// c_t6_simulation.h, whose hits are the impacts of the simulation. Writes the clip and gives its hits.
std::vector<Hit> write_synthetic_clip(const MazeGrid& maze, const Json& synthetic, const VisionConfig& config,
                                      const std::filesystem::path& clip_dir) {
  ClipWriter writer(clip_dir, tests::kCameraFpsHz);
  const tests::SyntheticGame game = tests::synthetic_game_clip(
      maze, synthetic, config, [&writer](const cv::Mat& frame, double t_s) { writer.write(frame, t_s); });
  writer.close();
  std::vector<Hit> hits;
  for (const tests::GameHit& hit : game.hits) {
    hits.push_back({hit.t_s, hit.wall_side});
  }
  return hits;
}

PlayedGame play_game(const TestContext& t, const Game& game, const Inputs& inputs,
                     const std::filesystem::path& work_dir) {
  PlayedGame played;
  if (game.kind == "recording") {
    played.labels = game.labels;
    played.detected = recording_hits(game.recording, vision_variables(inputs.changed), played.minutes);
    return played;
  }
  ClipSetup setup;
  setup.variable_changes = inputs.changed;
  setup.read_maze_after_frames = {inputs.read_maze_after_frames};
  if (game.kind == "clip") {
    setup.config = vision_config(t, nullptr);
    setup.maze_files_dir = game_maze_files_dir();
    play_game_clip(game.clip_dir, setup, game.labels, played);
    return played;
  }
  const MazeGrid maze = MazeGrid::load(std::filesystem::path(ONDOS_REPO_DIR) / kSyntheticMazeFile);
  setup.config = synthetic_plate_vision_config();
  setup.maze_files_dir = work_dir / "maze_files";
  save_maze_files({maze}, setup.maze_files_dir);
  const std::filesystem::path clip_dir = work_dir / "synthetic-clip";
  played.labels = write_synthetic_clip(maze, game.synthetic, setup.config, clip_dir);
  play_game_clip(clip_dir, setup, {}, played);
  return played;
}

// Pairs each labelled hit with the nearest unpaired detected hit on the same wall side within window_s. Gives the
// number found; missed gets the labelled hits that were missed, unpaired the detected hits that match no label.
std::size_t match(const std::vector<Hit>& labelled, const std::vector<Hit>& detected, double window_s,
                  std::vector<Hit>& missed, std::vector<Hit>& unpaired) {
  unpaired = detected;
  std::vector<Hit> labels = labelled;
  std::stable_sort(labels.begin(), labels.end(), [](const Hit& a, const Hit& b) { return a.t_s < b.t_s; });
  for (const Hit& label : labels) {
    auto nearest = unpaired.end();
    for (auto hit = unpaired.begin(); hit != unpaired.end(); ++hit) {
      const double gap_s = std::abs(hit->t_s - label.t_s);
      if (hit->wall_side == label.wall_side && gap_s <= window_s &&
          (nearest == unpaired.end() || gap_s < std::abs(nearest->t_s - label.t_s))) {
        nearest = hit;
      }
    }
    if (nearest != unpaired.end()) {
      unpaired.erase(nearest);
    } else {
      missed.push_back(label);
    }
  }
  return labelled.size() - missed.size();
}

std::string times(const std::vector<Hit>& hits) {
  std::string text;
  for (const Hit& hit : hits) {
    text += (text.empty() ? "" : ", ") + formatted("%.2f", hit.t_s) + " s " + hit.wall_side;
  }
  return text;
}

std::string game_names(const Inputs& inputs) {
  std::string names;
  for (const Game& game : inputs.games) {
    names += (names.empty() ? "" : ", ") + game.name;
  }
  return "games: " + names;
}

}  // namespace

void c_t6(TestContext& t) {
  const std::optional<Inputs> inputs = checked_inputs(t, [&] { return read_inputs(t); }, game_names);
  if (!inputs) {
    return;
  }
  if (!inputs->changed.empty()) {
    std::cout << "  Vision variables changed from their defaults: " << python_repr(inputs->changed) << std::endl;
  }
  std::size_t labelled_total = 0;
  std::size_t found_total = 0;
  std::size_t false_total = 0;
  double minutes_total = 0.0;
  const WorkFolder work("c_t6");
  int game_number = 0;
  for (const Game& game : inputs->games) {
    PlayedGame played;
    try {
      played = play_game(t, game, *inputs, work.path() / std::to_string(++game_number));
    } catch (const std::exception& error) {
      t.check(game.name + ": can be played", false, error.what());
      return;  // one input that cannot be used is one FAIL, not also the two checks over all games
    }
    std::vector<Hit> missed;
    std::vector<Hit> false_hits;
    const std::size_t found = match(played.labels, played.detected, inputs->match_window_s, missed, false_hits);
    std::cout << "  " << game.name << ": " << formatted("%.1f", played.minutes) << " min, " << played.labels.size()
              << " labelled hits (" << game.labelled_by << "), " << played.detected.size() << " detected" << std::endl;
    if (!missed.empty()) {
      std::cout << "    missed: " << times(missed) << std::endl;
    }
    if (!false_hits.empty()) {
      std::cout << "    false: " << times(false_hits) << std::endl;
    }
    labelled_total += played.labels.size();
    found_total += found;
    false_total += false_hits.size();
    minutes_total += played.minutes;
  }
  const double found_share =
      labelled_total > 0 ? static_cast<double>(found_total) / static_cast<double>(labelled_total) : 0.0;
  t.check("labelled hits found", found_share >= inputs->min_found_fraction,
          std::to_string(found_total) + " of " + std::to_string(labelled_total) + " (" +
              formatted("%.0f", kPercent * found_share) + " %), at least " +
              formatted("%.0f", kPercent * inputs->min_found_fraction) + " %");
  const double false_per_min =
      minutes_total > 0.0 ? static_cast<double>(false_total) / minutes_total : std::numeric_limits<double>::infinity();
  t.check("false hits per minute", false_per_min <= inputs->max_false_hits_per_min,
          std::to_string(false_total) + " in " + formatted("%.1f", minutes_total) + " min = " +
              formatted("%.2f", false_per_min) + ", at most " + formatted("%g", inputs->max_false_hits_per_min));
}

}  // namespace ondos::vision::requirement_tests
