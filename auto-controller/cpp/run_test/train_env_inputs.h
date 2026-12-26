// What the tests that play in TrainEnv share (D-T1, D-T2 and D-T7): reading their inputs, and an input that cannot be
// used as one failed check.
#pragma once

#include <cstdint>
#include <exception>
#include <string>

#include "ondos/auto_controller/train_env_config.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"
#include "ondos/test_suite.h"

namespace ondos::auto_controller::test_runner {

constexpr const char* kParamsCheck = "params.json has the inputs of the test";

// An input the test cannot use: the check that fails and why.
struct RefusedInput {
  std::string check;
  std::string detail;
};

// read(); an exception becomes a RefusedInput of this check.
template <typename Read>
auto required(const std::string& check, Read read) -> decltype(read()) {
  try {
    return read();
  } catch (const std::exception& error) {
    throw RefusedInput{check, error.what()};
  }
}

// Runs the test; an input that cannot be used is one failed check.
void run_with_inputs(TestContext& t, void (*test)(TestContext&));

// A whole number of at least 0; get<int>() would take 99.7 as 99.
std::uint64_t whole_number(const Json& params, const char* name);

// The maze file: a name in the fixture folder, or a path from the repository root (e.g. shared/mazes/).
MazeGrid load_maze(const TestContext& t, const std::string& name);

// ai/config/train_env.json.
TrainEnvConfig load_config();

// TrainEnv does not play this maze (not valid, larger than the plate).
RefusedInput refused_maze(const MazeGrid& maze, const std::exception& error);

// The value as printf writes it ("%.2f", "%g").
std::string number_text(const char* format, double value);

}  // namespace ondos::auto_controller::test_runner
