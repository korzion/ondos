#include "c_t1_simulation.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <map>
#include <opencv2/imgproc.hpp>
#include <optional>
#include <stdexcept>

#include "input_fields.h"

namespace ondos::vision::tests {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr float kPixelCentreOffset = 0.5F;  // warpPerspective counts pixel centres
constexpr unsigned char kOutsideGrey = 60;  // the table around the page
const cv::Vec3b kBallHsv(0, 255, 200);  // red, inside the default ball range of variables.json (hue 165-10, S >= 120)
constexpr int kBallShiftBits = 4;  // cv::circle sub-pixel precision: coordinates are in units of 1 / 2**4 pixel
constexpr double kHalf = 0.5;
constexpr double kMaxColour = 255.0;

// What a simulation field must be: a number (or an integer) in a range; empty = no limit.
struct FieldRule {
  const char* name;
  bool is_integer = false;
  std::optional<double> low;
  bool is_low_included = false;
  std::optional<double> high;  // always excluded
};

constexpr std::optional<double> kNoLimit;
const std::array<FieldRule, 14> kFieldRules{{
    {"tilt_x_deg", false, kNoLimit, false, kNoLimit},
    {"tilt_y_deg", false, kNoLimit, false, kNoLimit},
    {"camera_height_mm", false, 0.0, false, kNoLimit},
    {"camera_x_mm", false, kNoLimit, false, kNoLimit},
    {"camera_y_mm", false, kNoLimit, false, kNoLimit},
    {"horizontal_fov_deg", false, 0.0, false, 180.0},
    {"frame_width_px", true, 0.0, false, kNoLimit},
    {"frame_height_px", true, 0.0, false, kNoLimit},
    {"fps_hz", false, 0.0, false, kNoLimit},
    {"seconds_per_position", false, 0.0, false, kNoLimit},
    {"seconds_between_positions", false, 0.0, true, kNoLimit},
    {"placement_error_mm", false, kNoLimit, false, kNoLimit},
    {"noise_sigma", false, 0.0, true, kNoLimit},
    {"seed", true, 0.0, true, 4294967296.0},
}};

double radians(double degrees) { return degrees * (kPi / 180.0); }  // as Python's math.radians

int round_half_even(double value) { return static_cast<int>(std::nearbyint(value)); }

std::string short_number(double value) {
  char text[32];
  std::snprintf(text, sizeof(text), "%.15g", value);  // as Python's :g for the limits here, and 2^32 in full
  return text;
}

void check_value(const FieldRule& rule, const Json& value) {
  const std::string field = std::string("simulation field '") + rule.name + "' must be ";
  const bool is_kind = rule.is_integer ? value.is_number_integer() : value.is_number();
  if (!is_kind) {
    throw std::invalid_argument(field + (rule.is_integer ? "an integer" : "a number") + ", got " +
                                python_repr(value));
  }
  const double number = value.get<double>();
  if (rule.low && (number < *rule.low || (number == *rule.low && !rule.is_low_included))) {
    throw std::invalid_argument(field + (rule.is_low_included ? ">= " : "> ") + short_number(*rule.low) + ", got " +
                                python_repr(value));
  }
  if (rule.high && number >= *rule.high) {
    throw std::invalid_argument(field + "< " + short_number(*rule.high) + ", got " + python_repr(value));
  }
}

}  // namespace

Simulation check_simulation(const Json& simulation) {
  for (const FieldRule& rule : kFieldRules) {
    if (!simulation.contains(rule.name)) {
      // Python's KeyError: its text is the repr of the message.
      throw MissingFieldError(python_repr(Json(std::string("simulation field '") + rule.name + "' is missing")));
    }
    check_value(rule, simulation.at(rule.name));
  }
  Simulation result;
  result.tilt_x_deg = simulation.at("tilt_x_deg");
  result.tilt_y_deg = simulation.at("tilt_y_deg");
  result.camera_height_mm = simulation.at("camera_height_mm");
  result.camera_x_mm = simulation.at("camera_x_mm");
  result.camera_y_mm = simulation.at("camera_y_mm");
  result.horizontal_fov_deg = simulation.at("horizontal_fov_deg");
  result.frame_width_px = simulation.at("frame_width_px");
  result.frame_height_px = simulation.at("frame_height_px");
  result.fps_hz = simulation.at("fps_hz");
  result.seconds_per_position = simulation.at("seconds_per_position");
  result.seconds_between_positions = simulation.at("seconds_between_positions");
  result.placement_error_mm = simulation.at("placement_error_mm");
  result.noise_sigma = simulation.at("noise_sigma");
  result.seed = simulation.at("seed").get<std::uint32_t>();
  return result;
}

