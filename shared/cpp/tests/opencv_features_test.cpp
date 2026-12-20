// The OpenCV of vcpkg.json (opencv4 without its default features) has what Vision uses (PORTING.md section 6):
// ArUco markers (objdetect), homography and pose (calib3d), JPEG for vision/image (imgcodecs) and MJPG clip files
// (videoio, without FFmpeg). A missing feature fails here, on Windows and Linux, before a Vision part needs it.
// Camera capture (v4l on Linux, Media Foundation and DirectShow on Windows) needs a camera and is not checked here.
#include <gtest/gtest.h>

#include <filesystem>
#include <opencv2/calib3d.hpp>
#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/objdetect/aruco_detector.hpp>
#include <opencv2/videoio.hpp>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

constexpr int kMarkerId = 3;
constexpr int kMarkerSizePx = 120;
constexpr int kQuietZonePx = 40;
constexpr int kFrameCount = 3;
constexpr double kFpsHz = 30.0;
constexpr int kJpegQuality = 80;

cv::Mat marker_image() {
  const auto dictionary = cv::aruco::getPredefinedDictionary(cv::aruco::DICT_4X4_50);
  cv::Mat marker;
  cv::aruco::generateImageMarker(dictionary, kMarkerId, kMarkerSizePx, marker);
  cv::Mat paper(kMarkerSizePx + 2 * kQuietZonePx, kMarkerSizePx + 2 * kQuietZonePx, CV_8UC1, cv::Scalar(255));
  marker.copyTo(paper(cv::Rect(kQuietZonePx, kQuietZonePx, kMarkerSizePx, kMarkerSizePx)));
  return paper;
}

TEST(OpenCvFeatures, ArucoMarkerIsFoundWithSubpixelCorners) {
  cv::aruco::DetectorParameters parameters;
  parameters.cornerRefinementMethod = cv::aruco::CORNER_REFINE_SUBPIX;
  const cv::aruco::ArucoDetector detector(cv::aruco::getPredefinedDictionary(cv::aruco::DICT_4X4_50), parameters);
  std::vector<std::vector<cv::Point2f>> corners;
  std::vector<int> ids;
  detector.detectMarkers(marker_image(), corners, ids);
  ASSERT_EQ(ids, std::vector<int>{kMarkerId});
  EXPECT_NEAR(corners[0][0].x, kQuietZonePx, 1.0);
  EXPECT_NEAR(corners[0][0].y, kQuietZonePx, 1.0);
}

TEST(OpenCvFeatures, HomographyAndPlanarPose) {
  const std::vector<cv::Point2f> board{{-10, -10}, {10, -10}, {10, 10}, {-10, 10}};
  const std::vector<cv::Point2f> image{{100, 300}, {300, 300}, {300, 100}, {100, 100}};
  const cv::Mat homography = cv::findHomography(image, board);
  ASSERT_FALSE(homography.empty());
  std::vector<cv::Point2f> mapped;
  cv::perspectiveTransform(std::vector<cv::Point2f>{{200, 200}}, mapped, homography);
  EXPECT_NEAR(mapped[0].x, 0.0, 1e-6);
  EXPECT_NEAR(mapped[0].y, 0.0, 1e-6);

  const std::vector<cv::Point3f> board_3d{{-10, -10, 0}, {10, -10, 0}, {10, 10, 0}, {-10, 10, 0}};
  const cv::Matx33d camera(500, 0, 200, 0, 500, 200, 0, 0, 1);
  cv::Mat rotation;
  cv::Mat translation;
  ASSERT_TRUE(cv::solvePnP(board_3d, image, camera, cv::noArray(), rotation, translation, false,
                           cv::SOLVEPNP_IPPE));
  cv::Mat rotation_matrix;
  cv::Rodrigues(rotation, rotation_matrix);
  EXPECT_GT(translation.at<double>(2), 0.0);  // the board is in front of the camera
}

TEST(OpenCvFeatures, JpegAndPngRoundTrip) {
  const cv::Mat image = marker_image();
  for (const std::string extension : {".jpg", ".png"}) {
    std::vector<uchar> bytes;
    ASSERT_TRUE(cv::imencode(extension, image, bytes, {cv::IMWRITE_JPEG_QUALITY, kJpegQuality})) << extension;
    const cv::Mat decoded = cv::imdecode(bytes, cv::IMREAD_GRAYSCALE);
    ASSERT_EQ(decoded.size(), image.size()) << extension;
  }
}

TEST(OpenCvFeatures, MjpgClipIsWrittenAndReadBack) {
  const fs::path file = fs::temp_directory_path() / "ondos-opencv-features-test.avi";
  fs::remove(file);
  const cv::Mat frame = marker_image();
  {
    cv::VideoWriter writer(file.string(), cv::VideoWriter::fourcc('M', 'J', 'P', 'G'), kFpsHz, frame.size(), false);
    ASSERT_TRUE(writer.isOpened());
    for (int i = 0; i < kFrameCount; ++i) {
      writer.write(frame);
    }
  }
  cv::VideoCapture capture(file.string());
  ASSERT_TRUE(capture.isOpened());
  int frames_read = 0;
  cv::Mat read;
  while (capture.read(read)) {
    EXPECT_EQ(read.size(), frame.size());
    ++frames_read;
  }
  capture.release();
  fs::remove(file);
  EXPECT_EQ(frames_read, kFrameCount);
}

}  // namespace
