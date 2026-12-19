// Reading and checking Vision's JSON configuration files (vision/config_file.py).
#pragma once

#include <filesystem>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>

#include "ondos/json.h"

namespace ondos::vision {

// A JSON file has no comments; this key holds the explanation and is skipped.
inline constexpr std::string_view kCommentKey = "$comment";

// A configuration file is missing, unreadable, or has a missing or wrong field.
class ConfigError : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

// Reads a JSON file whose top level is an object. Throws ConfigError when the file is missing, is not JSON or is not
// an object.
Json read_json_object(const std::filesystem::path& path);

// Throws ConfigError when a field is missing or unknown (a typo must not be ignored silently); kCommentKey is allowed.
// where names the object in the message.
void check_fields(const Json& data, const std::set<std::string>& expected_fields, const std::string& where);

}  // namespace ondos::vision
