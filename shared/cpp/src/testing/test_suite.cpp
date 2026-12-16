// TestContext and TestSuite without the bus: the part every run_test links (library ondos::testing). The bus helpers
// (require_broker, play_fixture, observe) are in test_suite_bus.cpp (ondos::testing_bus).
//
// The output is the one of shared/testing/runner.py, line for line, so a test gives the same PASS/FAIL text in C++.
#include "ondos/test_suite.h"

#include <cctype>
#include <cstddef>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <system_error>
#include <utility>

#include "ondos/generated/topics.h"
#include "test_suite_errors.h"

namespace ondos {
namespace {

namespace fs = std::filesystem;
using test_suite_detail::BrokerMissing;
using test_suite_detail::MissingInput;
using test_suite_detail::NeedsHardware;
using test_suite_detail::NotImplemented;

constexpr const char* kUsage = "usage: run_test [-h] [--list] [--input INPUT] [--host HOST] [--port PORT] [test_id]";

std::string read_text(const fs::path& path) {
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    throw std::runtime_error("cannot open " + path.u8string());
  }
  std::ostringstream text;
  text << input.rdbuf();
  return text.str();
}

std::string strip(const std::string& text) {
  std::size_t begin = 0;
  std::size_t end = text.size();
  while (begin < end && std::isspace(static_cast<unsigned char>(text[begin])) != 0) {
    ++begin;
  }
  while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1])) != 0) {
    --end;
  }
  return text.substr(begin, end - begin);
}

std::string lower(std::string text) {
  for (char& c : text) {
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  return text;
}

// Rows of a CSV text as Python's csv.reader with the default (excel) dialect reads them: comma, double quotes,
// a doubled quote inside quotes, line breaks inside quotes; an empty line is an empty row.
std::vector<std::vector<std::string>> csv_rows(const std::string& text) {
  std::vector<std::vector<std::string>> rows;
  std::vector<std::string> row;
  std::string field;
  bool in_quotes = false;
  bool row_has_content = false;  // false for an empty line, which csv.reader gives as []
  auto end_field = [&] {
    row.push_back(std::move(field));
    field.clear();
  };
  auto end_row = [&] {
    if (row_has_content) {
      end_field();
    }
    rows.push_back(std::move(row));
    row.clear();
    row_has_content = false;
  };
  for (std::size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    if (in_quotes) {
      if (c == '"' && i + 1 < text.size() && text[i + 1] == '"') {
        field += '"';
        ++i;
      } else if (c == '"') {
        in_quotes = false;
      } else {
        field += c;
      }
      continue;
    }
    if (c == '"' && field.empty()) {
      in_quotes = true;
      row_has_content = true;
    } else if (c == ',') {
      row_has_content = true;
      end_field();
    } else if (c == '\r' || c == '\n') {
      if (c == '\r' && i + 1 < text.size() && text[i + 1] == '\n') {
        ++i;
      }
      end_row();
    } else {
      field += c;
      row_has_content = true;
    }
  }
  if (in_quotes) {
    throw std::runtime_error("unexpected end of data inside quotes");
  }
  if (row_has_content || !row.empty()) {
    end_row();
  }
  return rows;
}

// "--name value" or "--name=value"; advances i past the value.
bool read_option(const std::string& name, int argc, char** argv, int& i, std::string& value) {
  const std::string arg = argv[i];
  if (arg == name) {
    if (i + 1 >= argc) {
      throw std::invalid_argument("argument " + name + ": expected one argument");
    }
    value = argv[++i];
    return true;
  }
  if (arg.rfind(name + "=", 0) == 0) {
    value = arg.substr(name.size() + 1);
    return true;
  }
  return false;
}

std::string padded(const std::string& text, std::size_t width) {
  return text.size() >= width ? text : text + std::string(width - text.size(), ' ');
}

}  // namespace

// ------------------------------------------------------------------------------------------------------ TestContext

TestContext::TestContext(std::string test_id, std::filesystem::path fixture_dir, std::string host, int port)
    : test_id_(std::move(test_id)), fixture_dir_(std::move(fixture_dir)), host_(std::move(host)), port_(port) {}

bool TestContext::check(const std::string& name, bool ok, const std::string& detail) {
  checks_.push_back(Check{name, ok, detail});
  std::cout << "  " << (ok ? "PASS" : "FAIL") << "  " << name;
  if (!detail.empty()) {
    std::cout << "  (" << detail << ")";
  }
  std::cout << std::endl;
  return ok;
}

