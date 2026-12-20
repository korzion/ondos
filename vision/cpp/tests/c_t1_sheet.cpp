#include "c_t1_sheet.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/objdetect/aruco_detector.hpp>
#include <stdexcept>
#include <utility>

#include "ondos/json.h"
#include "ondos/vision/aruco_dictionary.h"

namespace ondos::vision::tests {
namespace {

constexpr double kMetresPerInch = 0.0254;
constexpr float kPixelCentreOffset = 0.5F;  // warpPerspective counts pixel centres: an edge at c lies at index c - 0.5
constexpr unsigned char kWhite = 255;
constexpr unsigned char kBlack = 0;
constexpr unsigned char kRingGrey = 160;
constexpr double kLineWidthMm = 0.3;
constexpr double kTextStrokeMm = 0.2;
constexpr double kLabelHeightMm = 2.5;  // height of a capital letter
constexpr double kTitleHeightMm = 3.0;
constexpr double kLabelGapMm = 2.0;  // between the end of a crosshair arm and its label
constexpr double kScaleLineLengthMm = 100.0;
constexpr double kScaleLineYMm = -120.0;
constexpr double kScaleTickMm = 3.0;
constexpr double kScaleLabelGapMm = 1.5;  // below the ticks; the label stays under the line, so it keeps its length
constexpr double kTitleYMm = 120.0;
constexpr const char* kTitle = "Ondos C-T1 sheet - print on A4 at 100 % (actual size)";
constexpr int kFont = cv::FONT_HERSHEY_SIMPLEX;
constexpr std::size_t kPngSignatureBytes = 8;
constexpr std::size_t kPngIhdrChunkBytes = 25;  // length, type, 13 bytes of data, CRC
constexpr unsigned char kPngPhysUnitMetre = 1;
constexpr std::array<const char*, 8> kTopLevelFields{"page_width_mm",    "page_height_mm",   "marker_dictionary",
                                                     "marker_size_mm",   "markers",          "crosshair_arm_mm",
                                                     "ring_diameter_mm", "positions"};
constexpr std::array<const char*, 3> kMarkerFields{"id", "centre_x_mm", "centre_y_mm"};
constexpr std::array<const char*, 3> kPositionFields{"name", "x_mm", "y_mm"};

// Python's round(): halves to the even neighbour.
int round_half_even(double value) { return static_cast<int>(std::nearbyint(value)); }

int width_px(double width_mm, double px_per_mm) { return std::max(1, round_half_even(width_mm * px_per_mm)); }

template <std::size_t N>
void check_entries(const std::string& path, const char* list_name, const Json& entries,
                   const std::array<const char*, N>& fields) {
  for (const auto& entry : entries) {
    for (const char* field : fields) {
      if (!entry.contains(field)) {
        throw std::invalid_argument(path + ": an entry of '" + list_name + "' is missing field '" + field + "'");
      }
    }
  }
}

// Black text centred on centre_column whose capital letters start at top_row.
void put_text(cv::Mat& canvas, const std::string& text, double centre_column, double top_row, double cap_height_mm,
              double px_per_mm) {
  int baseline = 0;
  const int unit_cap_height_px = cv::getTextSize("H", kFont, 1.0, 1, &baseline).height;
  const double scale = cap_height_mm * px_per_mm / unit_cap_height_px;
  const int stroke_px = width_px(kTextStrokeMm, px_per_mm);
  const int text_width_px = cv::getTextSize(text, kFont, scale, stroke_px, &baseline).width;
  const cv::Point origin(round_half_even(centre_column - text_width_px / 2.0),
                         round_half_even(top_row + cap_height_mm * px_per_mm));
  cv::putText(canvas, text, origin, kFont, scale, cv::Scalar(kBlack), stroke_px, cv::LINE_AA);
}

// Upright marker (its top is board +y) whose corners fall on the exact board coordinates.
void draw_marker(cv::Mat& canvas, const Sheet& sheet, const MarkerConfig& marker, double px_per_mm) {
  const int side_px = round_half_even(sheet.marker_size_mm * px_per_mm);
  cv::Mat image;
  cv::aruco::generateImageMarker(aruco_dictionary(sheet.marker_dictionary), marker.marker_id, side_px, image);
  const auto side = static_cast<float>(side_px);
  const std::array<cv::Point2f, 4> source{cv::Point2f(0.0F - kPixelCentreOffset, 0.0F - kPixelCentreOffset),
                                          cv::Point2f(side - kPixelCentreOffset, 0.0F - kPixelCentreOffset),
                                          cv::Point2f(side - kPixelCentreOffset, side - kPixelCentreOffset),
                                          cv::Point2f(0.0F - kPixelCentreOffset, side - kPixelCentreOffset)};
  const double half_mm = sheet.marker_size_mm / 2;
  const std::array<std::pair<double, double>, 4> corners_mm{
      {{-half_mm, half_mm}, {half_mm, half_mm}, {half_mm, -half_mm}, {-half_mm, -half_mm}}};
  std::array<cv::Point2f, 4> target;
  for (std::size_t i = 0; i < target.size(); ++i) {
    const cv::Point2d pixel = sheet_board_to_pixel(sheet, px_per_mm, marker.centre_x_mm + corners_mm[i].first,
                                                   marker.centre_y_mm + corners_mm[i].second);
    target[i] = {static_cast<float>(pixel.x) - kPixelCentreOffset, static_cast<float>(pixel.y) - kPixelCentreOffset};
  }
  const cv::Mat warp = cv::getPerspectiveTransform(source.data(), target.data());
  // BORDER_TRANSPARENT leaves the pixels outside the marker as they are; NEAREST keeps the edges sharp
  cv::warpPerspective(image, canvas, warp, canvas.size(), cv::INTER_NEAREST, cv::BORDER_TRANSPARENT);
}

// Crosshair, ring and name of one position.
void draw_position(cv::Mat& canvas, const Sheet& sheet, const SheetPosition& position, double px_per_mm) {
  const cv::Point2d pixel = sheet_board_to_pixel(sheet, px_per_mm, position.x_mm, position.y_mm);
  const cv::Point centre(round_half_even(pixel.x), round_half_even(pixel.y));
  const int arm_px = round_half_even(sheet.crosshair_arm_mm * px_per_mm);
  const int line_px = width_px(kLineWidthMm, px_per_mm);
  cv::line(canvas, {centre.x - arm_px, centre.y}, {centre.x + arm_px, centre.y}, cv::Scalar(kBlack), line_px,
           cv::LINE_AA);
  cv::line(canvas, {centre.x, centre.y - arm_px}, {centre.x, centre.y + arm_px}, cv::Scalar(kBlack), line_px,
           cv::LINE_AA);
  const int ring_radius_px = round_half_even(sheet.ring_diameter_mm / 2 * px_per_mm);
  cv::circle(canvas, centre, ring_radius_px, cv::Scalar(kRingGrey), line_px, cv::LINE_AA);
  const double label_top_mm = position.y_mm - sheet.crosshair_arm_mm - kLabelGapMm;
  put_text(canvas, position.name, pixel.x, sheet_board_to_pixel(sheet, px_per_mm, 0.0, label_top_mm).y,
           kLabelHeightMm, px_per_mm);
}

// A line of exactly 100 mm with a tick at each end, so the printout can be checked with a ruler.
void draw_scale_line(cv::Mat& canvas, const Sheet& sheet, double px_per_mm) {
  const double half_mm = kScaleLineLengthMm / 2;
  const cv::Point2d start = sheet_board_to_pixel(sheet, px_per_mm, -half_mm, kScaleLineYMm);
  const int first_column = round_half_even(start.x);
  const int last_column = first_column + round_half_even(kScaleLineLengthMm * px_per_mm) - 1;
  const int line_px = width_px(kLineWidthMm, px_per_mm);
  const int tick_px = width_px(kScaleTickMm, px_per_mm);
  const int line_top = round_half_even(start.y) - line_px / 2;
  const int tick_top = round_half_even(start.y) - tick_px / 2;
  cv::rectangle(canvas, {first_column, line_top}, {last_column, line_top + line_px - 1}, cv::Scalar(kBlack),
                cv::FILLED);
  for (const int tick_first : {first_column, last_column - line_px + 1}) {
    cv::rectangle(canvas, {tick_first, tick_top}, {tick_first + line_px - 1, tick_top + tick_px - 1},
                  cv::Scalar(kBlack), cv::FILLED);
  }
  const double label_top_row = tick_top + tick_px + kScaleLabelGapMm * px_per_mm;
  char label[32];
  std::snprintf(label, sizeof(label), "%g mm", kScaleLineLengthMm);
  put_text(canvas, label, (first_column + last_column) / 2.0, label_top_row, kLabelHeightMm, px_per_mm);
}

void draw_title(cv::Mat& canvas, const Sheet& sheet, double px_per_mm) {
  const cv::Point2d pixel = sheet_board_to_pixel(sheet, px_per_mm, 0.0, kTitleYMm);
  put_text(canvas, kTitle, pixel.x, pixel.y, kTitleHeightMm, px_per_mm);
}

void append_big_endian(std::vector<unsigned char>& bytes, std::uint32_t value) {
  constexpr int kByteBits = 8;
  constexpr int kWordBytes = 4;
  for (int shift = (kWordBytes - 1) * kByteBits; shift >= 0; shift -= kByteBits) {
    bytes.push_back(static_cast<unsigned char>((value >> shift) & 0xFFU));
  }
}

// CRC-32 of PNG chunks (the one of zlib.crc32).
std::uint32_t crc32(const std::vector<unsigned char>& bytes) {
  constexpr std::uint32_t kPolynomial = 0xEDB88320U;
  std::uint32_t crc = 0xFFFFFFFFU;
  for (const unsigned char byte : bytes) {
    crc ^= byte;
    for (int bit = 0; bit < 8; ++bit) {
      crc = (crc >> 1) ^ (kPolynomial & (0U - (crc & 1U)));
    }
  }
  return ~crc;
}

Sheet read_sheet(const std::string& name, const Json& data) {
  for (const char* field : kTopLevelFields) {
    if (!data.contains(field)) {
      throw std::invalid_argument(name + ": missing field '" + field + "'");
    }
  }
  if (data.at("markers").size() != static_cast<std::size_t>(kMarkerCount)) {
    throw std::invalid_argument(name + ": 'markers' must hold " + std::to_string(kMarkerCount) + " markers, found " +
                                std::to_string(data.at("markers").size()));
  }
  if (data.at("positions").empty()) {
    throw std::invalid_argument(name + ": 'positions' is empty");
  }
  check_entries(name, "markers", data.at("markers"), kMarkerFields);
  check_entries(name, "positions", data.at("positions"), kPositionFields);
  Sheet sheet;
  sheet.page_width_mm = data.at("page_width_mm");
  sheet.page_height_mm = data.at("page_height_mm");
  sheet.marker_dictionary = data.at("marker_dictionary");
  sheet.marker_size_mm = data.at("marker_size_mm");
  for (const auto& marker : data.at("markers")) {
    sheet.markers.push_back({marker.at("id"), marker.at("centre_x_mm"), marker.at("centre_y_mm")});
  }
  sheet.crosshair_arm_mm = data.at("crosshair_arm_mm");
  sheet.ring_diameter_mm = data.at("ring_diameter_mm");
  for (const auto& position : data.at("positions")) {
    sheet.positions.push_back({position.at("name"), position.at("x_mm"), position.at("y_mm")});
  }
  return sheet;
}

}  // namespace

Sheet load_sheet(const std::filesystem::path& path) {
  const std::string name = path.u8string();
  std::ifstream input(path);
  if (!input) {
    throw std::runtime_error(name + ": cannot be read");
  }
  try {
    return read_sheet(name, Json::parse(input));
  } catch (const Json::exception& error) {
    // Not JSON, or a field of the wrong type ("x_mm": "10"): one unusable input, as Python's ValueError and TypeError.
    throw std::invalid_argument(name + ": " + error.what());
  }
}

cv::Mat sheet_image(const Sheet& sheet, double px_per_mm) {
  const int width = round_half_even(sheet.page_width_mm * px_per_mm);
  const int height = round_half_even(sheet.page_height_mm * px_per_mm);
  cv::Mat canvas(height, width, CV_8UC1, cv::Scalar(kWhite));
  for (const auto& marker : sheet.markers) {
    draw_marker(canvas, sheet, marker, px_per_mm);
  }
  for (const auto& position : sheet.positions) {
    draw_position(canvas, sheet, position, px_per_mm);
  }
  draw_scale_line(canvas, sheet, px_per_mm);
  draw_title(canvas, sheet, px_per_mm);
  cv::Mat colour;
  cv::cvtColor(canvas, colour, cv::COLOR_GRAY2BGR);
  return colour;
}

cv::Point2d sheet_board_to_pixel(const Sheet& sheet, double px_per_mm, double x_mm, double y_mm) {
  return {(sheet.page_width_mm / 2 + x_mm) * px_per_mm, (sheet.page_height_mm / 2 - y_mm) * px_per_mm};
}

std::vector<unsigned char> with_resolution(std::vector<unsigned char> png, double dpi) {
  const auto pixels_per_metre = static_cast<std::uint32_t>(std::nearbyint(dpi / kMetresPerInch));
  std::vector<unsigned char> body{'p', 'H', 'Y', 's'};
  append_big_endian(body, pixels_per_metre);
  append_big_endian(body, pixels_per_metre);
  body.push_back(kPngPhysUnitMetre);
  std::vector<unsigned char> chunk;
  append_big_endian(chunk, static_cast<std::uint32_t>(body.size() - 4));  // the length counts the data only
  chunk.insert(chunk.end(), body.begin(), body.end());
  append_big_endian(chunk, crc32(body));
  const auto insert_at = static_cast<std::ptrdiff_t>(kPngSignatureBytes + kPngIhdrChunkBytes);
  png.insert(png.begin() + insert_at, chunk.begin(), chunk.end());
  return png;
}

cv::Size write_sheet(const Sheet& sheet, const std::filesystem::path& out_path, double dpi) {
  const cv::Mat image = sheet_image(sheet, dpi / kMmPerInch);
  std::vector<unsigned char> encoded;
  if (!cv::imencode(".png", image, encoded)) {
    throw std::runtime_error("cannot encode " + out_path.u8string());
  }
  const std::vector<unsigned char> png = with_resolution(std::move(encoded), dpi);
  std::ofstream output(out_path, std::ios::binary);
  output.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
  if (!output) {
    throw std::runtime_error("cannot write " + out_path.u8string());
  }
  return image.size();
}

}  // namespace ondos::vision::tests
