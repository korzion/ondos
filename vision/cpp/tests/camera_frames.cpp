#include "camera_frames.h"

#include <algorithm>
#include <cmath>
#include <opencv2/imgproc.hpp>
#include <opencv2/objdetect/aruco_detector.hpp>
#include <random>

#include "ondos/vision/aruco_dictionary.h"

namespace ondos::vision::tests {
namespace {

const cv::Scalar kTableBgr(90, 90, 90);  // the table around the plate
constexpr int kMarkerImagePx = 120;
constexpr double kQuietZoneFraction = 0.3;  // the white paper around a printed marker, as a share of half its side
constexpr double kPixelCentreOffset = 0.5;  // warpPerspective counts pixel centres
constexpr int kMaxLevel = 255;
constexpr double kHalf = 0.5;
constexpr double kFullTurnRad = 2.0 * CV_PI;
constexpr double kDegToRad = CV_PI / 180.0;

// Pixels of scene() -> board mm (the inverse of to_px).
cv::Matx33d rectified_to_board() {
  const double mm_per_px = 1.0 / kPxPerMm;
  return {mm_per_px, 0.0, kPixelCentreOffset * mm_per_px - kPlateWidthMm * kHalf,
          0.0, -mm_per_px, kPlateHeightMm * kHalf - kPixelCentreOffset * mm_per_px,
          0.0, 0.0, 1.0};
}

// Draw the image into the frame where the matrix puts it.
void paste(cv::Mat& frame, const cv::Mat& image, const cv::Matx33d& image_to_frame) {
  cv::Mat warped;
  cv::warpPerspective(image, warped, image_to_frame, frame.size(), cv::INTER_LINEAR);
  cv::Mat covered;
  cv::warpPerspective(cv::Mat(image.size(), CV_8UC1, cv::Scalar(kMaxLevel)), covered, image_to_frame, frame.size());
  warped.copyTo(frame, covered > 0);
}

// Pixels of a kMarkerImagePx square image -> board mm of a square of this half side at the marker centre; the top
// of the image faces +y.
cv::Matx33d square_to_board(const MarkerConfig& marker, double half_side_mm) {
  const auto source_px = [](double value) { return static_cast<float>(value - kPixelCentreOffset); };
  const std::vector<cv::Point2f> source{{source_px(0), source_px(0)},
                                        {source_px(kMarkerImagePx), source_px(0)},
                                        {source_px(kMarkerImagePx), source_px(kMarkerImagePx)},
                                        {source_px(0), source_px(kMarkerImagePx)}};
  const double x_mm = marker.centre_x_mm;
  const double y_mm = marker.centre_y_mm;
  const auto point = [](double x, double y) { return cv::Point2f(static_cast<float>(x), static_cast<float>(y)); };
  const std::vector<cv::Point2f> board{point(x_mm - half_side_mm, y_mm + half_side_mm),
                                       point(x_mm + half_side_mm, y_mm + half_side_mm),
                                       point(x_mm + half_side_mm, y_mm - half_side_mm),
                                       point(x_mm - half_side_mm, y_mm - half_side_mm)};
  return cv::Matx33d(cv::getPerspectiveTransform(source, board));
}

// A printed marker: its white paper margin, then the marker on it.
void draw_marker(cv::Mat& frame, const cv::aruco::Dictionary& dictionary, double marker_size_mm,
                 const MarkerConfig& marker, const cv::Matx33d& board_to_pixel) {
  cv::Mat grey;
  cv::aruco::generateImageMarker(dictionary, marker.marker_id, kMarkerImagePx, grey);
  cv::Mat marker_image;
  cv::cvtColor(grey, marker_image, cv::COLOR_GRAY2BGR);
  const cv::Mat paper(marker_image.size(), marker_image.type(), cv::Scalar::all(kMaxLevel));
  const double half_mm = marker_size_mm * kHalf;
  paste(frame, paper, board_to_pixel * square_to_board(marker, half_mm * (1.0 + kQuietZoneFraction)));
  paste(frame, marker_image, board_to_pixel * square_to_board(marker, half_mm));
}

PolygonMm box_mm(double left_mm, double right_mm, double bottom_mm, double top_mm) {
  return {{left_mm, bottom_mm}, {right_mm, bottom_mm}, {right_mm, top_mm}, {left_mm, top_mm}};
}

}  // namespace

cv::Mat camera_frame(const MazeGrid& maze, cv::Size frame_size_px, const std::string& marker_dictionary,
                     double marker_size_mm, const std::vector<MarkerConfig>& markers, const CameraPose& pose,
                     const Lighting& lighting, std::optional<BoardPoint> ball_mm) {
  const cv::Matx33d board_to_pixel = board_to_pixel_matrix(frame_size_px, pose);
  cv::Mat frame(frame_size_px, CV_8UC3, kTableBgr);
  SceneOptions plate_options;
  plate_options.ball_mm = ball_mm;
  paste(frame, scene(maze, plate_options), board_to_pixel * rectified_to_board());
  const cv::aruco::Dictionary dictionary = aruco_dictionary(marker_dictionary);
  for (const auto& marker : markers) {
    draw_marker(frame, dictionary, marker_size_mm, marker, board_to_pixel);
  }
  return apply_lighting(frame, lighting);
}

cv::Matx33d board_to_pixel_matrix(cv::Size frame_size_px, const CameraPose& pose) {
  const double turn_rad = pose.rotation_deg * kDegToRad;
  const double scale = pose.px_per_mm;
  const double centre_x_px = frame_size_px.width * kHalf + pose.shift_x_px;
  const double centre_y_px = frame_size_px.height * kHalf + pose.shift_y_px;
  const cv::Matx33d similarity(scale * std::cos(turn_rad), scale * std::sin(turn_rad), centre_x_px,
                               scale * std::sin(turn_rad), -scale * std::cos(turn_rad), centre_y_px,
                               0.0, 0.0, 1.0);
  const cv::Matx33d perspective(1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, pose.perspective_per_mm, 1.0);
  return similarity * perspective;
}

cv::Mat apply_lighting(const cv::Mat& frame, const Lighting& lighting) {
  const cv::Mat source_frame = frame.isContinuous() ? frame : frame.clone();
  cv::Mat lit(frame.size(), frame.type());
  std::mt19937 generator(lighting.seed);
  std::normal_distribution<double> noise(0.0, lighting.noise_sigma > 0 ? lighting.noise_sigma : 1.0);
  const int values = frame.rows * frame.cols * frame.channels();
  const uchar* source = source_frame.ptr<uchar>();
  uchar* target = lit.ptr<uchar>();
  for (int i = 0; i < values; ++i) {
    double level = source[i] * lighting.gain + lighting.offset;
    if (lighting.noise_sigma > 0) {
      level += noise(generator);
    }
    // Clipped, then truncated, as numpy's np.clip(...).astype(np.uint8).
    target[i] = static_cast<uchar>(std::clamp(level, 0.0, static_cast<double>(kMaxLevel)));
  }
  if (lighting.blur_sigma_px > 0) {
    cv::GaussianBlur(lit, lit, cv::Size(0, 0), lighting.blur_sigma_px);
  }
  return lit;
}

PolygonMm outline_mm(BoardPoint centre_mm, double half_x_mm, double half_y_mm) {
  PolygonMm points;
  const double step_rad = kFullTurnRad / kOutlinePoints;  // np.linspace(0, 2 pi, n, endpoint=False)
  for (int i = 0; i < kOutlinePoints; ++i) {
    const double angle_rad = i * step_rad;
    points.push_back(
        {centre_mm.x_mm + half_x_mm * std::cos(angle_rad), centre_mm.y_mm + half_y_mm * std::sin(angle_rad)});
  }
  return points;
}

std::vector<PolygonMm> hand_polygons_mm(BoardPoint centre_mm) {
  const double x_mm = centre_mm.x_mm;
  const double y_mm = centre_mm.y_mm;
  const double finger_right_mm = x_mm - kHandFingerRootFraction * kHandPalmHalfLengthMm;
  const double finger_step_mm = 2 * kHandPalmHalfWidthMm / kHandFingerCount;
  std::vector<PolygonMm> polygons{outline_mm(centre_mm, kHandPalmHalfLengthMm, kHandPalmHalfWidthMm)};
  for (int finger = 0; finger < kHandFingerCount; ++finger) {
    const double finger_centre_y_mm = y_mm - kHandPalmHalfWidthMm + (finger + kHalf) * finger_step_mm;
    polygons.push_back(box_mm(finger_right_mm - kHandFingerLengthMm, finger_right_mm,
                              finger_centre_y_mm - kHandFingerWidthMm * kHalf,
                              finger_centre_y_mm + kHandFingerWidthMm * kHalf));
  }
  polygons.push_back(box_mm(x_mm, x_mm + kHandArmLengthMm, y_mm - kHandArmHalfWidthMm, y_mm + kHandArmHalfWidthMm));
  return polygons;
}

cv::Mat polygon_mask(const std::vector<PolygonMm>& polygons_mm, cv::Size frame_size_px, const CameraPose& pose) {
  const cv::Matx33d board_to_pixel = board_to_pixel_matrix(frame_size_px, pose);
  cv::Mat mask = cv::Mat::zeros(frame_size_px, CV_8UC1);
  for (const auto& polygon_mm : polygons_mm) {
    std::vector<cv::Point2d> board;
    for (const auto& point : polygon_mm) {
      board.emplace_back(point.x_mm, point.y_mm);
    }
    std::vector<cv::Point2d> pixels;
    cv::perspectiveTransform(board, pixels, board_to_pixel);
    std::vector<cv::Point> rounded;
    for (const auto& pixel : pixels) {
      rounded.emplace_back(round_half_even(pixel.x), round_half_even(pixel.y));  // np.round
    }
    cv::fillPoly(mask, std::vector<std::vector<cv::Point>>{rounded}, cv::Scalar(1));
  }
  return mask;
}

}  // namespace ondos::vision::tests
