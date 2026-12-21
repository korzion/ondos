// Unit tests for B-T4 offline analysis (bt4_analysis.h / .cpp), ported from glove-controller/tests/test_bt4.py.
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <sstream>
#include <string>
#include <vector>

#include "ondos/glove_controller/bt4_analysis.h"

namespace ondos::glove_controller::bt4 {
namespace {

constexpr int kSamples = 30;  // 0.6 s at 50 Hz

std::string format_two_decimals(double value) {
  std::ostringstream out;
  out << std::fixed << std::setprecision(2) << value;
  return out.str();
}

std::vector<LogEntry> make_phase_lines(const std::string& name, double mean_x, double mean_y, double t_s,
                                       int is_calibrated = 1, int samples = kSamples) {
  std::vector<LogEntry> entries;
  entries.push_back(LogEntry{t_s, "pc", "phase," + name});
  for (int i = 0; i < samples; ++i) {
    entries.push_back(LogEntry{t_s + 0.01 * (i + 1), "receiver",
                               "rx," + std::to_string(i) + "," + std::to_string(i * 20000) + "," +
                                   format_two_decimals(mean_x) + "," + format_two_decimals(mean_y) + "," +
                                   std::to_string(is_calibrated)});
  }
  entries.push_back(LogEntry{t_s + 0.01 * (samples + 1), "pc", "phase_end"});
  return entries;
}

std::vector<LogEntry> make_good_capture(const std::string& skip_phase = "") {
  struct PhaseData {
    std::string_view name;
    double x;
    double y;
  };
  const std::array<PhaseData, 7> phases = {{
      {kPhaseHoldA, 0.2, -0.3},
      {kPhaseRight, 15.0, 2.0},
      {kPhaseLeft, -14.0, -1.0},
      {kPhaseForward, 1.0, 16.0},
      {kPhaseBack, -1.0, -15.0},
      {kPhasePositionB, 9.0, -6.0},
      {kPhaseHoldB, -0.4, 0.5},
  }};

  std::vector<LogEntry> entries = {
      {0.1, "pc", "calibrate"},
      {0.11, "receiver", "ok,calibrate,1000"},
      {0.5, "glove", "motor_on,4,7000"},
      {18.5, "pc", "calibrate"},
      {18.51, "receiver", "ok,calibrate,2000"},
      {18.9, "glove", "motor_on,4,9000"},
  };

  for (std::size_t index = 0; index < phases.size(); ++index) {
    if (phases[index].name == skip_phase) {
      continue;
    }
    const std::vector<LogEntry> lines = make_phase_lines(
        std::string(phases[index].name), phases[index].x, phases[index].y, 1.0 + 3.0 * static_cast<double>(index));
    entries.insert(entries.end(), lines.begin(), lines.end());
  }
  return entries;
}

TEST(Bt4Analysis, MeanAndLargestValueOfPhaseAreRead) {
  const std::vector<LogEntry> entries = {
      {0.0, "pc", "phase,right"},
      {0.1, "receiver", "rx,1,1,10.0,2.0,1"},
      {0.2, "receiver", "rx,2,2,14.0,-4.0,1"},
      {0.3, "pc", "phase_end"},
  };
  const PhaseReading reading = analyse(entries).readings.at("right");
  EXPECT_EQ(reading.sample_count, 2U);
  EXPECT_DOUBLE_EQ(reading.mean_x_deg, 12.0);
  EXPECT_DOUBLE_EQ(reading.mean_y_deg, -1.0);
  EXPECT_DOUBLE_EQ(reading.max_abs_x_deg, 14.0);
  EXPECT_DOUBLE_EQ(reading.max_abs_y_deg, 4.0);
  EXPECT_TRUE(reading.is_calibrated_always);
  EXPECT_DOUBLE_EQ(tilt_change_deg(reading, Axis::kX), 12.0);
  EXPECT_DOUBLE_EQ(tilt_change_deg(reading, Axis::kY), -1.0);
}

TEST(Bt4Analysis, LinesOutsidePhaseAndGloveLinesAreIgnored) {
  const std::vector<LogEntry> outside = {
      {0.0, "receiver", "rx,0,0,50.0,50.0,1"},
      {1.0, "pc", "phase,right"},
      {1.1, "receiver", "rx,1,1,10.0,0.0,1"},
      {1.2, "pc", "phase_end"},
      {2.0, "receiver", "rx,2,2,50.0,50.0,1"},
  };
  EXPECT_EQ(analyse(outside).readings.at("right").sample_count, 1U);

  const std::vector<LogEntry> glove_rx = {
      {1.0, "pc", "phase,right"},
      {1.1, "glove", "rx,1,1,10.0,0.0,1"},
      {1.2, "pc", "phase_end"},
  };
  EXPECT_EQ(analyse(glove_rx).readings.at("right").sample_count, 0U);
}

TEST(Bt4Analysis, IsCalibratedMustBeOneOnEveryLine) {
  std::vector<LogEntry> entries = make_phase_lines("hold_a", 0.0, 0.0, 0.0);
  entries.push_back({5.0, "pc", "phase,hold_b"});
  entries.push_back({5.1, "receiver", "rx,1,1,0.0,0.0,0"});
  entries.push_back({5.2, "pc", "phase_end"});
  const Bt4Result result = analyse(entries);
  EXPECT_TRUE(result.readings.at("hold_a").is_calibrated_always);
  EXPECT_FALSE(result.readings.at("hold_b").is_calibrated_always);

  const std::vector<LogEntry> one_uncal = {
      {0.0, "pc", "phase,hold_a"},
      {0.1, "receiver", "rx,1,1,0.0,0.0,1"},
      {0.2, "receiver", "rx,2,2,0.0,0.0,0"},
      {0.3, "receiver", "rx,3,3,0.0,0.0,1"},
      {0.4, "pc", "phase_end"},
  };
  EXPECT_FALSE(analyse(one_uncal).readings.at("hold_a").is_calibrated_always);
}

TEST(Bt4Analysis, GarbledRxLinesAreSkipped) {
  const std::vector<LogEntry> entries = {
      {0.0, "pc", "phase,right"},
      {0.1, "receiver", "rx,1,1,abc,2.0,1"},
      {0.2, "receiver", "rx,1,1,3.0"},
      {0.3, "receiver", "rx,1,1,5.0,1.0,1"},
      {0.4, "pc", "phase_end"},
  };
  EXPECT_EQ(analyse(entries).readings.at("right").sample_count, 1U);
}

TEST(Bt4Analysis, NanAndInfSamplesAreKeptLikePythonFloat) {
  std::vector<LogEntry> nan_entries = make_phase_lines("hold_a", 0.0, 0.0, 0.0);
  nan_entries.insert(nan_entries.end() - 1, {0.35, "receiver", "rx,99,99000,nan,0.0,1"});
  const PhaseReading nan_reading = analyse(nan_entries).readings.at("hold_a");
  EXPECT_EQ(nan_reading.sample_count, static_cast<std::size_t>(kSamples + 1));
  EXPECT_TRUE(std::isnan(nan_reading.mean_x_deg));
  EXPECT_DOUBLE_EQ(nan_reading.mean_y_deg, 0.0);

  const std::vector<LogEntry> inf_entries = {
      {0.0, "pc", "phase,hold_a"},
      {0.1, "receiver", "rx,1,1,inf,-inf,1"},
      {0.2, "receiver", "rx,2,2,0.0,0.0,1"},
      {0.3, "pc", "phase_end"},
  };
  const PhaseReading inf_reading = analyse(inf_entries).readings.at("hold_a");
  EXPECT_EQ(inf_reading.sample_count, 2U);
  EXPECT_TRUE(std::isinf(inf_reading.mean_x_deg) && inf_reading.mean_x_deg > 0.0);
  EXPECT_TRUE(std::isinf(inf_reading.mean_y_deg) && inf_reading.mean_y_deg < 0.0);
  EXPECT_TRUE(std::isinf(inf_reading.max_abs_x_deg) && inf_reading.max_abs_x_deg > 0.0);
  EXPECT_TRUE(std::isinf(inf_reading.max_abs_y_deg) && inf_reading.max_abs_y_deg > 0.0);
}

TEST(Bt4Analysis, CalibrateAcksErrorsPositionBDifferenceAndMissingPhase) {
  std::vector<LogEntry> entries = make_good_capture();
  entries.push_back({1.0, "receiver", "err,rx_queue_full"});
  entries.push_back({1.0, "glove", "err,x"});
  const Bt4Result result = analyse(entries);
  EXPECT_EQ(result.calibrate_ack_count, 2U);
  EXPECT_EQ(result.errors, (std::vector<std::string>{"receiver: err,rx_queue_full", "glove: err,x"}));

  PhaseReading reading;
  reading.sample_count = 1;
  reading.mean_x_deg = -3.0;
  reading.mean_y_deg = 7.0;
  EXPECT_DOUBLE_EQ(position_b_difference_deg(reading), 7.0);

  const Bt4Result missing_back = analyse(make_good_capture("back"));
  EXPECT_EQ(missing_back.readings.count("back"), 0U);
}

TEST(Bt4Analysis, CalibratedPatternRules) {
  // Wrong pattern ID does not count.
  std::vector<LogEntry> wrong_pattern = make_good_capture();
  for (LogEntry& entry : wrong_pattern) {
    if (entry.text == "motor_on,4,7000") {
      entry.text = "motor_on,1,7000";
    }
  }
  EXPECT_EQ(analyse(wrong_pattern).calibrate_motor_on, (std::vector<bool>{false, true}));

  // Early (before calibrate) and late (after phase started) do not count.
  std::vector<LogEntry> early_late;
  for (const LogEntry& entry : make_good_capture()) {
    if (entry.text != "motor_on,4,7000") {
      early_late.push_back(entry);
    }
  }
  early_late.push_back({0.05, "glove", "motor_on,4,1"});
  early_late.push_back({1.5, "glove", "motor_on,4,2"});
  std::stable_sort(early_late.begin(), early_late.end(),
                   [](const LogEntry& lhs, const LogEntry& rhs) { return lhs.t_s < rhs.t_s; });
  EXPECT_EQ(analyse(early_late).calibrate_motor_on, (std::vector<bool>{false, true}));

  // Receiver motor_on lines do not count.
  std::vector<LogEntry> receiver_motor = make_good_capture();
  for (LogEntry& entry : receiver_motor) {
    if (entry.text == "motor_on,4,7000") {
      entry.source = "receiver";
    }
  }
  EXPECT_EQ(analyse(receiver_motor).calibrate_motor_on, (std::vector<bool>{false, true}));
}

}  // namespace
}  // namespace ondos::glove_controller::bt4
