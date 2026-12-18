#include "ondos/freshness.h"

#include <algorithm>

namespace ondos {

Freshness::Freshness(double max_age_ms) : max_age_ms_(max_age_ms) {}

void Freshness::mark(double timestamp_s) {
  // A late, older message does not make the input look older than it is.
  newest_timestamp_s_ = newest_timestamp_s_ ? std::max(*newest_timestamp_s_, timestamp_s) : timestamp_s;
}

bool Freshness::is_fresh(double at_s) const {
  const auto age = age_ms(at_s);
  return age.has_value() && *age <= max_age_ms_;
}

std::optional<double> Freshness::age_ms(double at_s) const {
  if (!newest_timestamp_s_) {
    return std::nullopt;
  }
  return (at_s - *newest_timestamp_s_) * 1000.0;
}

void Freshness::forget() { newest_timestamp_s_.reset(); }

double Freshness::max_age_ms() const { return max_age_ms_; }

}  // namespace ondos
