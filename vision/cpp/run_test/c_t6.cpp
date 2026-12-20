// C-T6 Wall hits (C-R6): at least 80 % of the labelled wall hits are found and at most 1 false hit per minute.
// Inputs: vision/fixtures/C-T6/README.md.
//
// The recorded games of vision/run_test.py are here: every vision/maze of the recording sets the maze and every
// vision/ball sample goes to EventDetector; the detected hits are matched with the labelled ones.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <exception>
#include <fstream>
#include <iostream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "c_tests.h"
#include "input_fields.h"
#include "ondos/generated/topics.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"
#include "ondos/test_suite.h"
#include "ondos/vision/ball_state.h"
#include "ondos/vision/event_detector.h"
#include "ondos/vision/vision_variables.h"
#include "test_inputs.h"

namespace ondos::vision::requirement_tests {
namespace {

using tests::field;
using tests::number;
using tests::python_repr;
using tests::whole_number;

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
  std::string labelled_by;
  std::vector<Hit> labels;
  std::vector<Json> recording;
};

struct Inputs {
  std::vector<Game> games;
  Json changed;
  double match_window_s = 0.0;
  double min_found_fraction = 0.0;
  double max_false_hits_per_min = 0.0;
};

// Vision's control variables with the changes of the input. Every change must be taken as given: VisionVariables
// ignores an unknown name and clamps a value, so a typo or a value out of range would go unseen.
void apply_variables(VisionVariables& variables, const Json& changes) {
  if (!changes.is_object()) {
    throw tests::InputError("variables must be an object of Vision variables, got " + python_repr(changes));
  }
  variables.apply(changes);
  for (const auto& [name, requested] : changes.items()) {
    const Json* used = nullptr;
    try {
      used = &variables.get(name);
    } catch (const std::out_of_range&) {
      throw tests::InputError("variables: " + python_repr(Json(name)) + " is not a Vision variable");
    }
    if (*used != requested) {
      throw tests::InputError("variables: " + name + " = " + python_repr(requested) + " is not taken, Vision uses " +
                              python_repr(*used));
    }
  }
}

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
  VisionVariables variables;
  apply_variables(variables, inputs.changed);
  inputs.match_window_s = number(params, "match_window_s", 0.0);
  inputs.min_found_fraction = number(params, "min_found_fraction", 0.0);
  inputs.max_false_hits_per_min = number(params, "max_false_hits_per_min", 0.0);
  const bool has_clip = std::any_of(inputs.games.begin(), inputs.games.end(),
                                    [](const Game& game) { return game.kind != "recording"; });
  if (has_clip) {
    whole_number(params, "read_maze_after_frames", 0);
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
  VisionVariables variables;
  apply_variables(variables, inputs->changed);
  std::size_t labelled_total = 0;
  std::size_t found_total = 0;
  std::size_t false_total = 0;
  double minutes_total = 0.0;
  for (const Game& game : inputs->games) {
    if (game.kind != "recording") {
      // ASSUMPTION (#304): playing a clip through Vision needs the C++ VisionNode with BallTracker and the maze scan,
      // which are not ported yet. Until then vision/run_test.py C-T6 plays the clips; this runner names them only.
      std::cout << "  " << game.name << ": not played here yet; Vision does not run as C++ (#309), "
                << "vision/run_test.py C-T6 plays it" << std::endl;
      continue;
    }
    double minutes = 0.0;
    std::vector<Hit> detected;
    try {
      detected = recording_hits(game.recording, variables, minutes);
    } catch (const std::exception& error) {
      t.check(game.name + ": can be played", false, error.what());
      return;  // one input that cannot be used is one FAIL, not also the two checks over all games
    }
    std::vector<Hit> missed;
    std::vector<Hit> false_hits;
    const std::size_t found = match(game.labels, detected, inputs->match_window_s, missed, false_hits);
    std::cout << "  " << game.name << ": " << formatted("%.1f", minutes) << " min, " << game.labels.size()
              << " labelled hits (" << game.labelled_by << "), " << detected.size() << " detected" << std::endl;
    if (!missed.empty()) {
      std::cout << "    missed: " << times(missed) << std::endl;
    }
    if (!false_hits.empty()) {
      std::cout << "    false: " << times(false_hits) << std::endl;
    }
    labelled_total += game.labels.size();
    found_total += found;
    false_total += false_hits.size();
    minutes_total += minutes;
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
