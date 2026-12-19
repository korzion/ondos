#include "ondos/vision/config_file.h"

#include <fstream>
#include <system_error>

namespace ondos::vision {
namespace {

std::string joined(const std::set<std::string>& names) {
  std::string text;
  for (const std::string& name : names) {
    text += text.empty() ? name : ", " + name;
  }
  return text;
}

}  // namespace

Json read_json_object(const std::filesystem::path& path) {
  const std::string where = path.u8string();
  std::error_code error;
  if (!std::filesystem::is_regular_file(path, error)) {
    throw ConfigError(where + ": file not found");
  }
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    throw ConfigError(where + ": cannot be read");
  }
  const Json data = Json::parse(input, nullptr, false);
  if (data.is_discarded()) {
    throw ConfigError(where + ": not valid JSON");
  }
  if (!data.is_object()) {
    throw ConfigError(where + ": the top level must be a JSON object");
  }
  return data;
}

void check_fields(const Json& data, const std::set<std::string>& expected_fields, const std::string& where) {
  std::set<std::string> missing = expected_fields;
  std::set<std::string> unknown;
  for (const auto& item : data.items()) {
    const std::string& name = item.key();
    if (name == kCommentKey) {
      continue;
    }
    if (missing.erase(name) == 0) {
      unknown.insert(name);
    }
  }
  if (!missing.empty()) {
    throw ConfigError(where + ": missing field(s) " + joined(missing));
  }
  if (!unknown.empty()) {
    throw ConfigError(where + ": unknown field(s) " + joined(unknown));
  }
}

}  // namespace ondos::vision
