#include "clip_helpers.h"

#include <algorithm>
#include <cstddef>
#include <stdexcept>
#include <string>

#include "ondos/vision/clip_writer.h"

namespace ondos::vision::tests {
namespace {

constexpr double kMsPerS = 1000.0;

}  // namespace

std::vector<double> jittered_arrival_times_s(int frame_count, double fps_hz, double jitter_ms, PythonRandom& rng) {
  if (frame_count < 1) {
    throw std::invalid_argument("jittered_arrival_times_s: frame_count must be at least 1, got " +
                                std::to_string(frame_count));
  }
  const double period_s = 1.0 / fps_hz;
  const double jitter_s = jitter_ms / kMsPerS;
  std::vector<double> times_s = {kClipPlaybackStartS};
  for (int frame = 1; frame < frame_count; ++frame) {
    // The same operations in the same order as Python, so the sums round the same way.
    const double planned_s = kClipPlaybackStartS + frame * period_s + rng.uniform(-jitter_s, jitter_s);
    times_s.push_back(std::max(planned_s, times_s.back()));
  }
  return times_s;
}

void write_clip(const std::filesystem::path& clip_dir, const std::vector<cv::Mat>& frames, double fps_hz,
                const std::optional<std::vector<double>>& arrival_times_s) {
  if (arrival_times_s && arrival_times_s->size() != frames.size()) {
    throw std::invalid_argument("write_clip: " + std::to_string(frames.size()) + " frames but " +
                                std::to_string(arrival_times_s->size()) + " arrival times");
  }
  ClipWriter writer(clip_dir, fps_hz);
  for (std::size_t index = 0; index < frames.size(); ++index) {
    const double t_arrival_s =
        arrival_times_s ? (*arrival_times_s)[index] : kClipPlaybackStartS + static_cast<double>(index) / fps_hz;
    writer.write(frames[index], t_arrival_s);
  }
}

}  // namespace ondos::vision::tests
