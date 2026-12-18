// Freshness check of one input (IF-03: every reader keeps the max delays of its field tables,
// because each program publishes at its own rate). It compares the envelope timestamp_s of the newest message with
// at_s; pass now_s() (clock.h) as at_s, the same laptop clock that stamped timestamp_s.
#pragma once

#include <optional>

namespace ondos {

class Freshness {
 public:
  explicit Freshness(double max_age_ms);

  // Envelope timestamp_s of the newest message of this input.
  void mark(double timestamp_s);

  // False before the first message and after forget(), and once the newest message is older than max_age_ms.
  [[nodiscard]] bool is_fresh(double at_s) const;

  // Age of the newest message in ms; empty before the first message.
  [[nodiscard]] std::optional<double> age_ms(double at_s) const;

  // Treat the input as missing again, e.g. after a new maze or a new game.
  void forget();

  [[nodiscard]] double max_age_ms() const;

 private:
  double max_age_ms_;
  std::optional<double> newest_timestamp_s_;
};

}  // namespace ondos