void TestContext::not_implemented() { throw NotImplemented{}; }

void TestContext::needs_hardware(const std::string& reason) { throw NeedsHardware{reason}; }

void TestContext::checklist(const std::vector<std::string>& items) {
  for (const auto& item : items) {
    std::cout << "  [manual] " << item << "  ok? [y/n] " << std::flush;
    std::string answer;
    if (!std::getline(std::cin, answer)) {
      answer.clear();  // no operator (stdin closed): the item is not confirmed
    }
    check(item, lower(strip(answer)) == "y", "operator");
  }
}

std::filesystem::path TestContext::path(const std::string& name) const {
  const auto file = fixture_dir_ / fs::u8path(name);
  std::error_code error;
  if (!fs::exists(file, error)) {
    throw MissingInput(test_id_ + ": input file " + file.u8string() + " not found");
  }
  return file;
}

Json TestContext::load_json(const std::string& name) const {
  const auto file = path(name);
  try {
    return Json::parse(read_text(file));
  } catch (const Json::parse_error& e) {
    throw std::runtime_error(file.u8string() + ": not JSON: " + e.what());
  }
}

std::vector<Json> TestContext::load_jsonl(const std::string& name) const {
  const auto file = path(name);
  std::vector<Json> lines;
  std::istringstream text(read_text(file));
  std::string line;
  int line_number = 0;
  while (std::getline(text, line)) {
    ++line_number;
    if (strip(line).empty()) {
      continue;
    }
    try {
      lines.push_back(Json::parse(line));
    } catch (const Json::parse_error& e) {
      throw std::runtime_error(file.u8string() + ":" + std::to_string(line_number) + ": not JSON: " + e.what());
    }
  }
  return lines;
}

std::vector<std::map<std::string, std::string>> TestContext::load_csv(const std::string& name) const {
  const auto file = path(name);
  std::vector<std::vector<std::string>> rows;
  try {
    rows = csv_rows(read_text(file));
  } catch (const std::runtime_error& e) {
    throw std::runtime_error(file.u8string() + ": " + e.what());
  }
  std::vector<std::map<std::string, std::string>> records;
  if (rows.empty()) {
    return records;
  }
  const auto& header = rows.front();
  for (std::size_t r = 1; r < rows.size(); ++r) {
    const auto& row = rows[r];
    if (row.empty()) {
      continue;  // csv.DictReader skips empty lines
    }
    if (row.size() > header.size()) {
      throw std::runtime_error(file.u8string() + ": row " + std::to_string(r + 1) + " has " +
                               std::to_string(row.size()) + " fields, the header " + std::to_string(header.size()));
    }
    std::map<std::string, std::string> record;
    for (std::size_t c = 0; c < header.size(); ++c) {
      record[header[c]] = c < row.size() ? row[c] : std::string();  // DictReader gives None for a missing field
    }
    records.push_back(std::move(record));
  }
  return records;
}

const std::string& TestContext::test_id() const { return test_id_; }

const std::filesystem::path& TestContext::fixture_dir() const { return fixture_dir_; }

bool TestContext::all_passed() const {
  if (checks_.empty()) {
    return false;
  }
  for (const auto& c : checks_) {
    if (!c.ok) {
      return false;
    }
  }
  return true;
}

int TestContext::check_count() const { return static_cast<int>(checks_.size()); }

int TestContext::failed_count() const {
  int failed = 0;
  for (const auto& c : checks_) {
    failed += c.ok ? 0 : 1;
  }
  return failed;
}

// -------------------------------------------------------------------------------------------------------- TestSuite

TestSuite::TestSuite(std::filesystem::path module_dir) : module_dir_(std::move(module_dir)) {}

void TestSuite::add(std::string test_id, std::string title, std::string requirement, TestFunction test) {
  if (tests_.count(test_id) != 0) {
    throw std::invalid_argument("test " + test_id + " is added twice");
  }
  order_.push_back(test_id);
  tests_.emplace(std::move(test_id), Test{std::move(title), std::move(requirement), std::move(test)});
}

