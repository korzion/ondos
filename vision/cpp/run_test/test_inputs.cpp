#include "test_inputs.h"

#include <fstream>
#include <sstream>

namespace ondos::vision::requirement_tests {

namespace fs = std::filesystem;

fs::path input_path(const TestContext& t, const std::string& name) {
  const fs::path in_input_folder = t.fixture_dir() / fs::u8path(name);
  std::error_code error;
  return fs::exists(in_input_folder, error) ? in_input_folder : fs::path(ONDOS_REPO_DIR) / fs::u8path(name);
}

std::vector<Json> read_jsonl(const fs::path& path) {
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    throw std::runtime_error(path.u8string() + ": cannot be read");
  }
  std::vector<Json> lines;
  std::string line;
  while (std::getline(file, line)) {
    if (line.find_first_not_of(" \t\r\n\f\v") != std::string::npos) {
      lines.push_back(Json::parse(line));
    }
  }
  return lines;
}

std::string input_problem(const std::exception& error) {
  if (dynamic_cast<const tests::MissingFieldError*>(&error) != nullptr) {
    return std::string("missing field ") + error.what();
  }
  if (dynamic_cast<const tests::InputError*>(&error) != nullptr) {
    return std::string("InputError: ") + error.what();
  }
  return error.what();
}

}  // namespace ondos::vision::requirement_tests
