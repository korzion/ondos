// B-T1 Rate and delay (B-R1): rate 50 ± 2 Hz, at most 2 % loss and the 95th percentile of RTT/2 at most 30 ms, from the
// glove.log and receiver.log of one capture (fixtures/B-T1/README.md).
#include <cmath>
#include <cstddef>
#include <string>

#include "b_tests.h"
#include "ondos/glove_controller/bt1_analysis.h"
#include "ondos/glove_controller/number_text.h"

namespace ondos::glove_controller::requirement_tests {
namespace {

constexpr double kRateHz = 50.0;
constexpr double kRateToleranceHz = 2.0;
constexpr double kMaxLossPercent = 2.0;
constexpr double kMaxDelayP95Ms = 30.0;
// ASSUMPTION (#41): the method says "60 s" and "the receiver echoes every 10th one", but not how much a capture may
// differ from that. A person stops the logs by hand, so 58 s still counts; 5 echoes per second give 290 delays in
// 58 s, and 100 are enough for a 95th percentile. STARTING VALUES.
constexpr double kMinDurationS = 58.0;
constexpr std::size_t kMinDelaySamples = 100;

}  // namespace

void b_t1(TestContext& t) {
  const std::string glove_text = read_text(t.path("glove.log"));
  const std::string receiver_text = read_text(t.path("receiver.log"));
  const bt1::Bt1Result result = bt1::analyse(bt1::parse_glove_log(glove_text), bt1::parse_receiver_log(receiver_text));
  t.check("no error lines in the logs", result.errors.empty(), join_sorted_unique(result.errors));
  t.check("the capture lasts at least " + fixed_text(kMinDurationS, 0) + " s", result.duration_s >= kMinDurationS,
          fixed_text(result.duration_s, 1) + " s");
  const std::string rate_text = result.rate_hz ? fixed_text(*result.rate_hz, 2) + " Hz" : "no packets";
  t.check("rate " + fixed_text(kRateHz, 0) + " ± " + fixed_text(kRateToleranceHz, 0) + " Hz",
          result.rate_hz && std::abs(*result.rate_hz - kRateHz) <= kRateToleranceHz, rate_text);
  const long long lost = static_cast<long long>(result.sent_count) - static_cast<long long>(result.received_count);
  t.check("loss at most " + fixed_text(kMaxLossPercent, 0) + " %", result.loss_percent <= kMaxLossPercent,
          fixed_text(result.loss_percent, 2) + " % (" + std::to_string(lost) + " of " +
              std::to_string(result.sent_count) + " lost)");
  t.check("no seq arrives twice (one run, not two captures mixed)", result.duplicate_count == 0,
          std::to_string(result.duplicate_count) + " repeated rx lines");
  t.check("at least " + std::to_string(kMinDelaySamples) + " delay samples",
          result.delay_ms.size() >= kMinDelaySamples,
          std::to_string(result.delay_ms.size()) + " echoes, " + std::to_string(result.unmatched_echo_count) +
              " without a tx line");
  t.check("95th percentile of RTT/2 at most " + fixed_text(kMaxDelayP95Ms, 0) + " ms",
          result.delay_p95_ms && *result.delay_p95_ms <= kMaxDelayP95Ms,
          result.delay_p95_ms ? fixed_text(*result.delay_p95_ms, 1) + " ms" : "no echoes");
}

}  // namespace ondos::glove_controller::requirement_tests