cv::Matx33d tilt_matrix(double tilt_x_deg, double tilt_y_deg) {
  const double x_rad = radians(tilt_x_deg);
  const double y_rad = radians(tilt_y_deg);
  const cv::Matx33d about_x(1.0, 0.0, 0.0, 0.0, std::cos(x_rad), -std::sin(x_rad), 0.0, std::sin(x_rad),
                            std::cos(x_rad));
  const cv::Matx33d about_y(std::cos(y_rad), 0.0, std::sin(y_rad), 0.0, 1.0, 0.0, -std::sin(y_rad), 0.0,
                            std::cos(y_rad));
  return about_y * about_x;
}

double focal_length_px(const Simulation& simulation) {
  return (simulation.frame_width_px / 2.0) / std::tan(radians(simulation.horizontal_fov_deg) / 2);
}

Projection project_point(const Simulation& simulation, const cv::Matx33d& rotation, const cv::Vec3d& point_mm) {
  const cv::Vec3d tilted = rotation * point_mm;
  const double depth_mm = simulation.camera_height_mm - tilted[2];
  const double focal_px = focal_length_px(simulation);
  return {simulation.frame_width_px / 2.0 + focal_px * (tilted[0] - simulation.camera_x_mm) / depth_mm,
          simulation.frame_height_px / 2.0 - focal_px * (tilted[1] - simulation.camera_y_mm) / depth_mm, depth_mm};
}

cv::Mat background_frame(const Sheet& sheet, const Simulation& simulation, const cv::Matx33d& rotation) {
  const cv::Mat texture = sheet_image(sheet, kTexturePxPerMm);
  const auto width = static_cast<float>(texture.cols);
  const auto height = static_cast<float>(texture.rows);
  const std::array<cv::Point2f, 4> source{cv::Point2f(0.0F - kPixelCentreOffset, 0.0F - kPixelCentreOffset),
                                          cv::Point2f(width - kPixelCentreOffset, 0.0F - kPixelCentreOffset),
                                          cv::Point2f(width - kPixelCentreOffset, height - kPixelCentreOffset),
                                          cv::Point2f(0.0F - kPixelCentreOffset, height - kPixelCentreOffset)};
  const double half_width_mm = sheet.page_width_mm / 2;
  const double half_height_mm = sheet.page_height_mm / 2;
  const std::array<cv::Vec3d, 4> page_corners_mm{
      cv::Vec3d(-half_width_mm, half_height_mm, 0.0), cv::Vec3d(half_width_mm, half_height_mm, 0.0),
      cv::Vec3d(half_width_mm, -half_height_mm, 0.0), cv::Vec3d(-half_width_mm, -half_height_mm, 0.0)};
  std::array<cv::Point2f, 4> target;
  for (std::size_t i = 0; i < target.size(); ++i) {
    const Projection corner = project_point(simulation, rotation, page_corners_mm[i]);
    target[i] = {static_cast<float>(corner.column), static_cast<float>(corner.row)};
  }
  const cv::Mat warp = cv::getPerspectiveTransform(source.data(), target.data());
  cv::Mat frame;
  cv::warpPerspective(texture, frame, warp, {simulation.frame_width_px, simulation.frame_height_px}, cv::INTER_LINEAR,
                      cv::BORDER_CONSTANT, cv::Scalar::all(kOutsideGrey));
  return frame;
}

cv::Vec3b ball_colour_bgr() {
  cv::Mat colour(1, 1, CV_8UC3, cv::Scalar(kBallHsv[0], kBallHsv[1], kBallHsv[2]));
  cv::cvtColor(colour, colour, cv::COLOR_HSV2BGR);
  return colour.at<cv::Vec3b>(0, 0);
}

