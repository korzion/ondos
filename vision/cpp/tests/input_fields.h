// Field checks of the test inputs (params.json) of the C tests, as vision/tests/input_fields.py (#298): an input that
// a test cannot use throws InputError, which the test reports as one failed check instead of stopping.
//
// The error texts are those of Python, so run_test prints the same lines; values are shown as Python's repr()
// shows them (python_repr).
#pragma once

#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "ondos/json.h"

namespace ondos::vision::tests {

// An input the test cannot use.
class InputError : public std::invalid_argument {
 public:
  using std::invalid_argument::invalid_argument;
};

// A field that is not there: Python's KeyError, whose text is the repr of the name ('name').
class MissingFieldError : public InputError {
 public:
  using InputError::InputError;
};

// fields[name]; throws MissingFieldError when fields is not an object or has no such field.
const Json& field(const Json& fields, const std::string& name);

// A JSON number that is finite and not a boolean (JSON has no NaN or infinity, so every JSON number is finite).
bool is_number(const Json& value);

// fields[name], a whole number of at least minimum. 7.9, 7.0 and true are refused (int() would take them).
int whole_number(const Json& fields, const std::string& name, int minimum);

// fields[name], a number (of at least minimum, when given).
double number(const Json& fields, const std::string& name, std::optional<double> minimum = std::nullopt);

// fields[name], a list of count numbers.
std::vector<double> numbers(const Json& fields, const std::string& name, std::size_t count);

// fields[name], [lowest, highest].
std::vector<double> number_range(const Json& fields, const std::string& name);

// fields[name], a list of count whole numbers from lowest (to highest, when given).
std::vector<int> whole_numbers(const Json& fields, const std::string& name, std::size_t count, int lowest,
                               std::optional<int> highest = std::nullopt);

// The text Python's repr() gives for the value that json.load made of this JSON: None, True, 7, 7.0, 'text', [1, 2],
// {'a': 1}. Object keys come in sorted order (Python keeps the file's order).
std::string python_repr(const Json& value);

}  // namespace ondos::vision::tests
