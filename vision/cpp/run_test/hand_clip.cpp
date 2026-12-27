#include "hand_clip.h"

#include <vector>

#include "input_fields.h"

namespace ondos::vision::requirement_tests {
namespace {

constexpr std::size_t kColourChannels = 3;  // hand_bgr: blue, green, red
constexpr int kMaxLevel = 255;

}  // namespace

HandClipLook hand_clip_look(const Json& synthetic) {
  HandClipLook look;
  look.seed = static_cast<unsigned int>(tests::whole_number(synthetic, "seed", 0));
  look.jitter_ms = tests::number(synthetic, "jitter_ms", 0.0);
  look.gain = tests::number(synthetic, "gain", 0.0);
  look.offset = tests::number(synthetic, "offset");
  look.noise_sigma = tests::number(synthetic, "noise_sigma", 0.0);
  look.blur_sigma_px = tests::number(synthetic, "blur_sigma_px", 0.0);
  const std::vector<int> bgr = tests::whole_numbers(synthetic, "hand_bgr", kColourChannels, 0, kMaxLevel);
  look.hand_bgr = cv::Scalar(bgr[0], bgr[1], bgr[2]);
  return look;
}

tests::Lighting frame_light(const HandClipLook& look, std::size_t frame_index) {
  tests::Lighting light;
  light.gain = look.gain;
  light.offset = look.offset;
  light.noise_sigma = look.noise_sigma;
  light.blur_sigma_px = look.blur_sigma_px;
  light.seed = look.seed + static_cast<unsigned int>(frame_index);
  return light;
}

}  // namespace ondos::vision::requirement_tests
