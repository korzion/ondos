// The input files of the synthetic B-T1 … B-T4 cases of the comparison test (#295), made as the helpers of the Python
// unit tests make them: make_logs (test_bt1_analysis.py), b_t2_directory and disconnect_log (test_bt2_bt3.py) and
// good_capture (test_bt4.py). A case names the helper's arguments (its "spec" in the golden data); the golden data
// also has a hash of each file the Python helper wrote, so the test knows both sides read the same bytes.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <string_view>

#include "ondos/json.h"

namespace ondos::glove_controller::requirement_tests::scenarios {

// File name -> contents, for one case of test_id with this spec.
std::map<std::string, std::string> input_files(const std::string& test_id, const Json& spec);

// 64-bit FNV-1a of the bytes, as 16 lower-case hex digits.
std::string fnv1a64(std::string_view bytes);

}  // namespace ondos::glove_controller::requirement_tests::scenarios
