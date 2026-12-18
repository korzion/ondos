#include "ondos/recording_writer.h"

#include <stdexcept>
#include <string>

#include "recording_format.h"

namespace ondos {
namespace {

void write_text_line(std::ofstream& file, const std::filesystem::path& path, const std::string& text) {
  file << text << '\n';  // always \n, also on Windows: the file is opened in binary mode
  if (!file) {
    throw std::runtime_error("cannot write to " + path.u8string());
  }
}

}  // namespace

std::filesystem::path RecordingWriter::free_path(const std::filesystem::path& folder, const std::string& game_id) {
  const auto file_name = [&game_id](const std::string& suffix) {
    return game_id + suffix + detail::kRecordingFileExtension;
  };
  std::filesystem::path candidate = folder / file_name("");
  for (int copy_number = 2; std::filesystem::exists(candidate); ++copy_number) {
    candidate = folder / file_name("-" + std::to_string(copy_number));
  }
  return candidate;
}

RecordingWriter::RecordingWriter(const std::filesystem::path& path, const RecordingHeader& header) : path_(path) {
  if (std::filesystem::exists(path_)) {
    throw std::runtime_error("recording exists, it is never overwritten: " + path_.u8string());
  }
  if (path_.has_parent_path()) {
    std::filesystem::create_directories(path_.parent_path());  // the Recorder makes the recording folder
  }
  file_.open(path_, std::ios::out | std::ios::binary);
  if (!file_) {
    throw std::runtime_error("cannot create " + path_.u8string());
  }
  write_text_line(file_, path_, detail::recording_header_text(header));
}

void RecordingWriter::write(const RecordingLine& line) {
  write_text_line(file_, path_, detail::recording_line_text(line));
}

void RecordingWriter::flush() {
  file_.flush();
  if (!file_) {
    throw std::runtime_error("cannot write to " + path_.u8string());
  }
}

const std::filesystem::path& RecordingWriter::path() const { return path_; }

}  // namespace ondos
