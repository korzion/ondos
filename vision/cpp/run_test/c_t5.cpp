// C-T5 Lost ball (C-R5): with the ball covered by a hand, is_visible = false within 200 ms, and tracking back within 3
// frames after the hand is gone. Inputs: vision/fixtures/C-T5/README.md.
//
// As in vision/run_test.py: each clip plays through the whole of Vision (clip_run.h), which gives one vision/ball per
// frame. The test knows in which frames the hand hides the ball (from its own drawing, or from hidden_frames of a
// recorded clip) and computes the expected result from them and the frame times of the clip.
#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

#include "c_tests.h"
#include "camera_frames.h"
#include "clip_helpers.h"
#include "clip_run.h"
#include "hand_clip.h"
#include "input_fields.h"
#include "maze_layouts.h"
#include "ondos/board_point.h"
#include "ondos/generated/topics.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"
#include "ondos/test_suite.h"
#include "ondos/vision/clip_writer.h"
#include "ondos/vision/vision_config.h"
#include "ondos/vision/vision_variables.h"
#include "python_random.h"
#include "test_inputs.h"

namespace ondos::vision::requirement_tests {
namespace {

namespace fs = std::filesystem;
using tests::field;
using tests::InputError;
using tests::number;
using tests::numbers;
using tests::python_repr;
using tests::whole_number;

constexpr double kMsPerS = 1000.0;
constexpr double kStartGapMm = 5.0;  // gap between the fingertips and the ball before the hand slides in
constexpr double kBallRadiusMm = tests::kBallDiameterMm / 2;  // as camera_frame() draws the ball
constexpr std::size_t kBoardDimensions = 2;

// The frames in which the hand hides any part of the ball.
struct HiddenFrames {
  std::size_t first = 0;
  std::size_t last = 0;
};

// The hand comes in at cover_from_frame, slides over the ball in slide_frames frames, stays for cover_frames frames
// and slides out the same way.
struct SyntheticClip {
  int frames = 0;
  double fps_hz = 0.0;
  BoardPoint ball_mm;
  std::vector<double> ball_speed_mm_s;
  int cover_from_frame = 0;
  int cover_frames = 0;
  int slide_frames = 0;
};

struct Clip {
  std::string name;
  std::optional<SyntheticClip> synthetic;
  std::optional<HiddenFrames> hidden;  // of a synthetic clip: known once it is written
};

struct Inputs {
  double lost_within_ms = 0.0;
  int back_within_frames = 0;
  std::vector<Clip> clips;
  std::optional<HandClipLook> look;  // empty: recorded clips
  std::optional<MazeGrid> maze;
  VisionConfig config;
  Json variable_changes;
  double lost_timeout_ms = 0.0;
};

// ------------------------------------------------------------ inputs

// The ball is seen before the hand comes, and the hand is gone before the last frame.
SyntheticClip read_synthetic_clip(const Json& clip, const std::string& name) {
  SyntheticClip read;
  read.frames = whole_number(clip, "frames", 1);
  read.fps_hz = number(clip, "fps_hz", 1.0);
  const std::vector<double> ball_mm = numbers(clip, "ball_mm", kBoardDimensions);
  read.ball_mm = {ball_mm[0], ball_mm[1]};
  read.ball_speed_mm_s = numbers(clip, "ball_speed_mm_s", kBoardDimensions);
  read.cover_from_frame = whole_number(clip, "cover_from_frame", 1);
  read.cover_frames = whole_number(clip, "cover_frames", 1);
  read.slide_frames = whole_number(clip, "slide_frames", 0);
  if (read.cover_from_frame + read.cover_frames + 2 * read.slide_frames >= read.frames) {
    throw InputError(name + ": the hand must be gone before the last of its " + std::to_string(read.frames) +
                     " frames");
  }
  return read;
}

HiddenFrames read_hidden_frames(const Json& clip, const std::string& name) {
  const std::vector<int> frames = tests::whole_numbers(clip, "hidden_frames", 2, 1);
  if (frames[0] > frames[1]) {
    throw InputError(name + ": hidden_frames must be [first, last], got " + python_repr(Json(frames)));
  }
  return {static_cast<std::size_t>(frames[0]), static_cast<std::size_t>(frames[1])};
}

std::vector<Clip> read_clips(const Json& clips, bool is_synthetic) {
  const auto is_object = [](const Json& clip) { return clip.is_object(); };
  if (!clips.is_array() || clips.empty() || !std::all_of(clips.begin(), clips.end(), is_object)) {
    throw InputError("clips must be a list of at least one clip, got " + python_repr(clips));
  }
  const Json names = names_of(clips);
  if (!are_own_folder_names(names)) {
    throw InputError("every clip needs a name of its own, a folder name without / or \\, got " + python_repr(names));
  }
  std::vector<Clip> read;
  for (const Json& entry : clips) {
    Clip clip;
    clip.name = entry.at("name").get<std::string>();
    if (is_synthetic) {
      clip.synthetic = read_synthetic_clip(entry, clip.name);
    } else {
      clip.hidden = read_hidden_frames(entry, clip.name);
    }
    read.push_back(clip);
  }
  return read;
}

Inputs read_inputs(const TestContext& t) {
  const Json params = t.load_json("params.json");
  Inputs inputs;
  const Json synthetic = field(params, "synthetic");  // a copy: gcc sees a dangling reference in field()
  if (!synthetic.is_null()) {
    inputs.look = hand_clip_look(synthetic);
    inputs.maze = MazeGrid::load(input_path(t, field(params, "maze_file").get<std::string>()));
  }
  inputs.lost_within_ms = number(params, "lost_within_ms", 0.0);
  inputs.back_within_frames = whole_number(params, "back_within_frames", 0);
  inputs.clips = read_clips(field(params, "clips"), inputs.look.has_value());
  inputs.config = vision_config(t, field(params, "vision_config"));
  inputs.variable_changes = field(params, "variables");
  inputs.lost_timeout_ms = vision_variables(inputs.variable_changes).get("lost_timeout_ms").get<double>();
  return inputs;
}

std::string summary(const Inputs& inputs) {
  return "lost within " + number_text("%g", inputs.lost_within_ms) + " ms, back within " +
         std::to_string(inputs.back_within_frames) + " frames, " + std::to_string(inputs.clips.size()) +
         " clips; Vision lost_timeout_ms " + number_text("%g", inputs.lost_timeout_ms);
}

// ------------------------------------------------------------ synthetic clips
// ASSUMPTION (#57, as in vision/run_test.py): until the ball is recorded under a hand, the clips are synthetic camera
// frames with a hand drawn over the ball.

// How far right of the ball the palm centre is in this frame (0 = right above it); empty without a hand.
std::optional<double> hand_offset_mm(const SyntheticClip& clip, int frame) {
  const int end = clip.cover_from_frame + 2 * clip.slide_frames + clip.cover_frames;  // first frame without the hand
  if (frame < clip.cover_from_frame || frame >= end) {
    return std::nullopt;
  }
  const int frames_in = frame - clip.cover_from_frame + 1;
  const int frames_out = end - frame;
  const double slid_fraction = static_cast<double>(std::min(frames_in, frames_out)) / (clip.slide_frames + 1);
  if (slid_fraction >= 1.0) {
    return 0.0;
  }
  return (1.0 - slid_fraction) * (tests::kHandReachMm + kBallRadiusMm + kStartGapMm);
}

// Writes one clip. Gives the frames in which the hand hides any part of the ball: the test's own record of the cover;
// empty when the hand never hides it (the ball left the frame, say).
std::optional<HiddenFrames> write_synthetic_clip(const SyntheticClip& clip, const Inputs& inputs,
                                                 const fs::path& clip_dir) {
  const HandClipLook& look = *inputs.look;
  tests::PythonRandom random(look.seed);
  const std::vector<double> times_s =
      tests::jittered_arrival_times_s(clip.frames, clip.fps_hz, look.jitter_ms, random);
  std::optional<HiddenFrames> hidden;
  ClipWriter writer(clip_dir, clip.fps_hz);
  for (std::size_t index = 0; index < times_s.size(); ++index) {
    const BoardPoint ball_mm{clip.ball_mm.x_mm + clip.ball_speed_mm_s[0] * times_s[index],
                             clip.ball_mm.y_mm + clip.ball_speed_mm_s[1] * times_s[index]};
    cv::Mat frame = tests::camera_frame(*inputs.maze, inputs.config, {}, {}, ball_mm);
    if (const std::optional<double> offset_mm = hand_offset_mm(clip, static_cast<int>(index))) {
      const cv::Mat hand =
          tests::polygon_mask(tests::hand_polygons_mm({ball_mm.x_mm + *offset_mm, ball_mm.y_mm}), inputs.config);
      const cv::Mat ball =
          tests::polygon_mask({tests::outline_mm(ball_mm, kBallRadiusMm, kBallRadiusMm)}, inputs.config);
      frame.setTo(look.hand_bgr, hand);
      if (cv::countNonZero(hand & ball) > 0) {
        hidden = HiddenFrames{hidden ? hidden->first : index, index};
      }
    }
    writer.write(tests::apply_lighting(frame, frame_light(look, index)), times_s[index]);
  }
  writer.close();
  return hidden;
}

// ------------------------------------------------------------ the checks (the texts of vision/run_test.py)

// One played clip: the vision/ball of every frame and the frame times.
struct PlayedClip {
  std::string name;
  std::vector<Json> balls;
  std::vector<double> times_s;