int TestSuite::run(const std::string& test_id, const std::optional<std::filesystem::path>& input_dir,
                   const std::string& host, int port) {
  const auto found = tests_.find(test_id);
  if (found == tests_.end()) {
    std::cout << "unknown test " << test_id << "; known: ";
    for (std::size_t i = 0; i < order_.size(); ++i) {
      std::cout << (i == 0 ? "" : ", ") << order_[i];
    }
    std::cout << std::endl;
    return kExitNotImplemented;
  }
  const Test& test = found->second;
  const fs::path folder = input_dir ? *input_dir : module_dir_ / "fixtures" / fs::u8path(test_id);
  const fs::path fixture_dir = fs::weakly_canonical(fs::absolute(folder));
  std::cout << test_id << " " << test.title << " (" << test.requirement << ")  inputs: " << fixture_dir.u8string()
            << std::endl;

  TestContext context(test_id, fixture_dir, host, port);
  try {
    test.function(context);
  } catch (const NotImplemented&) {
    std::cout << test_id << ": NOT IMPLEMENTED" << std::endl;
    return kExitNotImplemented;
  } catch (const NeedsHardware& skipped) {
    std::cout << "  SKIP  needs hardware: " << skipped.reason << std::endl;
    std::cout << test_id << ": NEEDS HARDWARE" << std::endl;
    return kExitNeedsHardware;
  } catch (const BrokerMissing& e) {
    std::cerr << e.what() << std::endl;
    return kExitFail;
  } catch (const MissingInput& e) {
    std::cout << "  FAIL  " << e.what() << std::endl;
    std::cout << test_id << ": FAIL" << std::endl;
    return kExitFail;
  } catch (const std::exception& e) {
    // runner.py turns an AssertionError into a failed check and keeps the counts; C++ does so for any error.
    context.check("assertion", false, e.what());
  }

  const bool ok = context.all_passed();
  if (context.check_count() == 0) {
    std::cout << "  FAIL  the test made no checks" << std::endl;
  }
  const int failed = context.failed_count();
  std::cout << test_id << ": " << (ok ? "PASS" : "FAIL") << "  (" << context.check_count() - failed << "/"
            << context.check_count() << " checks)" << std::endl;
  return ok ? kExitPass : kExitFail;
}

int TestSuite::main(int argc, char** argv) {
  bool list = false;
  std::optional<std::string> test_id;
  std::optional<fs::path> input_dir;
  std::string host(constants::kBrokerHost);
  int port = constants::kBrokerTcpPort;
  try {
    for (int i = 1; i < argc; ++i) {
      const std::string arg = argv[i];
      std::string value;
      if (arg == "-h" || arg == "--help") {
        std::cout << kUsage << "\n\nRun one module test and print PASS or FAIL.\n\n"
                  << "positional arguments:\n  test_id          e.g. A-T3\n\n"
                  << "options:\n  -h, --help       show this help message and exit\n"
                  << "  --list           list the tests of this module\n"
                  << "  --input INPUT    use this folder instead of fixtures/<TEST-ID>/\n"
                  << "  --host HOST\n  --port PORT" << std::endl;
        return kExitPass;
      }
      if (arg == "--list") {
        list = true;
      } else if (read_option("--input", argc, argv, i, value)) {
        input_dir = fs::u8path(value);
      } else if (read_option("--host", argc, argv, i, value)) {
        host = value;
      } else if (read_option("--port", argc, argv, i, value)) {
        std::size_t used = 0;
        try {
          port = std::stoi(value, &used);
        } catch (const std::exception&) {
          used = 0;
        }
        if (used == 0 || used != value.size()) {
          throw std::invalid_argument("argument --port: invalid int value: '" + value + "'");
        }
      } else if (arg.size() > 1 && arg[0] == '-') {
        throw std::invalid_argument("unrecognized arguments: " + arg);
      } else if (!test_id) {
        test_id = arg;
      } else {
        throw std::invalid_argument("unrecognized arguments: " + arg);
      }
    }
  } catch (const std::invalid_argument& e) {
    std::cerr << kUsage << "\nrun_test: error: " << e.what() << std::endl;
    return kExitNotImplemented;
  }

  if (list || !test_id) {
    for (const auto& id : order_) {
      const Test& test = tests_.at(id);
      std::cout << padded(id, 6) << " " << padded(test.requirement, 6) << " " << test.title << "\n";
    }
    std::cout << std::flush;
    return list ? kExitPass : kExitNotImplemented;
  }
  return run(*test_id, input_dir, host, port);
}

}  // namespace ondos
