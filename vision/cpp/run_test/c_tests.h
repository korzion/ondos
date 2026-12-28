// The C requirement tests of `run_test <TEST-ID>` (vision/cpp/run_test.cpp), one function each, as in
// vision/run_test.py.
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
// onto it and off again, and predicted or lost on it; the same with a selected target cell. The clips of params.json
// play through VisionNode.
void c_t4(TestContext& t);

// C-T5 Lost ball (C-R5): clips of the ball covered by a hand, played through VisionNode: is_visible false within the
// limit, and tracking back within a few frames after the hand is gone.
void c_t5(TestContext& t);

// C-T6 Wall hits (C-R6): the wall hits EventDetector finds in recorded games, and those
// VisionNode publishes for camera clips, matched with the labelled ones.
void c_t6(TestContext& t);

// C-T7 Route (C-R7): PathPlanner gives the expected distance map and routes of every maze file in the list, and
// no_path for a maze without a path from its start cell.
void c_t7(TestContext& t);

// C-T8 Maze change (C-R8): clips of a hand that changes the maze play through the whole of Vision in real time, the
// edit detection in its own thread as in the program: hand_present, rescanning, then a new maze_id and route.
void c_t8(TestContext& t);
// C-T8 with EditMonitor in the loop instead of its own thread, as c_t9_with.
void c_t8_with(TestContext& t, bool is_edit_monitor_threaded);

// C-T9 False pauses (C-R9): each clip (a synthetic one, or recorded ones) plays through the whole of Vision in real
// time, the edit detection in its own thread as in the program; no vision/edit_state may be hand_present.
void c_t9(TestContext& t);
// C-T9 with EditMonitor in the loop instead of its own thread (VisionNodeOptions): for the tests on the fakes, whose
// virtual clock threads do not follow.
void c_t9_with(TestContext& t, bool is_edit_monitor_threaded);

}  // namespace ondos::vision::requirement_tests