  [[nodiscard]] bool is_visible(std::size_t frame) const { return balls[frame].at("is_visible").get<bool>(); }
  [[nodiscard]] double ms_between(std::size_t first, std::size_t second) const {
    return (times_s[second] - times_s[first]) * kMsPerS;
  }
  // The last frame up to this one in which the ball was detected.
  [[nodiscard]] std::optional<std::size_t> last_measured(std::size_t frame) const {
    for (std::size_t index = frame + 1; index-- > 0;) {
      if (is_measured(balls[index])) {
        return index;
      }
    }
    return std::nullopt;
  }
  // The frames from first up to end in which the ball is visible, or not visible.
  [[nodiscard]] std::vector<std::size_t> frames_with(bool is_wanted_visible, std::size_t first,
                                                     std::size_t end) const {
    std::vector<std::size_t> frames;
    for (std::size_t frame = first; frame < end; ++frame) {
      if (is_visible(frame) == is_wanted_visible) {
        frames.push_back(frame);
      }
    }
    return frames;
  }
  // The first frame from first up to end in which the ball is detected; end without one.
  [[nodiscard]] std::size_t first_measured(std::size_t first, std::size_t end) const {
    std::size_t frame = first;
    while (frame < end && !is_measured(balls[frame])) {
      ++frame;
    }
    return frame;
  }
};

std::string list_text(const std::vector<std::size_t>& frames) { return python_repr(Json(frames)); }

// While the last detection is younger than lost_timeout_ms, the ball is visible, and predicted when it is not detected
// (C.8: the filter bridges the gap).
void check_no_early_loss(TestContext& t, const PlayedClip& clip, double lost_timeout_ms) {
  std::string early;
  for (std::size_t frame = 0; frame < clip.balls.size(); ++frame) {
    const std::optional<std::size_t> last = clip.last_measured(frame);
    if (!last || clip.ms_between(*last, frame) >= lost_timeout_ms) {
      continue;
    }
    const Json& ball = clip.balls[frame];
    if (!clip.is_visible(frame) || (ball.at("meas_x_mm").is_null() && !ball.at("is_predicted").get<bool>())) {
      early += (early.empty() ? "" : "; ") + std::string("frame ") + std::to_string(frame) + " (" +
               number_text("%.0f", clip.ms_between(*last, frame)) + " ms after the detection)";
    }
  }
  t.check(clip.name + ": not lost while the last detection is younger than " + number_text("%g", lost_timeout_ms) +
              " ms",
          early.empty(), early.empty() ? std::to_string(clip.balls.size()) + " frames" : early);
}

// C-R5: is_visible = false within lost_within_ms of the last detection. ASSUMPTION (#57, #151): a frame only comes
// every frame period, so the loss may come up to one frame period later (the gap of that frame). Once lost, the ball
// stays lost until it is detected again.
void check_lost_in_time(TestContext& t, const PlayedClip& clip, const HiddenFrames& hidden, double lost_within_ms) {
  const std::string limit_text = clip.name + ": is_visible false within " + number_text("%g", lost_within_ms) + " ms";
  const std::vector<std::size_t> not_visible = clip.frames_with(false, hidden.first, clip.balls.size());
  if (not_visible.empty()) {
    t.check(limit_text, false, "the ball was never lost");
    return;
  }
  const std::size_t lost = not_visible.front();
  const std::size_t last = clip.last_measured(lost).value();  // the clip is usable: detected before the hand
  const double delay_ms = clip.ms_between(last, lost);
  const double limit_ms = lost_within_ms + clip.ms_between(lost - 1, lost);
  const std::size_t back = clip.first_measured(lost, clip.balls.size());
  const std::vector<std::size_t> flickers = clip.frames_with(true, lost, back);
  t.check(limit_text + " (+ one frame period), and stays false", delay_ms <= limit_ms && flickers.empty(),
          "last detection frame " + std::to_string(last) + ", lost in frame " + std::to_string(lost) + ": +" +
              number_text("%.1f", delay_ms) + " ms (limit " + number_text("%.1f", limit_ms) + " ms)" +
              (flickers.empty() ? "" : "; visible again without a detection in frames " + list_text(flickers)));
}

// A cover shorter than lost_timeout_ms is bridged: the ball is never reported lost.
void check_never_lost(TestContext& t, const PlayedClip& clip) {
  const std::vector<std::size_t> lost = clip.frames_with(false, 0, clip.balls.size());
  t.check(clip.name + ": a short cover is bridged, is_visible stays true", lost.empty(),
          lost.empty() ? std::to_string(clip.balls.size()) + " frames visible" : "lost in frames " + list_text(lost));
}

// C-R5: tracking is back within back_within_frames frames after the hand is gone, and stays.
void check_back(TestContext& t, const PlayedClip& clip, const HiddenFrames& hidden, int back_within_frames) {
  const std::string check_name =
      clip.name + ": tracking back within " + std::to_string(back_within_frames) + " frames";
  const std::size_t uncovered = hidden.last + 1;
  const std::size_t limit = uncovered + static_cast<std::size_t>(back_within_frames);
  const std::size_t window_end = std::min(limit, clip.balls.size());
  const std::size_t back = clip.first_measured(uncovered, window_end);
  if (back == window_end) {
    t.check(check_name, false,
            "no detection in frames " + std::to_string(uncovered) + ".." + std::to_string(limit - 1));
    return;
  }
  const std::vector<std::size_t> dropped = clip.frames_with(false, back, clip.balls.size());
  t.check(check_name, dropped.empty(),
          "hand gone in frame " + std::to_string(uncovered) + ", ball detected in frame " + std::to_string(back) +
              " (" + std::to_string(back - uncovered + 1) + ". frame)" +
              (dropped.empty() ? "" : "; lost again in frames " + list_text(dropped)));
}

// One vision/ball per frame, the ball detected in every frame before the hand, and a frame after it. Otherwise the clip
// says nothing about C-R5.
bool is_usable(const PlayedClip& clip, const HiddenFrames& hidden) {
  return clip.balls.size() == clip.times_s.size() && hidden.last + 1 < clip.times_s.size() &&
         std::all_of(clip.balls.begin(), clip.balls.begin() + static_cast<std::ptrdiff_t>(hidden.first), is_measured);
}

// The checks of a usable clip; true when its cover was long enough for the "lost in time" check.
bool check_usable_clip(TestContext& t, const PlayedClip& clip, const HiddenFrames& hidden, const Inputs& inputs) {
  check_no_early_loss(t, clip, inputs.lost_timeout_ms);
  // From the last frame the ball was fully seen to the last frame it was hidden.
  const double cover_ms = clip.ms_between(hidden.first - 1, hidden.last);
  double longest_gap_ms = 0.0;
  for (std::size_t frame = 1; frame < clip.times_s.size(); ++frame) {
    longest_gap_ms = std::max(longest_gap_ms, clip.ms_between(frame - 1, frame));
  }
  const bool is_long_cover = cover_ms >= inputs.lost_within_ms + longest_gap_ms;
  if (is_long_cover) {
    check_lost_in_time(t, clip, hidden, inputs.lost_within_ms);
  } else if (cover_ms < inputs.lost_timeout_ms) {
    check_never_lost(t, clip);
  } else {
    std::cout << "  " << clip.name << ": the cover (" << number_text("%.0f", cover_ms)
              << " ms) is too close to the timeout to say whether it must be lost\n";
  }
  check_back(t, clip, hidden, inputs.back_within_frames);
  return is_long_cover;
}

// Plays and checks one clip; true when its cover was long enough for the "lost in time" check.
bool check_clip(TestContext& t, const Clip& clip, const fs::path& clip_dir, const fs::path& maze_files_dir,
                const Inputs& inputs) {
  const std::string usable_check =
      clip.name + ": clip usable (one vision/ball per frame, ball detected before the hand)";
  std::error_code error;
  if (!fs::is_directory(clip_dir, error)) {
    t.check(usable_check, false, "no " + clip.name + "/ clip in the input");
    return false;
  }
  if (!clip.hidden) {
    t.check(usable_check, false, "the hand never hides the ball");
    return false;
  }
  ClipSetup setup;
  setup.config = inputs.config;
  setup.variable_changes = inputs.variable_changes;
  setup.maze_files_dir = maze_files_dir;
  const ClipPlayback playback = play_clip(clip_dir, setup);
  PlayedClip played{clip.name, {}, playback.frame_times_s};
  for (const TimedMessage& ball : playback.of(topics::kVisionBall)) {
    played.balls.push_back(ball.message);
  }
  const bool is_clip_usable = is_usable(played, *clip.hidden);
  t.check(usable_check, is_clip_usable,
          std::to_string(played.balls.size()) + " vision/ball for " + std::to_string(played.times_s.size()) +
              " frames, hand over the ball in frames " + std::to_string(clip.hidden->first) + ".." +
              std::to_string(clip.hidden->last));
  return is_clip_usable && check_usable_clip(t, played, *clip.hidden, inputs);
}

// C-R5 "is_visible = false within 200 ms" must be checked on at least one clip: a list with only short covers would
// leave out half of the pass criterion.
void check_loss_checked(TestContext& t, const std::string& long_cover_clips, double lost_within_ms) {
  const std::string limit = number_text("%g", lost_within_ms);
  t.check("at least one clip covers the ball long enough to check \"lost within " + limit + " ms\"",
          !long_cover_clips.empty(),
          !long_cover_clips.empty() ? long_cover_clips
                                    : "no usable clip covers the ball for " + limit + " ms and one frame");
}

}  // namespace

void c_t5(TestContext& t) {
  std::optional<Inputs> inputs = checked_inputs(t, [&t] { return read_inputs(t); }, summary);
  if (!inputs) {
    return;
  }
  const WorkFolder work("c_t5");
  const fs::path maze_files_dir = work.path() / "maze_files";  // none: C-T5 needs no maze
  save_maze_files({}, maze_files_dir);
  std::string long_cover_clips;
  for (Clip& clip : inputs->clips) {
    fs::path clip_dir = t.fixture_dir() / fs::u8path(clip.name);
    if (clip.synthetic) {
      clip_dir = work.path() / "clips" / fs::u8path(clip.name);
      fs::create_directories(clip_dir.parent_path());
      clip.hidden = write_synthetic_clip(*clip.synthetic, *inputs, clip_dir);
    }
    if (check_clip(t, clip, clip_dir, maze_files_dir, *inputs)) {
      long_cover_clips += (long_cover_clips.empty() ? "" : ", ") + clip.name;
    }
  }
  check_loss_checked(t, long_cover_clips, inputs->lost_within_ms);
}

}  // namespace ondos::vision::requirement_tests