void draw_ball(cv::Mat& frame, const Simulation& simulation, const cv::Matx33d& rotation, const cv::Vec3d& centre_mm,
               double ball_diameter_mm) {
  const Projection centre = project_point(simulation, rotation, centre_mm);
  const double radius_px = focal_length_px(simulation) * (ball_diameter_mm / 2) / centre.depth_mm;
  constexpr int kUnit = 1 << kBallShiftBits;
  const cv::Vec3b colour = ball_colour_bgr();
  cv::circle(frame, {round_half_even(centre.column * kUnit), round_half_even(centre.row * kUnit)},
             round_half_even(radius_px * kUnit), cv::Scalar(colour[0], colour[1], colour[2]), cv::FILLED,
             cv::LINE_AA, kBallShiftBits);
}

double GaussianNoise::next() {
  if (next_) {
    const double value = *next_;
    next_.reset();
    return value;
  }
  const double angle = random_.random() * (2.0 * kPi);
  const double radius = std::sqrt(-2.0 * std::log(1.0 - random_.random()));
  next_ = std::sin(angle) * radius;
  return std::cos(angle) * radius;
}

cv::Mat add_noise(const cv::Mat& frame, double noise_sigma, GaussianNoise& noise) {
  cv::Mat noisy = frame.clone();
  if (noise_sigma == 0.0) {
    return noisy;  // normal noise with sigma 0 is all zeros
  }
  cv::Mat values = noisy.reshape(1);
  for (int row = 0; row < values.rows; ++row) {
    auto* pixel = values.ptr<unsigned char>(row);
    for (int column = 0; column < values.cols; ++column) {
      const double value = std::nearbyint(pixel[column] + noise.next() * noise_sigma);
      pixel[column] = static_cast<unsigned char>(std::clamp(value, 0.0, kMaxColour));
    }
  }
  return noisy;
}

std::vector<Placement> placements(const Sheet& sheet, const Simulation& simulation) {
  const int hold_frames = std::max(1, round_half_even(simulation.fps_hz * simulation.seconds_per_position));
  const int gap_frames = round_half_even(simulation.fps_hz * simulation.seconds_between_positions);
  std::vector<Placement> result;
  int next_frame = 0;
  for (const auto& position : sheet.positions) {
    const int first_frame = next_frame + gap_frames;
    result.push_back({position.name, first_frame, first_frame + hold_frames - 1});
    next_frame = first_frame + hold_frames;
  }
  return result;
}

std::vector<Placement> simulate_clip(const Sheet& sheet, const Json& simulation_fields, double ball_diameter_mm,
                                     const FrameSink& sink) {
  const Simulation simulation = check_simulation(simulation_fields);
  const cv::Matx33d rotation = tilt_matrix(simulation.tilt_x_deg, simulation.tilt_y_deg);
  const cv::Mat background = background_frame(sheet, simulation, rotation);
  const std::vector<Placement> plan = placements(sheet, simulation);
  if (plan.empty()) {
    throw std::invalid_argument("the sheet has no positions");  // Python: an IndexError
  }
  std::map<int, cv::Vec3d> ball_centres_mm;
  for (std::size_t i = 0; i < plan.size(); ++i) {
    const cv::Vec3d centre_mm(sheet.positions[i].x_mm + simulation.placement_error_mm, sheet.positions[i].y_mm,
                              ball_diameter_mm * kHalf);
    for (int frame = plan[i].first_frame; frame <= plan[i].last_frame; ++frame) {
      ball_centres_mm[frame] = centre_mm;
    }
  }
  GaussianNoise noise(simulation.seed);
  for (int frame_index = 0; frame_index <= plan.back().last_frame; ++frame_index) {
    cv::Mat frame = background.clone();
    const auto centre = ball_centres_mm.find(frame_index);
    if (centre != ball_centres_mm.end()) {
      draw_ball(frame, simulation, rotation, centre->second, ball_diameter_mm);
    }
    sink(add_noise(frame, simulation.noise_sigma, noise), frame_index / simulation.fps_hz);
  }
  return plan;
}

}  // namespace ondos::vision::tests
