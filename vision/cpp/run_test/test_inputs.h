// What the C requirement tests share for their inputs (vision/run_test.py): the inputs check, where an input file is
// found and the Vision variables an input changes.
#pragma once

#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "input_fields.h"
#include "ondos/json.h"
#include "ondos/test_suite.h"
#include "ondos/vision/vision_variables.h"

namespace ondos::vision::requirement_tests {

inline constexpr const char* kInputsCheck = "inputs: params.json and the files it names can be used";

// A name in the input folder, or a path from the repository root such as shared/mazes/demo.json.
std::filesystem::path input_path(const TestContext& t, const std::string& name);

// The lines of a .jsonl file (blank lines skipped). Throws std::runtime_error when the file cannot be read and a Json
// error for a line that is not JSON.
std::vector<Json> read_jsonl(const std::filesystem::path& path);

// Vision's control variables with the changes of the input. Every change must be taken as given: VisionVariables skips
// an unknown name and limits a value, so a typo or a value out of range would go unseen. Throws InputError.
VisionVariables vision_variables(const Json& changes);

// Python's str() of a value: a text without quotes, everything else as python_repr.
std::string plain_text(const Json& value);

// Python's format(value, spec) for the float specs the tests print, as printf writes them ("%.1f", "%g").
std::string number_text(const char* spec, double value);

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
