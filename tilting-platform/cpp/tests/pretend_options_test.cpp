// Unit tests for pretend_esp32 command-line option parsing (pretend_options.h / .cpp).
#include <gtest/gtest.h>

#include <stdexcept>
#include <string>
#include <vector>

#include "pretend_options.h"

namespace ondos::pretend {
namespace {

TEST(PretendOptions, DefaultsMatchPythonTool) {
  const PretendOptions opt = parse_options({});
  EXPECT_EQ(opt.port, 7000U);
  EXPECT_DOUBLE_EQ(opt.rate_hz, 50.0);
  EXPECT_FALSE(opt.is_glove_connected);
  EXPECT_DOUBLE_EQ(opt.gap_every_s, 0.0);
  EXPECT_DOUBLE_EQ(opt.gap_ms, 100.0);
  EXPECT_FALSE(opt.is_verbose);
  EXPECT_FALSE(opt.is_help_requested);
}

TEST(PretendOptions, ParsesAllSupportedOptions) {
  const PretendOptions opt = parse_options({
      "--port", "7123",
      "--rate-hz", "40.5",
      "--glove",
      "--gap-every-s", "5",
      "--gap-ms", "80",
      "-v",
  });
  EXPECT_EQ(opt.port, 7123U);
  EXPECT_DOUBLE_EQ(opt.rate_hz, 40.5);
  EXPECT_TRUE(opt.is_glove_connected);
  EXPECT_DOUBLE_EQ(opt.gap_every_s, 5.0);
  EXPECT_DOUBLE_EQ(opt.gap_ms, 80.0);
  EXPECT_TRUE(opt.is_verbose);
  EXPECT_FALSE(opt.is_help_requested);
}

TEST(PretendOptions, ParsesLongVerboseAndHelpFlags) {
  EXPECT_TRUE(parse_options({"--verbose"}).is_verbose);
  EXPECT_TRUE(parse_options({"--help"}).is_help_requested);
  EXPECT_TRUE(parse_options({"-h"}).is_help_requested);
  EXPECT_NE(usage_text().find("--port"), std::string::npos);
  EXPECT_NE(usage_text().find("--glove"), std::string::npos);
}

TEST(PretendOptions, ParsesInlineEqualsValues) {
  const PretendOptions opt = parse_options({"--port=7000", "--rate-hz=40", "--gap-every-s=2.5", "--gap-ms=50"});
  EXPECT_EQ(opt.port, 7000U);
  EXPECT_DOUBLE_EQ(opt.rate_hz, 40.0);
  EXPECT_DOUBLE_EQ(opt.gap_every_s, 2.5);
  EXPECT_DOUBLE_EQ(opt.gap_ms, 50.0);
}

TEST(PretendOptions, RejectsInvalidOrUnknownArguments) {
  EXPECT_THROW((void)parse_options({"--unknown"}), std::runtime_error);
  EXPECT_THROW((void)parse_options({"--glove=1"}), std::runtime_error);
  EXPECT_THROW((void)parse_options({"--port="}), std::runtime_error);
  EXPECT_THROW((void)parse_options({"--rate-hz="}), std::runtime_error);
  EXPECT_THROW((void)parse_options({"--port"}), std::runtime_error);
  EXPECT_THROW((void)parse_options({"--port", "0"}), std::runtime_error);
  EXPECT_THROW((void)parse_options({"--port", "70000"}), std::runtime_error);
  EXPECT_THROW((void)parse_options({"--port", "abc"}), std::runtime_error);
  EXPECT_THROW((void)parse_options({"--rate-hz", "0"}), std::runtime_error);
  EXPECT_THROW((void)parse_options({"--rate-hz", "-10"}), std::runtime_error);
  EXPECT_THROW((void)parse_options({"--rate-hz", "nan"}), std::runtime_error);
  EXPECT_THROW((void)parse_options({"--gap-every-s", "-1"}), std::runtime_error);
  EXPECT_THROW((void)parse_options({"--gap-ms", "-5"}), std::runtime_error);
}

}  // namespace
}  // namespace ondos::pretend
