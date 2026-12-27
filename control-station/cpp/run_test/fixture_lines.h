// Fixture files (IF-09) and their messages, for the tests that make or change the messages before they play them.
#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "ondos/json.h"
#include "ondos/recording.h"
#include "ondos/test_suite.h"

namespace ondos::control_station::requirement_tests {

std::vector<FixtureLine> read_fixture_lines(const TestContext& t, const std::string& file);

// Throws std::runtime_error if the file cannot be written.
void write_fixture_lines(const std::filesystem::path& file, const std::vector<FixtureLine>& lines);

// The first message on the topic. Throws std::runtime_error, naming the file the lines came from, if there is none.
Json message_on(const std::vector<FixtureLine>& lines, std::string_view topic, const std::string& file);

// What is wrong with the messages by their topic schemas, each problem once.
std::vector<std::string> message_problems(const std::vector<FixtureLine>& lines);

// Prints the PASS or FAIL line for message_problems; true if there are none.
bool check_messages(TestContext& t, const std::vector<FixtureLine>& lines);

}  // namespace ondos::control_station::requirement_tests
