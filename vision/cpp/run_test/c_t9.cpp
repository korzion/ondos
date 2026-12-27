// C-T9 False pauses (C-R9): no hand_present while the plate tilts and shadows cross it, with no hand on it.
// Inputs: vision/fixtures/C-T9/README.md.
//
// As in vision/run_test.py, each clip plays through the whole of Vision (VisionNode with BoardCalibrator, MazeReader,
// MazeScanPath and EditMonitor) as `vision --clip` does; Vision reads the maze by itself once the plate is still. The
// test keeps every vision/edit_state with its publish time.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <iostream>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "c_t9_clip.h"
#include "c_tests.h"
#include "clip_run.h"
#include "input_fields.h"
#include "ondos/clock.h"
#include "ondos/event_loop.h"
#include "ondos/generated/topics.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"
#include "ondos/test_suite.h"
#include "ondos/vision/vision_config.h"
#include "ondos/vision/vision_node.h"
#include "ondos/vision/vision_variables.h"
#include "test_inputs.h"

namespace ondos::vision::requirement_tests {
namespace {

namespace fs = std::filesystem;

using tests::field;
using tests::InputError;
using tests::number;
using tests::python_repr;

constexpr std::string_view kStateClear = "clear";  // IF-04 vision/edit_state states
constexpr std::string_view kStateHandPresent = "hand_present";
constexpr std::size_t kShownTimes = 5;  // the detail names the times of the first few hand_present
constexpr std::string_view kSyntheticClipName = "play";

struct Inputs {
  std::optional<SyntheticClip> synthetic;
  Json clips;
  std::optional<MazeGrid> maze;
  VisionConfig config;
  Json variable_changes;
  double min_duration_s = 0.0;
  double max_edit_state_gap_s = 0.0;
};

// One vision/edit_state with its publish time.
struct EditState {
  double t_s = 0.0;
  std::string state;
  std::optional<std::string> reason;
};

struct PlayedClip {
  std::vector<EditState> edit;
  std::optional<double> end_s;  // the time of the last message Vision published
};

Inputs read_inputs(const TestContext& t) {
  const Json params = t.load_json("params.json");
  Inputs inputs;
  const Json synthetic = field(params, "synthetic");
  inputs.clips = field(params, "clips");
  if (!synthetic.is_null()) {
    inputs.synthetic = synthetic_clip(synthetic);
  } else if (!inputs.clips.is_array() || inputs.clips.empty() ||
             !std::all_of(inputs.clips.begin(), inputs.clips.end(), is_folder_name)) {
    throw InputError("clips must be a list of clip folder names (without / or \\), got " + python_repr(inputs.clips));
  }
  const Json maze_file = field(params, "maze_file");
  inputs.maze = MazeGrid::load(input_path(t, maze_file.get<std::string>()));
  if (!inputs.maze->validate()) {
    throw InputError(maze_file.get<std::string>() + " is not a valid maze");
  }
  inputs.config = vision_config(t, field(params, "vision_config"));
  inputs.variable_changes = field(params, "variables");
  (void)vision_variables(inputs.variable_changes);  // checked here, made again for every clip
  inputs.min_duration_s = number(params, "min_duration_s", 0.0);
  inputs.max_edit_state_gap_s = number(params, "max_edit_state_gap_s", 0.0);
  return inputs;
}

std::string summary(const Inputs& inputs) {
  if (inputs.synthetic) {
    return "synthetic clip: " + number_text("%g", inputs.synthetic->still_s) + " s still, " +
           number_text("%g", inputs.synthetic->play_s) + " s of play on " + inputs.maze->maze_id();
  }
  return "recorded clips " + python_repr(inputs.clips);
}

// Plays the clip through Vision as `vision --clip` does; vision/edit_state with publish times and the time of the
// last message.
PlayedClip play_clip(const fs::path& clip_dir, const Inputs& inputs, const fs::path& maze_files,
                     bool is_edit_monitor_threaded) {
  PlayedClip played;
  VisionVariables variables = vision_variables(inputs.variable_changes);
  VisionNodeOptions options;
  options.clip_dir = clip_dir;
  options.maze_files_dir = maze_files;
  options.is_edit_monitor_threaded = is_edit_monitor_threaded;
  EventLoop loop;
  std::int64_t seq = 0;
  // publish runs in the loop thread only (VisionNode posts what EditMonitor publishes), so no lock is needed. It
  // returns the message with a seq, as the bus does (plan/route names the seq of its vision/ball).
  VisionNode node(
      loop, inputs.config, variables,
      [&played, &seq](std::string_view topic, const Json& fields) {
        const double t_s = now_s();
        played.end_s = t_s;
        if (topic == topics::kVisionEditState) {
          const Json& reason = fields.at("reason");
          played.edit.push_back({t_s, fields.at("state").get<std::string>(),
                                 reason.is_null() ? std::nullopt : std::optional<std::string>(reason)});
        }
        Json message = fields;
        message["seq"] = ++seq;
        return message;
      },
      options);
  node.start();
  loop.run();
  node.stop();
  return played;
}

// Python's str((state, reason)), the order of the counts.
std::string count_key(const EditState& edit) {
  return "('" + edit.state + "', " + (edit.reason ? "'" + *edit.reason + "'" : std::string("None")) + ")";
}

void print_counts(const std::string& name, const std::vector<EditState>& edit) {
  std::map<std::string, std::pair<std::string, int>> counts;
  for (const EditState& state : edit) {
    auto& [text, count] = counts[count_key(state)];
    text = state.state + "/" + state.reason.value_or("None");
    ++count;
  }
  std::cout << "  " << name << ": " << edit.size() << " vision/edit_state: ";
  bool is_first = true;
  for (const auto& [key, text_and_count] : counts) {
    std::cout << (is_first ? "" : ", ") << text_and_count.first << ' ' << text_and_count.second;
    is_first = false;
  }
  std::cout << '\n';
}

// The longest time without vision/edit_state from the first of the play to end_s (the end counts too).
double largest_gap_s(const std::vector<EditState>& play, double end_s) {
  double gap_s = 0.0;
  for (std::size_t index = 0; index < play.size(); ++index) {
    const double next_s = index + 1 < play.size() ? play[index + 1].t_s : end_s;
    gap_s = std::max(gap_s, next_s - play[index].t_s);
  }
  return gap_s;
}

// The length of the play (recorded clips) and the edit_state repeats, from the first clear to the clip end.
void check_play(TestContext& t, const std::string& name, const Inputs& inputs, const std::vector<EditState>& play,
                double end_s) {
  const double play_s = end_s - play.front().t_s;
  if (!inputs.synthetic) {
    t.check(name + ": at least " + number_text("%g", inputs.min_duration_s) + " s of play after the maze was read",
            play_s >= inputs.min_duration_s, number_text("%.1f", play_s) + " s");
  } else {
    std::cout << "  " << name << ": synthetic clip, " << number_text("%.1f", play_s) << " s of play (the "
              << number_text("%g", inputs.min_duration_s) << " s apply to a recorded clip)\n";
  }
  const double gap_s = largest_gap_s(play, end_s);
  t.check(name + ": vision/edit_state published the whole time", gap_s <= inputs.max_edit_state_gap_s,
          "longest gap " + number_text("%.1f", gap_s) + " s, at most " +
              number_text("%g", inputs.max_edit_state_gap_s) + " s");
}

void check_clip(TestContext& t, const std::string& name, const Inputs& inputs, const fs::path& clip_dir,
                const fs::path& maze_files, bool is_edit_monitor_threaded) {
  const PlayedClip played = play_clip(clip_dir, inputs, maze_files, is_edit_monitor_threaded);
  const std::vector<EditState>& edit = played.edit;
  const auto first_clear =
      std::find_if(edit.begin(), edit.end(), [](const EditState& state) { return state.state == kStateClear; });
  print_counts(name, edit);
  t.check(name + ": clip usable (Vision read the maze: edit_state clear)", first_clear != edit.end(),
          first_clear != edit.end() ? "clear at " + number_text("%.1f", first_clear->t_s - edit.front().t_s) + " s"
                                    : "never clear");
  if (first_clear != edit.end()) {
    check_play(t, name, inputs, std::vector<EditState>(first_clear, edit.end()), played.end_s.value_or(0.0));
  }
  // a hand_present at any time of the clip is a false pause, also before the maze was read
  std::vector<double> hands_s;
  for (const EditState& state : edit) {
    if (state.state == kStateHandPresent) {
      hands_s.push_back(state.t_s - edit.front().t_s);
    }
  }
  std::string shown;
  for (std::size_t index = 0; index < std::min(hands_s.size(), kShownTimes); ++index) {
    shown += (index == 0 ? "" : ", ") + number_text("%.1f", hands_s[index]) + " s";
  }
  const std::string detail = !hands_s.empty() ? std::to_string(hands_s.size()) + " hand_present, first at " + shown
                             : !edit.empty()  ? "none in " + std::to_string(edit.size()) + " edit_state"
                                              : "no vision/edit_state at all";
  t.check(name + ": no hand_present", !edit.empty() && hands_s.empty(), detail);
}

}  // namespace

void c_t9_with(TestContext& t, bool is_edit_monitor_threaded) {
  const std::optional<Inputs> inputs = checked_inputs(t, [&t] { return read_inputs(t); }, summary);
  if (!inputs) {
    return;
  }
  const WorkFolder work("c_t9");
  const fs::path maze_files_dir = work.path() / "maze_files";
  save_maze_files({*inputs->maze}, maze_files_dir);
  if (inputs->synthetic) {
    const fs::path clip_dir = work.path() / fs::u8path(std::string(kSyntheticClipName));
    write_c_t9_clip(clip_dir, *inputs->maze, inputs->config, *inputs->synthetic);
    check_clip(t, std::string(kSyntheticClipName), *inputs, clip_dir, maze_files_dir, is_edit_monitor_threaded);
    return;
  }
  for (const Json& clip : inputs->clips) {
    const std::string name = clip.get<std::string>();
    const fs::path clip_dir = t.fixture_dir() / fs::u8path(name);
    std::error_code error;
    if (!fs::is_directory(clip_dir, error)) {
      t.check(name + ": clip usable (Vision read the maze: edit_state clear)", false, "no " + name + "/ clip");
      continue;
    }
    check_clip(t, name, *inputs, clip_dir, maze_files_dir, is_edit_monitor_threaded);
  }
}

void c_t9(TestContext& t) { c_t9_with(t, true); }

}  // namespace ondos::vision::requirement_tests
