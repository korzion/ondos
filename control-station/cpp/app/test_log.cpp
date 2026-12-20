#include "app/test_log.h"

#include <cstdlib>
#include <memory>
#include <stdexcept>
#include <string>

namespace ondos::control_station {
namespace {

// The value of an environment variable; empty when it is unset. MSVC warns about std::getenv, hence _dupenv_s.
std::string read_environment(const char* variable_name) {
#ifdef _WIN32
  char* value = nullptr;
  std::size_t size = 0;
  if (_dupenv_s(&value, &size, variable_name) != 0 || value == nullptr) {
    return {};
  }
  const std::unique_ptr<char, decltype(&std::free)> owned(value, &std::free);
  return std::string(owned.get());
#else
  const char* value = std::getenv(variable_name);
  return value == nullptr ? std::string() : std::string(value);
#endif
}

}  // namespace

TestLog::TestLog(const std::filesystem::path& path) : file_(std::in_place, path, std::ios::out | std::ios::trunc) {
  if (!*file_) {
    throw std::runtime_error("cannot open the test log " + path.string());
  }
}

TestLog TestLog::from_environment(const char* variable_name) {
  const std::string path = read_environment(variable_name);
  if (path.empty()) {
    return TestLog();
  }
  return TestLog(std::filesystem::path(path));
}

bool TestLog::is_on() const { return file_.has_value(); }

void TestLog::write_line(const Json& line) {
  if (!file_) {
    return;
  }
  *file_ << line.dump() << '\n' << std::flush;
  if (!*file_) {
    throw std::runtime_error("cannot write the test log");
  }
}

}  // namespace ondos::control_station
