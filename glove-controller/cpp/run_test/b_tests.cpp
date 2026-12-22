#include <algorithm>
#include <cstddef>
#include <fstream>
#include <iterator>
#include <stdexcept>

#include "b_tests.h"

namespace ondos::glove_controller::requirement_tests {

void add_b_tests(TestSuite& suite) {
  suite.add("B-T1", "Rate and delay", "B-R1", b_t1);
  suite.add("B-T2", "Vibration patterns", "B-R2", b_t2);
  suite.add("B-T3", "Disconnect", "B-R4", b_t3);
  suite.add("B-T4", "Calibration and signs", "B-R3", b_t4);
}

std::string read_text(const std::filesystem::path& file) {
  std::ifstream input(file, std::ios::binary);
  if (!input) {
    throw std::runtime_error("cannot read " + file.u8string());
  }
  return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

std::string join(const std::vector<std::string>& texts) {
  std::string joined;
  for (std::size_t i = 0; i < texts.size(); ++i) {
    joined += (i == 0 ? "" : ", ") + texts[i];
  }
  return joined;
}

std::string join_sorted_unique(std::vector<std::string> texts) {
  std::sort(texts.begin(), texts.end());
  texts.erase(std::unique(texts.begin(), texts.end()), texts.end());
  return join(texts);
}

}  // namespace ondos::glove_controller::requirement_tests
