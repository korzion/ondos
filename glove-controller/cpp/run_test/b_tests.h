// The B requirement tests of `run_test <TEST-ID>` (glove-controller/cpp/run_test.cpp), one function each, as in
// glove-controller/run_test.py (#295). Inputs in glove-controller/fixtures/<TEST-ID>/; how they are made: the README
// next to them.
#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "ondos/test_suite.h"

namespace ondos::glove_controller::requirement_tests {

// B-T1 Rate and delay (B-R1): glove.log and receiver.log of a 60 s capture.
void b_t1(TestContext& t);
// B-T2 Vibration patterns (B-R2): haptic_cases.csv and the capture.log of the cases.
void b_t2(TestContext& t);
// B-T3 Disconnect (B-R4): the capture.log of a gameinfo off.
void b_t3(TestContext& t);
// B-T4 Calibration and signs (B-R3): the capture.log of the calibration phases.
void b_t4(TestContext& t);

// Adds the four tests to a suite, with the titles and requirements of run_test.py.
void add_b_tests(TestSuite& suite);

// The bytes of an input file, as the tests read it (Python reads it as UTF-8 with errors="replace"; the analyses only
// look at ASCII, so the bytes are kept).
std::string read_text(const std::filesystem::path& file);
// Python's ", ".join(texts).
std::string join(const std::vector<std::string>& texts);
// Python's ", ".join(sorted(set(texts))): each error once, in byte order (the code-point order of UTF-8).
std::string join_sorted_unique(std::vector<std::string> texts);

}  // namespace ondos::glove_controller::requirement_tests
