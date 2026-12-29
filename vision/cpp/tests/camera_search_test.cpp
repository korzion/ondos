// CameraSearch (#444): which camera is opened, and when.
#include "ondos/vision/camera_search.h"

#include <gtest/gtest.h>

#include <optional>
#include <vector>

namespace ondos::vision {
namespace {

constexpr double kShortS = 0.01;

// The camera to open at now_s; the opening ends at once.
std::optional<int> opened_at(CameraSearch& search, double now_s, bool is_open = true) {
  const std::optional<int> camera = search.camera_to_open(now_s);
  if (camera) {
    search.opening_ended(is_open, now_s);
  }
  return camera;
}

// A search whose first camera worked and was then lost; that camera is opened again at 0 s.
CameraSearch searching_from(int camera_index) {
  CameraSearch search(camera_index);
  opened_at(search, -10.0);
  search.frame_used();
  EXPECT_EQ(opened_at(search, 0.0), camera_index);
  EXPECT_TRUE(search.is_searching());
  return search;
}

TEST(CameraSearch, AtTheStartOnlyTheConfiguredCameraIsTried) {
  CameraSearch search(2);
  for (int attempt = 0; attempt < 6; ++attempt) {
    EXPECT_EQ(opened_at(search, attempt * kCameraRetryPeriodS, false), 2);
    EXPECT_FALSE(search.is_searching());
  }
}

TEST(CameraSearch, ACameraThatCannotBeOpenedIsTriedAgainAfterTheRetryPeriod) {
  CameraSearch search(0);
  ASSERT_TRUE(opened_at(search, 0.0, false));
  EXPECT_FALSE(opened_at(search, kCameraRetryPeriodS - kShortS));
  EXPECT_TRUE(opened_at(search, kCameraRetryPeriodS));
}

TEST(CameraSearch, NothingIsOpenedDuringAnOpeningAndItsEndCounts) {
  CameraSearch search(0);
  ASSERT_TRUE(search.camera_to_open(0.0));
  EXPECT_FALSE(search.camera_to_open(100.0));
  search.opening_ended(true, 100.0);
  EXPECT_FALSE(search.camera_to_open(100.0 + kFirstFrameTimeoutS - kShortS));
  EXPECT_TRUE(search.camera_to_open(100.0 + kFirstFrameTimeoutS));
}

TEST(CameraSearch, ALostCameraIsOpenedAtOnceAndThenTheOthersInTurn) {
  CameraSearch search = searching_from(2);
  std::vector<int> cameras;
  for (int attempt = 1; attempt <= 5; ++attempt) {
    cameras.push_back(opened_at(search, attempt * kFirstFrameTimeoutS).value_or(-1));
  }
  EXPECT_EQ(cameras, (std::vector<int>{0, 1, 3, 2, 0}));
}

TEST(CameraSearch, AConfiguredIndexPastTheSearchedOnesIsTriedToo) {
  CameraSearch search = searching_from(7);
  std::vector<int> cameras;
  for (int attempt = 1; attempt <= 5; ++attempt) {
    cameras.push_back(opened_at(search, attempt * kFirstFrameTimeoutS).value_or(-1));
  }
  EXPECT_EQ(cameras, (std::vector<int>{0, 1, 2, 3, 7}));
}

TEST(CameraSearch, ACandidateHasTheMarkerTimeoutFromItsFirstFrame) {
  CameraSearch search = searching_from(0);
  const double first_frame_s = 4.0;
  EXPECT_FALSE(search.candidate_frame(false, first_frame_s));
  EXPECT_FALSE(search.candidate_frame(false, first_frame_s + 1.0));  // a later frame does not start the time again
  EXPECT_FALSE(opened_at(search, first_frame_s + kMarkerSearchTimeoutS - kShortS));
  EXPECT_EQ(opened_at(search, first_frame_s + kMarkerSearchTimeoutS), 1);
  // The next candidate has its own time.
  EXPECT_FALSE(search.candidate_frame(false, 10.0));
  EXPECT_FALSE(opened_at(search, 10.0 + kMarkerSearchTimeoutS - kShortS));
}

TEST(CameraSearch, TheCameraWithTheMarkersEndsTheSearchAndIsTheFirstOfTheNextOne) {
  CameraSearch search = searching_from(0);
  ASSERT_EQ(opened_at(search, 5.0), 1);
  EXPECT_FALSE(search.candidate_frame(false, 5.5));
  EXPECT_TRUE(search.candidate_frame(true, 6.0));
  EXPECT_FALSE(search.is_searching());
  search.frame_used();
  EXPECT_EQ(opened_at(search, 20.0), 1);  // lost again
  EXPECT_TRUE(search.is_searching());
  EXPECT_EQ(opened_at(search, 25.0), 0);
}

}  // namespace
}  // namespace ondos::vision
