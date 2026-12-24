#include "ondos/glove_controller/bt1_analysis.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <unordered_set>
#include <utility>

#include "text_parsing.h"

namespace ondos::glove_controller::bt1 {
namespace {

struct SeqAndTime {
  std::uint16_t seq = 0;
  std::uint32_t t_us = 0;
};

// Parses "<kind>,<seq>,<t_us>[,...]"; returns nullopt for cut-off or garbled serial lines.
std::optional<SeqAndTime> parse_seq_and_time(const std::vector<std::string_view>& fields) {
  if (fields.size() < 3) {
    return std::nullopt;
  }
  const auto seq = detail::parse_int64(fields[1]);
  const auto t_us = detail::parse_int64(fields[2]);
  if (!seq || !t_us) {
    return std::nullopt;
  }
  if (*seq < 0 || static_cast<std::uint64_t>(*seq) >= kSeqModulo) {
    return std::nullopt;
  }
  if (*t_us < 0 || static_cast<std::uint64_t>(*t_us) >= kClockModuloUs) {
    return std::nullopt;
  }
  return SeqAndTime{static_cast<std::uint16_t>(*seq), static_cast<std::uint32_t>(*t_us)};
}

double compute_duration_s(const std::vector<std::uint32_t>& arrival_t_us) {
  if (arrival_t_us.size() < 2) {
    return 0.0;
  }
  const std::uint32_t span_us = static_cast<std::uint32_t>(arrival_t_us.back() - arrival_t_us.front());
  return static_cast<double>(span_us) / kUsPerS;
}

}  // namespace

GloveLog parse_glove_log(std::string_view text) {
  GloveLog log;
  detail::for_each_line(text, [&log](std::string_view raw_line) {
    const std::string_view line = detail::trim_ascii(raw_line);
    if (line.empty()) {
      return;
    }
    const std::vector<std::string_view> fields = detail::split_char(line, ',');
    const std::string_view kind = fields[0];
    if (kind == "err" && fields.size() >= 2) {
      log.errors.push_back("glove: " + std::string(fields[1]));
      return;
    }
    if (kind != "tx" && kind != "txfail" && kind != "echo") {
      return;
    }
    const auto parsed = parse_seq_and_time(fields);
    if (!parsed) {
      return;
    }
    if (kind == "tx") {
      log.sent_seqs.push_back(parsed->seq);
      log.tx_t_us_by_seq[parsed->seq] = parsed->t_us;
    } else if (kind == "txfail") {
      log.failed_seqs.push_back(parsed->seq);
    } else {
      log.echoes.push_back(EchoEvent{parsed->seq, parsed->t_us});
    }
  });
  return log;
}

ReceiverLog parse_receiver_log(std::string_view text) {
  ReceiverLog log;
  detail::for_each_line(text, [&log](std::string_view raw_line) {
    const std::string_view line = detail::trim_ascii(raw_line);
    if (line.empty()) {
      return;
    }
    const std::vector<std::string_view> fields = detail::split_char(line, ',');
    if (fields[0] == "err" && fields.size() >= 2) {
      log.errors.push_back("receiver: " + std::string(fields[1]));
      return;
    }
    if (fields[0] != "rx") {
      return;
    }
    const auto parsed = parse_seq_and_time(fields);
    if (!parsed) {
      return;
    }
    const auto [it, inserted] = log.first_rx_t_us_by_seq.emplace(parsed->seq, parsed->t_us);
    if (!inserted) {
      ++log.duplicate_count;
      return;
    }
    log.arrival_t_us.push_back(parsed->t_us);
  });
  return log;
}

DelaySummary delays_ms(const GloveLog& glove) {
  DelaySummary summary;
  summary.delay_ms.reserve(glove.echoes.size());
  for (const EchoEvent& echo : glove.echoes) {
    const auto it = glove.tx_t_us_by_seq.find(echo.seq);
    if (it == glove.tx_t_us_by_seq.end()) {
      ++summary.unmatched_echo_count;
      continue;
    }
    // Unsigned 32-bit subtraction wraps modulo 2^32, matching the ESP32 micros() counter.
    const std::uint32_t rtt_us = static_cast<std::uint32_t>(echo.t_us - it->second);
    summary.delay_ms.push_back(static_cast<double>(rtt_us) / 2.0 / kUsPerMs);
  }
  return summary;
}

double percentile(const std::vector<double>& values, double percent) {
  if (values.empty()) {
    throw std::invalid_argument("percentile requires at least one value");
  }
  std::vector<double> ordered = values;
  std::sort(ordered.begin(), ordered.end());
  const auto raw_rank =
      static_cast<std::ptrdiff_t>(std::ceil(percent / 100.0 * static_cast<double>(ordered.size())));
  const std::size_t rank =
      static_cast<std::size_t>(std::clamp<std::ptrdiff_t>(raw_rank, 1, static_cast<std::ptrdiff_t>(ordered.size())));
  return ordered[rank - 1];
}

Bt1Result analyse(const GloveLog& glove, const ReceiverLog& receiver) {
  const std::unordered_set<std::uint16_t> sent_seqs(glove.sent_seqs.begin(), glove.sent_seqs.end());
  std::unordered_set<std::uint16_t> all_sent_seqs = sent_seqs;
  all_sent_seqs.insert(glove.failed_seqs.begin(), glove.failed_seqs.end());

  std::size_t received_count = 0;
  for (const std::uint16_t seq : sent_seqs) {
    if (receiver.first_rx_t_us_by_seq.find(seq) != receiver.first_rx_t_us_by_seq.end()) {
      ++received_count;
    }
  }

  const std::size_t sent_count = all_sent_seqs.size();
  const double loss_percent =
      sent_count > 0 ? 100.0 * static_cast<double>(sent_count - received_count) / static_cast<double>(sent_count)
                     : 100.0;

  const double duration_s = compute_duration_s(receiver.arrival_t_us);
  const std::size_t arrival_count = receiver.arrival_t_us.size();
  const std::optional<double> rate_hz =
      (arrival_count >= 2 && duration_s > 0.0)
          ? std::optional<double>(static_cast<double>(arrival_count - 1) / duration_s)
          : std::nullopt;

  DelaySummary delay_summary = delays_ms(glove);

  Bt1Result result;
  result.sent_count = sent_count;
  result.received_count = received_count;
  result.loss_percent = loss_percent;
  result.duration_s = duration_s;
  result.rate_hz = rate_hz;
  if (!delay_summary.delay_ms.empty()) {
    result.delay_p95_ms = percentile(delay_summary.delay_ms, kDelayPercentile);
  }
  result.delay_ms = std::move(delay_summary.delay_ms);
  result.unmatched_echo_count = delay_summary.unmatched_echo_count;
  result.duplicate_count = receiver.duplicate_count;
  result.errors.reserve(glove.errors.size() + receiver.errors.size());
  result.errors.insert(result.errors.end(), glove.errors.begin(), glove.errors.end());
  result.errors.insert(result.errors.end(), receiver.errors.begin(), receiver.errors.end());
  return result;
}

}  // namespace ondos::glove_controller::bt1
