// B-T3 Disconnect (B-R4): after gameinfo off the glove plays the disconnected pattern within 1 s (plus the margin of
// the PC's reading), and GloveData keeps arriving without long gaps (fixtures/B-T3/README.md).
#include <string>

#include "b_tests.h"
#include "ondos/glove_controller/bt3_analysis.h"
#include "ondos/glove_controller/number_text.h"
#include "ondos/glove_controller/session_log.h"

namespace ondos::glove_controller::requirement_tests {
namespace {

constexpr double kMsPerS = 1000.0;

}  // namespace

void b_t3(TestContext& t) {
  const bt3::DisconnectResult result = bt3::analyse(parse_log(read_text(t.path("capture.log"))));
  t.check("no error lines in the logs", result.errors.empty(), join_sorted_unique(result.errors));
  if (!t.check("the script stopped GameInfo (gameinfo off)", result.has_gameinfo_off)) {
    return;
  }
  t.check("the receiver confirmed gameinfo off (ok line)", result.has_ok_for_off);
  t.check("the glove was quiet while GameInfo flowed", !result.is_pattern_played_before_off);
  const double limit_s = bt3::kDisconnectLimitS + bt3::kMeasurementMarginS;
  t.check("the disconnected pattern within " + fixed_text(limit_s, 2) + " s of gameinfo off",
          result.pattern_delay_s && *result.pattern_delay_s <= limit_s,
          result.pattern_delay_s ? fixed_text(*result.pattern_delay_s, 3) + " s" : "no pattern");
  t.check("GloveData keeps arriving for " + fixed_text(bt3::kMinTimeAfterPatternS, 0) + " s after the pattern",
          result.rx_after_pattern_count > 0 && result.time_after_pattern_s >= bt3::kMinTimeAfterPatternS,
          std::to_string(result.rx_after_pattern_count) + " rx lines, " + fixed_text(result.time_after_pattern_s, 1) +
              " s");
  t.check("no gap between rx lines above " + fixed_text(bt3::kMaxGloveDataGapS * kMsPerS, 0) + " ms",
          result.max_gap_s && *result.max_gap_s < bt3::kMaxGloveDataGapS,
          result.max_gap_s ? "longest gap " + fixed_text(*result.max_gap_s * kMsPerS, 0) + " ms" : "no rx lines");
}

}  // namespace ondos::glove_controller::requirement_tests
