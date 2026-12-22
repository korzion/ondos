#include "test_inputs.h"

#include <array>
#include <cstddef>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace ondos::vision::requirement_tests {
namespace {

constexpr std::size_t kNumberTextSize = 64;

}  // namespace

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

VisionVariables vision_variables(const Json& changes) {
  if (!changes.is_object()) {
    throw tests::InputError("variables must be an object of Vision variables, got " + tests::python_repr(changes));
  }
  VisionVariables variables;
  for (const auto& [name, requested] : changes.items()) {
    // One by one: apply() takes nothing of a message with one value of the wrong type.
    variables.apply({{name, requested}});
    if (!variables.values().contains(name)) {
      throw tests::InputError("variables: " + tests::python_repr(Json(name)) + " is not a Vision variable");
    }
    const Json& used = variables.get(name);
    if (used != requested) {
      throw tests::InputError("variables: " + name + " = " + tests::python_repr(requested) +
                              " is not taken, Vision uses " + tests::python_repr(used));
    }
  }
  return variables;
}

std::string plain_text(const Json& value) {
  return value.is_string() ? value.get<std::string>() : tests::python_repr(value);
}

std::string number_text(const char* spec, double value) {
  std::array<char, kNumberTextSize> text{};
  std::snprintf(text.data(), text.size(), spec, value);
  return text.data();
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
