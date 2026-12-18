#include "clip_helpers.h"

#include <cstddef>
#include <stdexcept>
#include <string>

#include "ondos/vision/clip_writer.h"

namespace ondos::vision::tests {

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
