// The C requirement tests of `run_test <TEST-ID>` (vision/cpp/run_test.cpp), one function each, as in
// vision/run_test.py. The other C tests are still in run_test.py until they are ported (#305, #307 and the tests of
// Talha's parts).
#pragma once

#include "ondos/test_suite.h"

namespace ondos::vision::requirement_tests {

// C-T1 Position accuracy (C-R1): the ball is found within 3 mm of 9 known positions at 20 Hz or more, with the plate
// flat and on a wedge. It plays its clips in real time, so the program links the real event loop and clock.
void c_t1(TestContext& t);

// C-T2 Delay (C-R2): every frame_age_ms of vision/ball in a recorded game is below the limit.
void c_t2(TestContext& t);

// C-T3 Maze scan (C-R3): of every test maze at least min_correct_scans of scans_per_maze scans fully correct; invalid
// and unstable scans not published; with the ball on the exit marker exit_hidden and nothing published. Every clip is
// played through VisionNode on the loop of the program (the real one in run_test).
void c_t3(TestContext& t);

// C-T4 Exit detection (C-R4): is_on_exit of EventDetector with the ball on the exit marker, 5 mm outside it, rolled
// onto it and off again, and predicted or lost on it. The clips of params.json are played only by vision/run_test.py
// until Vision runs as C++.
void c_t4(TestContext& t);

// C-T6 Wall hits (C-R6): the wall hits EventDetector finds in recorded games, matched with the labelled ones. The
// clips of params.json are played only by vision/run_test.py until Vision runs as C++.
void c_t6(TestContext& t);

// C-T7 Route (C-R7): PathPlanner gives the expected distance map and routes of every maze file in the list, and
// no_path for a maze without a path from its start cell.
void c_t7(TestContext& t);

}  // namespace ondos::vision::requirement_tests
