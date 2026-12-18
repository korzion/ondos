// Writes one IF-09 recording file. Body: Arif.
#pragma once

#include <filesystem>
#include <fstream>
#include <string>

#include "ondos/recording.h"

namespace ondos {

class RecordingWriter {
 public:
  // <folder>/<game_id>.jsonl, or <game_id>-2.jsonl, -3 ... if it exists: a recording is never overwritten.
  static std::filesystem::path free_path(const std::filesystem::path& folder, const std::string& game_id);

  // Creates the file and writes the header line. Throws std::runtime_error if the file exists or cannot be opened.
  RecordingWriter(const std::filesystem::path& path, const RecordingHeader& header);

  void write(const RecordingLine& line);

  // Flushes; the file closes when the writer is destroyed.
  void flush();

  [[nodiscard]] const std::filesystem::path& path() const;

 private:
  std::filesystem::path path_;
  std::ofstream file_;
};

}  // namespace ondos
