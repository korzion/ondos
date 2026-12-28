// What the synthetic clips with a hand over the plate share (C-T5, C-T8): the light, the noise and the colour of the
// hand, from the "synthetic" fields of params.json, as vision/run_test.py reads and draws them.
#pragma once

#include <cstddef>
#include <opencv2/core.hpp>

#include "camera_frames.h"
#include "ondos/json.h"

namespace ondos::vision::requirement_tests {

struct HandClipLook {
  unsigned int seed = 0;
  double jitter_ms = 0.0;
  double gain = 0.0;
  double offset = 0.0;
  double noise_sigma = 0.0;
  double blur_sigma_px = 0.0;
  cv::Scalar hand_bgr;
};

// Checks and reads the fields. A missing field throws MissingFieldError, a wrong value InputError.
HandClipLook hand_clip_look(const Json& synthetic);

// The light of one frame, with its own camera noise.
tests::Lighting frame_light(const HandClipLook& look, std::size_t frame_index);

}  // namespace ondos::vision::requirement_tests
