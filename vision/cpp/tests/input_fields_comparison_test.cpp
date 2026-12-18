// Comparison test of the input checks (#298, CONTRIBUTING, C++ port).
//
// vision/tests/input_fields.py was given each value of golden/input_fields/python_input_fields_golden.json under
// each check; what it returned, or the text of its InputError (KeyError for a missing field), is saved there (see
// golden/input_fields/README.md). The C++ checks get the same fields and must return the same values and throw the
// same texts. python_repr must give Python's repr() of every value.
#include <gtest/gtest.h>

#include <fstream>
#include <optional>
#include <string>

#include "input_fields.h"
#include "ondos/json.h"

namespace ondos::vision::tests {
namespace {

const Json& golden() {
  static const Json data = [] {
    std::ifstream input(std::string(ONDOS_VISION_GOLDEN_DIR) + "/input_fields/python_input_fields_golden.json");
    return Json::parse(input);
  }();
  return data;
}

template <typename T>
std::optional<T> optional_arg(const Json& args, const char* key) {
  return args.contains(key) ? std::optional<T>(args.at(key).get<T>()) : std::nullopt;
}

// The value the C++ check returns, as JSON, for the case's function and arguments.
Json run_check(const Json& c) {
  const std::string function = c.at("function");
  const Json& args = c.at("args");
  const Json& fields = c.at("fields");
  const std::string name = c.value("name", "v");
  if (function == "whole_number") {
    return whole_number(fields, name, args.at("minimum").get<int>());
  }
  if (function == "number") {
    return number(fields, name, optional_arg<double>(args, "minimum"));
  }
  if (function == "numbers") {
    return numbers(fields, name, args.at("count").get<std::size_t>());
  }
  if (function == "number_range") {
    return number_range(fields, name);
  }
  if (function == "whole_numbers") {
    return whole_numbers(fields, name, args.at("count").get<std::size_t>(), args.at("lowest").get<int>(),
                         optional_arg<int>(args, "highest"));
  }
  throw std::logic_error("unknown function " + function);
}

// The Python text with an object value written with sorted keys, as C++ writes it.
std::string expected_error(const Json& c) {
  std::string text = c.at("error");
  if (c.contains("repr_in_file_order")) {
    const std::string in_file_order = c.at("repr_in_file_order");
    text.replace(text.find(in_file_order), in_file_order.size(), c.at("repr_sorted").get<std::string>());
  }
  return text;
}

TEST(InputFieldsComparison, ReturnsAndRefusesAsThePythonChecks) {
  const auto& cases = golden().at("cases");
  ASSERT_EQ(cases.size(), 352U);
  for (const auto& c : cases) {
    SCOPED_TRACE(c.at("function").get<std::string>() + " " + c.at("args").dump() + " " + c.at("fields").dump());
    if (c.contains("error")) {
      try {
        const Json value = run_check(c);
        ADD_FAILURE() << "no InputError, returned " << value.dump();
      } catch (const InputError& e) {
        EXPECT_EQ(e.what(), expected_error(c));
      }
    } else {
      // Python's json.dumps wrote 7.0 for a float, so compare as numbers.
      EXPECT_EQ(run_check(c), c.at("value"));
    }
  }
}

TEST(InputFieldsComparison, PythonReprOfEveryValue) {
  for (const auto& item : golden().at("reprs")) {
    EXPECT_EQ(python_repr(item.at("value")), item.at("repr").get<std::string>()) << item.at("value").dump();
  }
}

TEST(InputFieldsComparison, IsNumberAsPython) {
  for (const auto& item : golden().at("is_number")) {
    EXPECT_EQ(is_number(item.at("value")), item.at("is_number").get<bool>()) << item.at("value").dump();
  }
}

}  // namespace
}  // namespace ondos::vision::tests
