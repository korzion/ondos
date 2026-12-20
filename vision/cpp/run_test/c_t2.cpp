// C-T2 Delay (C-R2): frame_age_ms of vision/ball, logged in an IF-09 recording of a game, is below 40 ms.
// Inputs and the synthetic recording: vision/fixtures/C-T2/README.md.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

#include "c_tests.h"
#include "input_fields.h"
#include "ondos/generated/messages.h"
#include "ondos/generated/topics.h"
#include "ondos/json.h"
#include "ondos/message.h"
#include "python_random.h"
#include "test_inputs.h"

namespace ondos::vision::requirement_tests {
namespace {

using tests::field;
using tests::InputError;
using tests::number;
using tests::number_range;
using tests::whole_number;

constexpr const char* kLiveVisionWriter = "vision";  // a replayed line has the writer replay (IF-09): it does not count
constexpr double kPercentile95 = 0.95;
constexpr std::size_t kNumberTextSize = 64;
// ASSUMPTION (#54): until a game is recorded with the camera (#229), the recording is synthetic: vision/ball at
// fps_hz for duration_s with frame_age_ms drawn from a range, made at test time from the seed, with Python's random
// numbers (the same samples as vision/run_test.py).
constexpr double kSyntheticStartS = 1796155200.0;  // Unix time of the first line of the synthetic recording
constexpr double kSyntheticBallStepMm = 0.5;       // the synthetic ball wanders this much per frame
constexpr int kMessageVersion = 1;

// The fields of a vision/ball line that the test reads.
struct BallLine {
  double t_recv_s = 0.0;
  std::string writer;
  double frame_age_ms = 0.0;
};

struct Inputs {
  std::vector<BallLine> balls;
  std::string source;
  double max_frame_age_ms = 0.0;
  double min_duration_s = 0.0;
};

// Python's format(value, spec) for the float specs the test prints (".1f", "g").
std::string formatted(const char* spec, double value) {
  char text[kNumberTextSize];
  std::snprintf(text, sizeof(text), spec, value);
  return text;
}

std::string one_decimal(double value) { return formatted("%.1f", value); }
std::string short_number(double value) { return formatted("%g", value); }

// A recording line of vision/ball (the header line has no topic).
bool is_vision_ball(const Json& line) {
  if (!line.contains("topic") || !line.at("topic").is_string()) {
    return false;
  }
  return line.at("topic").get_ref<const std::string&>() == topics::kVisionBall;
}

// The vision/ball lines of an IF-09 recording (the header line and the other topics are not needed).
std::vector<BallLine> recording_balls(const TestContext& t, const std::string& name) {
  std::vector<BallLine> balls;
  for (const Json& line : read_jsonl(input_path(t, name))) {
    if (!is_vision_ball(line)) {
      continue;
    }
    const Json& message = line.at("msg");
    balls.push_back({line.at("t_recv_s").get<double>(), message.at("writer").get<std::string>(),
                     message.at("frame_age_ms").get<double>()});
  }
  return balls;
}

Json synthetic_message(std::int64_t seq, double t_s, double x_mm, double y_mm, double frame_age_ms) {
  return {{"timestamp_s", t_s},
          {"seq", seq},
          {"version", kMessageVersion},
          {"writer", kLiveVisionWriter},
          {"x_mm", x_mm},
          {"y_mm", y_mm},
          {"vx_mm_s", 0.0},
          {"vy_mm_s", 0.0},
          {"is_visible", true},
          {"is_predicted", false},
          {"is_on_exit", false},
          {"frame_age_ms", frame_age_ms},
          {"meas_x_mm", x_mm},
          {"meas_y_mm", y_mm}};
}

// The synthetic recording: each line is a valid vision/ball message (IF-04), as Python checks it.
std::vector<BallLine> synthetic_balls(const Json& synthetic) {
  const auto seed = static_cast<std::uint32_t>(whole_number(synthetic, "seed", 0));
  const double duration_s = number(synthetic, "duration_s", 0.0);
  const double fps_hz = number(synthetic, "fps_hz", 1.0);
  const std::vector<double> frame_age_ms = number_range(synthetic, "frame_age_ms");
  tests::PythonRandom random(seed);
  std::vector<BallLine> balls;
  double x_mm = 0.0;
  double y_mm = 0.0;
  const auto line_count = static_cast<std::int64_t>(std::nearbyint(duration_s * fps_hz)) + 1;  // Python's round()
  for (std::int64_t seq = 0; seq < line_count; ++seq) {
    x_mm += random.uniform(-kSyntheticBallStepMm, kSyntheticBallStepMm);
    y_mm += random.uniform(-kSyntheticBallStepMm, kSyntheticBallStepMm);
    const double t_s = kSyntheticStartS + static_cast<double>(seq) / fps_hz;
    const Json message = synthetic_message(seq, t_s, x_mm, y_mm, random.uniform(frame_age_ms[0], frame_age_ms[1]));
    CheckLog log;
    if (!parse_message<msg::VisionBall>(message, log) || log.is_rejected()) {
      throw InputError("the synthetic vision/ball message is not valid: " + log.rejection);
    }
    balls.push_back({t_s, kLiveVisionWriter, message.at("frame_age_ms").get<double>()});
  }
  return balls;
}

Inputs read_inputs(const TestContext& t) {
  const Json params = t.load_json("params.json");
  Inputs inputs;
  inputs.max_frame_age_ms = number(params, "max_frame_age_ms", 0.0);
  inputs.min_duration_s = number(params, "min_duration_s", 0.0);
  const Json synthetic = field(params, "synthetic");
  const Json recording = field(params, "recording");
  if (!recording.is_null()) {
    inputs.balls = recording_balls(t, recording.get<std::string>());
    inputs.source = recording.get<std::string>();
    return inputs;
  }
  if (synthetic.is_null()) {
    throw InputError("recording and synthetic are both null: there is nothing to check");
  }
  inputs.balls = synthetic_balls(synthetic);
  inputs.source = "synthetic recording";
  return inputs;
}

// The 95th percentile by nearest rank.
double percentile_95(std::vector<double> values) {
  std::sort(values.begin(), values.end());
  const auto rank = static_cast<std::ptrdiff_t>(std::ceil(kPercentile95 * static_cast<double>(values.size())));
  return values[static_cast<std::size_t>(std::max<std::ptrdiff_t>(0, rank - 1))];
}

void print_summary(const std::vector<double>& ages_ms, double duration_s) {
  double sum_ms = 0.0;
  for (const double age_ms : ages_ms) {
    sum_ms += age_ms;
  }
  const auto count = static_cast<double>(ages_ms.size());
  const std::string rate = duration_s > 0 ? ", " + one_decimal(count / duration_s) + " per s" : "";
  std::cout << "  " << ages_ms.size() << " vision/ball samples in " << one_decimal(duration_s) << " s" << rate
            << ", frame_age_ms mean " << one_decimal(sum_ms / count) << ", 95th percentile "
            << one_decimal(percentile_95(ages_ms)) << ", max "
            << one_decimal(*std::max_element(ages_ms.begin(), ages_ms.end())) << '\n';
}

}  // namespace

void c_t2(TestContext& t) {
  const auto inputs = checked_inputs(t, [&t] { return read_inputs(t); }, [](const Inputs& i) { return i.source; });
  if (!inputs) {
    return;
  }
  const std::vector<BallLine>& balls = inputs->balls;
  std::vector<double> ages_ms;
  std::size_t not_live = 0;
  for (const BallLine& ball : balls) {
    ages_ms.push_back(ball.frame_age_ms);
    not_live += ball.writer != kLiveVisionWriter ? 1 : 0;
  }
  const double duration_s = balls.empty() ? 0.0 : balls.back().t_recv_s - balls.front().t_recv_s;
  if (!ages_ms.empty()) {
    print_summary(ages_ms, duration_s);
  }
  const std::string count = std::to_string(ages_ms.size());
  t.check("the recording holds live Vision output", !ages_ms.empty() && not_live == 0,
          std::to_string(not_live) + " of " + count + " vision/ball lines not written by " + kLiveVisionWriter);
  t.check("the recording is at least " + short_number(inputs->min_duration_s) + " s long",
          duration_s >= inputs->min_duration_s, one_decimal(duration_s) + " s");
  std::vector<double> too_old_ms;
  std::copy_if(ages_ms.begin(), ages_ms.end(), std::back_inserter(too_old_ms),
               [&inputs](double age_ms) { return age_ms >= inputs->max_frame_age_ms; });
  std::string detail = std::to_string(too_old_ms.size()) + " of " + count + " at or above it";
  if (!too_old_ms.empty()) {
    detail += ", the oldest " + one_decimal(*std::max_element(too_old_ms.begin(), too_old_ms.end())) + " ms";
  }
  t.check("every frame_age_ms below " + short_number(inputs->max_frame_age_ms) + " ms",
          !ages_ms.empty() && too_old_ms.empty(), detail);
}

}  // namespace ondos::vision::requirement_tests
