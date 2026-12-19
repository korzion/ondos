#include "ondos/glove_controller/bt4_analysis.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "text_parsing.h"

namespace ondos::glove_controller::bt4 {
namespace {

struct RxSample {
  double x_deg = 0.0;
  double y_deg = 0.0;
  bool is_calibrated = false;
};

std::optional<RxSample> parse_rx_sample(std::string_view text) {
  const std::vector<std::string_view> fields = detail::split_char(text, ',');
  if (fields.size() < 6 || fields[0] != "rx") {
    return std::nullopt;
  }
  const auto x_deg = detail::parse_double(fields[3]);
  const auto y_deg = detail::parse_double(fields[4]);
  const auto is_cal = detail::parse_int64(fields[5]);
  if (!x_deg || !y_deg || !is_cal) {
    return std::nullopt;
  }
  return RxSample{*x_deg, *y_deg, *is_cal != 0};
}

bool is_calibrated_motor_on(std::string_view text) {
  const std::vector<std::string_view> fields = detail::split_char(text, ',');
  if (fields.size() < 2 || fields[0] != kMotorOnLine) {
    return false;
  }
  return fields[1] == std::to_string(kCalibratedPatternId);
}

PhaseReading summarize_phase(const std::vector<RxSample>& samples) {
  if (samples.empty()) {
    return PhaseReading{};
  }
  double sum_x = 0.0;
  double sum_y = 0.0;
  double max_abs_x = 0.0;
  double max_abs_y = 0.0;
  bool all_calibrated = true;

  for (const RxSample& sample : samples) {
    sum_x += sample.x_deg;
    sum_y += sample.y_deg;
    max_abs_x = std::max(max_abs_x, std::abs(sample.x_deg));
    max_abs_y = std::max(max_abs_y, std::abs(sample.y_deg));
    all_calibrated = all_calibrated && sample.is_calibrated;
  }

  const auto count = static_cast<double>(samples.size());
  PhaseReading reading;
  reading.sample_count = samples.size();
  reading.mean_x_deg = sum_x / count;
  reading.mean_y_deg = sum_y / count;
  reading.max_abs_x_deg = max_abs_x;
  reading.max_abs_y_deg = max_abs_y;
  reading.is_calibrated_always = all_calibrated;
  return reading;
}

}  // namespace

Bt4Result analyse(const std::vector<LogEntry>& entries) {
  Bt4Result result;
  std::map<std::string, std::vector<RxSample>> samples_by_phase;
  std::optional<std::string> current_phase;
  bool is_waiting_for_motor = false;  // after a calibrate command, until the next phase starts

  for (const LogEntry& entry : entries) {
    if ((entry.source == kSourceGlove || entry.source == kSourceReceiver) && detail::starts_with(entry.text, "err,")) {
      result.errors.push_back(entry.source + ": " + entry.text);
    }
    if (entry.source == kSourceReceiver && detail::starts_with(entry.text, "ok,calibrate")) {
      ++result.calibrate_ack_count;
    }

    if (entry.source == kSourcePc) {
      const std::vector<std::string_view> fields = detail::split_char(entry.text, ',');
      if (entry.text == kCalibrateMarker) {
        result.calibrate_motor_on.push_back(false);
        is_waiting_for_motor = true;
      } else if (fields[0] == kPhaseMarker && fields.size() >= 2) {
        is_waiting_for_motor = false;
        current_phase = std::string(fields[1]);
        samples_by_phase.try_emplace(*current_phase);
      } else if (fields[0] == kPhaseEndMarker) {
        current_phase.reset();
      }
    } else if (is_waiting_for_motor && entry.source == kSourceGlove && is_calibrated_motor_on(entry.text)) {
      result.calibrate_motor_on.back() = true;
    } else if (current_phase.has_value() && entry.source == kSourceReceiver) {
      const auto sample = parse_rx_sample(entry.text);
      if (sample) {
        samples_by_phase[*current_phase].push_back(*sample);
      }
    }
  }

  for (const auto& [name, samples] : samples_by_phase) {
    result.readings.emplace(name, summarize_phase(samples));
  }
  return result;
}

double tilt_change_deg(const PhaseReading& reading, Axis axis) {
  return axis == Axis::kX ? reading.mean_x_deg : reading.mean_y_deg;
}

double position_b_difference_deg(const PhaseReading& reading) {
  return std::max(std::abs(reading.mean_x_deg), std::abs(reading.mean_y_deg));
}

}  // namespace ondos::glove_controller::bt4
