// Unit tests of the input checks (#298) for what the comparison test does not show: edges of the C++ types.
#include <gtest/gtest.h>

#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#include "input_fields.h"
#include "ondos/json.h"

namespace ondos::vision::tests {
namespace {

TEST(InputFields, AWholeNumberTooLargeForAnIntIsRefused) {
  const Json fields = {{"n", static_cast<std::int64_t>(std::numeric_limits<int>::max()) + 1}};
  EXPECT_THROW((void)whole_number(fields, "n", 0), InputError);
  const Json largest = {{"n", std::numeric_limits<int>::max()}};
  EXPECT_EQ(whole_number(largest, "n", 0), std::numeric_limits<int>::max());
}

TEST(InputFields, AListWithAWholeNumberTooLargeForAnIntIsRefused) {
  const Json beyond_int = {{"a", Json::array({3000000000LL, 1})}};
  EXPECT_THROW((void)whole_numbers(beyond_int, "a", 2, 0), InputError);
  const Json beyond_int64 = {{"a", Json::array({std::numeric_limits<std::uint64_t>::max(), 1})}};
  EXPECT_THROW((void)whole_numbers(beyond_int64, "a", 2, -5), InputError);
  const Json fits = {{"a", Json::array({std::numeric_limits<int>::max(), std::numeric_limits<int>::min()})}};
  EXPECT_EQ(whole_numbers(fits, "a", 2, std::numeric_limits<int>::min()),
            (std::vector<int>{std::numeric_limits<int>::max(), std::numeric_limits<int>::min()}));
}

TEST(InputFields, AnInputErrorIsAnInvalidArgument) {
  const Json fields = {{"n", "seven"}};
  EXPECT_THROW((void)number(fields, "n"), std::invalid_argument);
}

TEST(InputFields, FieldsThatAreNotAnObjectAreRefusedLikeAMissingField) {
  const Json fields = Json::array({1, 2});
  try {
    (void)number(fields, "n");
    FAIL() << "no InputError";
  } catch (const InputError& e) {
    EXPECT_EQ(std::string(e.what()), "'n'");
  }
}

TEST(InputFields, ReprOfObjectKeysIsSorted) {
  EXPECT_EQ(python_repr(Json::parse(R"({"b": 1, "a": null})")), "{'a': None, 'b': 1}");
}

TEST(InputFields, ReprOfFloatsAroundTheNotationLimits) {
  EXPECT_EQ(python_repr(Json(0.0001)), "0.0001");
  EXPECT_EQ(python_repr(Json(0.00001)), "1e-05");
  EXPECT_EQ(python_repr(Json(1e15)), "1000000000000000.0");
  EXPECT_EQ(python_repr(Json(1e16)), "1e+16");
  EXPECT_EQ(python_repr(Json(1.5e300)), "1.5e+300");
  EXPECT_EQ(python_repr(Json(0.1)), "0.1");
}

TEST(InputFields, ReprEscapesControlCharacters) {
  EXPECT_EQ(python_repr(Json(std::string("a\x01" "b\x7f"))), "'a\\x01b\\x7f'");
}

}  // namespace
}  // namespace ondos::vision::tests
