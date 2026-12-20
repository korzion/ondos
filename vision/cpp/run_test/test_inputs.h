// What the C requirement tests share for their inputs (vision/run_test.py): the inputs check and where an input file
// is found.
#pragma once

#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "input_fields.h"
#include "ondos/json.h"
#include "ondos/test_suite.h"

namespace ondos::vision::requirement_tests {

inline constexpr const char* kInputsCheck = "inputs: params.json and the files it names can be used";

// A name in the input folder, or a path from the repository root such as shared/mazes/demo.json.
std::filesystem::path input_path(const TestContext& t, const std::string& name);

// The lines of a .jsonl file (blank lines skipped). Throws std::runtime_error when the file cannot be read and a Json
// error for a line that is not JSON.
std::vector<Json> read_jsonl(const std::filesystem::path& path);

// The detail of the failed inputs check for an input the test cannot use, as Python's _checked_inputs writes it for
// a missing field ("missing field 'name'") and an InputError ("InputError: text"). Other errors (broken JSON, a file
// that cannot be read) give their own text.
std::string input_problem(const std::exception& error);

// read(); one passed inputs check with summary(inputs), or one failed check (and nothing) for an input that cannot be
// used: a missing or wrong field, broken JSON, a file that cannot be read.
template <typename Read, typename Summary>
auto checked_inputs(TestContext& t, Read read, Summary summary) -> std::optional<decltype(read())> {
  try {
    auto inputs = read();
    t.check(kInputsCheck, true, summary(inputs));
    return inputs;
  } catch (const std::exception& error) {
    t.check(kInputsCheck, false, input_problem(error));
    return std::nullopt;
  }
}

}  // namespace ondos::vision::requirement_tests
