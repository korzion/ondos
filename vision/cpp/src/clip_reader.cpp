#include "ondos/vision/clip_reader.h"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <locale>
#include <sstream>
#include <string>

#include "ondos/vision/clip_format.h"

namespace ondos::vision {
namespace {

std::vector<std::string> split_row(std::string line) {
  if (!line.empty() && line.back() == '\r') {
    line.pop_back();
  }
  std::vector<std::string> cells;
  std::istringstream row(line);
  std::string cell;
  while (std::getline(row, cell, ',')) {
    cells.push_back(cell);
  }
  return cells;
}

bool is_blank(const std::string& line) { return line.find_first_not_of("\r\n") == std::string::npos; }

// A number written with a dot whatever the locale of the computer is.
double parse_time_s(const std::string& text, const std::filesystem::path& path) {
  std::istringstream input(text);
  input.imbue(std::locale::classic());
  double value = 0.0;
  input >> value;
  if (input.fail() || !(input >> std::ws).eof()) {
    throw ClipReadError(path.u8string() + ": '" + text + "' is not a time in seconds");
  }
  return value;
}

// The t_arrival_s column of every row. As Python's csv.DictReader: blank lines are skipped, and a file without rows
// needs no such column.
std::vector<double> read_arrival_times_s(const std::filesystem::path& path) {
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    throw ClipReadError("cannot read " + path.u8string());
  }
  std::string line;
  std::vector<std::string> header;
  while (header.empty() && std::getline(file, line)) {
    if (!is_blank(line)) {
      header = split_row(line);
    }
  }
  const auto column = std::find(header.begin(), header.end(), kClipArrivalTimeColumn);
  const auto column_index = static_cast<std::size_t>(std::distance(header.begin(), column));
  std::vector<double> times_s;
  while (std::getline(file, line)) {
    if (is_blank(line)) {
      continue;
    }
    const std::vector<std::string> cells = split_row(line);
    if (column == header.end() || column_index >= cells.size()) {
      throw ClipReadError(path.u8string() + ": a row without " + std::string(kClipArrivalTimeColumn));
    }
    times_s.push_back(parse_time_s(cells[column_index], path));
  }
  return times_s;
}

}  // namespace

ClipReader::ClipReader(const std::filesystem::path& clip_dir)
    : arrival_times_s_(read_arrival_times_s(clip_dir / kClipArrivalTimesFileName)) {
  const std::filesystem::path video_path = clip_dir / kClipVideoFileName;
  if (!std::filesystem::exists(video_path) || !video_.open(video_path.string(), kClipVideoBackend)) {
    throw ClipReadError("cannot open " + video_path.u8string());
  }
}

std::optional<cv::Mat> ClipReader::read_frame() {
  if (is_finished()) {
    return std::nullopt;
  }
  cv::Mat frame;
  if (!video_.read(frame)) {
    next_index_ = arrival_times_s_.size();
    return std::nullopt;
  }
  ++next_index_;
  return frame;
}

bool ClipReader::is_finished() const { return next_index_ >= arrival_times_s_.size(); }

double ClipReader::next_offset_s() const { return arrival_times_s_.at(next_index_) - arrival_times_s_.front(); }

}  // namespace ondos::vision
