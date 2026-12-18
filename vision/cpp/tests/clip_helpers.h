// Clip folders for the C tests (vision/tests/clip_helpers.py, #299): written in the format of `--record`, so the
// tests play them through FrameGrabber as a recorded game.
//
// jittered_arrival_times_s follows once PythonRandom (#394) is on main. RecordingBus is not ported (ondos::fakes
// replaces it) and CommandGrabber comes with VisionNode (#300).
#pragma once

#include <filesystem>
#include <opencv2/core.hpp>
#include <optional>
#include <vector>

namespace ondos::vision::tests {

// The arrival time of the first frame of a written clip (playback keeps only the gaps).
inline constexpr double kClipPlaybackStartS = 0.0;

// A clip folder (video.avi, arrival_times.csv). Without arrival times the frames come exactly every 1 / fps_hz.
// Throws as ClipWriter does, and std::invalid_argument when the counts of frames and arrival times differ (Python's
// zip() silently wrote the shorter count).
void write_clip(const std::filesystem::path& clip_dir, const std::vector<cv::Mat>& frames, double fps_hz,
                const std::optional<std::vector<double>>& arrival_times_s = std::nullopt);

}  // namespace ondos::vision::tests
