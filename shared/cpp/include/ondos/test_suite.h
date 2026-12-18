// Common base of every module's run_test (design document section 3, CONTRIBUTING rule 7). Body: Mert (#259).
//
//   int main(int argc, char** argv) {
//     ondos::TestSuite suite(ONDOS_MODULE_DIR);  // set by CMake for the module's run_test target
//     suite.add("A-T3", "Laptop commands", "A-R3", [](ondos::TestContext& t) {
//       const auto cases = t.load_json("cases.json");  // from fixtures/A-T3/ (or --input DIR)
//       t.check("invalid command rejected", rejected, "got " + result);
//     });
//     return suite.main(argc, argv);
//   }
//
// Command line: run_test --list | run_test <TEST-ID> [--input DIR] [--host H] [--port P]
// Prints PASS or FAIL for every check and a final line "<TEST-ID>: PASS|FAIL", as the Python runners do.
// The test computes the expected result itself and never calls another module.
#pragma once

#include <chrono>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "ondos/json.h"

namespace ondos {

constexpr int kExitPass = 0;
constexpr int kExitFail = 1;
constexpr int kExitNotImplemented = 2;  // also a usage error, as in the Python runners
constexpr int kExitNeedsHardware = 3;   // skipped explicitly, never counted as passed (PORTING.md section 11)

struct ObservedMessage {
  std::string topic;
  Json message;  // null for an empty payload, the raw bytes as a binary value for vision/image
  double t_recv_s = 0.0;
};

class TestContext {
 public:
  TestContext(std::string test_id, std::filesystem::path fixture_dir, std::string host, int port);

  // Prints "  PASS  name" or "  FAIL  name  (detail)"; returns ok.
  bool check(const std::string& name, bool ok, const std::string& detail = {});

  // "<TEST-ID>: NOT IMPLEMENTED", exit code 2.
  [[noreturn]] void not_implemented();
  // "  SKIP  needs hardware: <reason>" and "<TEST-ID>: NEEDS HARDWARE", exit code 3: skipped, never passed.
  [[noreturn]] void needs_hardware(const std::string& reason);

  // Manual checks: the operator answers y/n for each item.
  void checklist(const std::vector<std::string>& items);

  // Inputs from the fixture folder; throw std::runtime_error if the file is missing (the test then FAILs).
  [[nodiscard]] std::filesystem::path path(const std::string& name) const;
  [[nodiscard]] Json load_json(const std::string& name) const;
  [[nodiscard]] std::vector<Json> load_jsonl(const std::string& name) const;
  [[nodiscard]] std::vector<std::map<std::string, std::string>> load_csv(const std::string& name) const;

  // Bus: fails the test with a clear message if no broker answers.
  void require_broker() const;

  // Plays fixtures/<TEST-ID>/<name> in fixture mode (IF-09) and returns when it has finished.
  void play_fixture(const std::string& name);

  // Collects messages on the patterns for the duration; calls start once subscribed. Publishes nothing.
  // The duration counts from the call of start, so a start that blocks (play_fixture) does not lengthen it.
  // The bus helpers are in ondos::testing_bus (ondos_add_run_test(... BUS)), which links the real Bus.
  std::vector<ObservedMessage> observe(const std::vector<std::string>& patterns, std::chrono::milliseconds duration,
                                       const std::function<void()>& start = {});

  [[nodiscard]] const std::string& test_id() const;
  [[nodiscard]] const std::filesystem::path& fixture_dir() const;
  [[nodiscard]] bool all_passed() const;  // false when no check was made
  [[nodiscard]] int check_count() const;
  [[nodiscard]] int failed_count() const;

 private:
  struct Check {
    std::string name;
    bool ok = false;
    std::string detail;
  };

  std::string test_id_;
  std::filesystem::path fixture_dir_;
  std::string host_;
  int port_;
  std::vector<Check> checks_;
};

class TestSuite {
 public:
  using TestFunction = std::function<void(TestContext&)>;

  // module_dir holds fixtures/<TEST-ID>/.
  explicit TestSuite(std::filesystem::path module_dir);

  void add(std::string test_id, std::string title, std::string requirement, TestFunction test);

  // Returns one of the kExit... codes.
  int run(const std::string& test_id, const std::optional<std::filesystem::path>& input_dir,
          const std::string& host, int port);

  int main(int argc, char** argv);

 private:
  struct Test {
    std::string title;
    std::string requirement;
    TestFunction function;
  };

  std::filesystem::path module_dir_;
  std::vector<std::string> order_;
  std::map<std::string, Test> tests_;
};

}  // namespace ondos
