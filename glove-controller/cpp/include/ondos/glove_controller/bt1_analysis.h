// B-T1 (rate and delay, B-R1): offline analysis of the glove and receiver serial logs.
//
// Each board has its own 32-bit micros() clock (wraps every ~71.6 minutes), so timestamps are only ever
// subtracted within the same board modulo 2^32.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ondos::glove_controller::bt1 {

inline constexpr std::uint64_t kClockModuloUs = std::uint64_t{1} << 32;
inline constexpr std::uint32_t kSeqModulo = std::uint32_t{1} << 16;
inline constexpr double kUsPerS = 1'000'000.0;
inline constexpr double kUsPerMs = 1000.0;

inline constexpr int kEchoSeqDivisor = 10;  // receiver echoes every 10th GloveData (IF-01 Echo)
inline constexpr double kDelayPercentile = 95.0;

struct EchoEvent {
  std::uint16_t seq = 0;
  std::uint32_t t_us = 0;
};

struct GloveLog {
  std::vector<std::uint16_t> sent_seqs;                          // tx lines, in order
  std::vector<std::uint16_t> failed_seqs;                        // txfail lines: esp_now_send refused them
  std::unordered_map<std::uint16_t, std::uint32_t> tx_t_us_by_seq;  // latest tx time of each seq
  std::vector<EchoEvent> echoes;                                 // echo lines, in order
  std::vector<std::string> errors;                               // "glove: <word>" from err,<word>
};

struct ReceiverLog {
  std::unordered_map<std::uint16_t, std::uint32_t> first_rx_t_us_by_seq;
  std::vector<std::uint32_t> arrival_t_us;  // first arrival time of each seq, in order
  std::size_t duplicate_count = 0;
  std::vector<std::string> errors;  // "receiver: <word>" from err,<word>
};

struct DelaySummary {
  std::vector<double> delay_ms;
  std::size_t unmatched_echo_count = 0;
};

struct Bt1Result {
  std::size_t sent_count = 0;      // distinct seqs in tx union txfail
  std::size_t received_count = 0;  // distinct tx seqs that arrived at the receiver
  double loss_percent = 100.0;
  double duration_s = 0.0;              // first to last arrival, on the receiver clock
  std::optional<double> rate_hz;        // arrivals per second; empty with fewer than 2 arrivals or zero duration
  std::vector<double> delay_ms;         // RTT/2 of every echo that matches a tx line
  std::optional<double> delay_p95_ms;   // nearest-rank 95th percentile; empty without any matched echo
  std::size_t unmatched_echo_count = 0;  // echoes whose seq has no tx line
  std::size_t duplicate_count = 0;
  std::vector<std::string> errors;  // glove errors followed by receiver errors
};

GloveLog parse_glove_log(std::string_view text);
ReceiverLog parse_receiver_log(std::string_view text);
Bt1Result analyse(const GloveLog& glove, const ReceiverLog& receiver);

// RTT/2 in ms for every echo that matches a tx line on the glove clock, plus the count of unmatched echoes.
DelaySummary delays_ms(const GloveLog& glove);

// Nearest-rank percentile (smallest value with at least `percent`% of values at or below it).
// Throws std::invalid_argument if `values` is empty.
double percentile(const std::vector<double>& values, double percent);

}  // namespace ondos::glove_controller::bt1
