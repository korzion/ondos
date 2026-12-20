#include "app/twin_scene.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <utility>

namespace ondos::control_station {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kRadPerDeg = kPi / 180.0;
constexpr double kHalf = 0.5;

// Colours of the real parts (mechanical design v4): black plate and outer wall, white inner walls, green exit marker.
// The ball is drawn as a steel ball until its real colour is chosen (C).
constexpr std::uint32_t kBackgroundColour = 0x2a3038;  // a little lighter than the app, so the black plate stands out
constexpr std::uint32_t kPlateColour = 0x161616;
constexpr std::uint32_t kOuterWallColour = 0x101010;
constexpr std::uint32_t kInnerWallColour = 0xf2f2f2;
constexpr std::uint32_t kTargetMarkerColour = 0x2ea043;
constexpr std::uint32_t kBallColour = 0xb9c0c8;
constexpr std::uint32_t kStaleBallColour = 0xe5484d;  // red is used only for "the ball data is stale"
constexpr std::uint32_t kAiTargetColour = 0x3b82f6;
constexpr std::uint32_t kSideLabelColour = 0xe6e8eb;

// ASSUMPTION (as the TypeScript viewport): the document gives no ball looks. Here: see-through while predicted, faint
// while lost.
constexpr double kPredictedBallOpacity = 0.45;
constexpr double kLostBallOpacity = 0.15;

// Sizes that are not in vision/maze; they only change the picture (mechanical design v4).
constexpr double kPlateMarginMm = 4.0;  // the plate is 4 mm larger than the maze area on each side
constexpr double kPlateThicknessMm = 4.0;
constexpr double kOuterWallThicknessMm = 4.0;  // its inner face is where an inner wall's face would be
constexpr double kCellCentreOffsetCells = 0.5;  // a cell centre is half a cell from the cell's origin corner (IF-04)
constexpr double kTargetMarkerHeightMm = 0.3;   // just above the plate, so it is not hidden by it
constexpr double kAiTargetRadiusMm = 2.5;
constexpr double kSideLabelGapMm = 20.0;  // outside the plate edge; no label covers the plate from any side
constexpr double kWallKeyScale = 10.0;    // walls closer than 0.1 mm are the same wall
constexpr int kTargetMarkerSegments = 32;
constexpr std::size_t kMaxAiTargets = 3;  // ai/status: up to 3 points

// Camera: straight in front of one side of the plate and above it, so the tilt is easy to see.
constexpr double kCameraFovDeg = 40.0;
constexpr double kCameraNearMm = 1.0;
constexpr double kFrontViewUp = 1.2;  // the start direction: this much up for 1.0 towards the plate's side
constexpr double kFrontViewSide = 1.0;
constexpr double kViewDistancePerPlate = 1.6;  // camera distance as a multiple of the view size
constexpr double kMinZoomPerPlate = 0.6;
constexpr double kMaxZoomPerPlate = 4.0;
constexpr double kLowestViewDeg = 80.0;  // the camera never goes below the plate
constexpr double kSmallestPolarRad = 1e-6;  // straight above, kept off the vertical so the view keeps its "up"
constexpr double kZoomPerWheelStep = 0.95;
constexpr double kNoMazeViewMm = 200.0;  // view size before the first vision/maze
// The four sides the camera can stand at, as turns about the vertical axis. The -y side comes first, then its
// neighbours, so on a tie the view stays closest to the -y side.
constexpr std::array<double, 4> kViewTurnsRad = {0.0, -kPi / 2.0, kPi / 2.0, kPi};

// Light from the left side and above, so the plate's shade changes with the tilt. The parts are flat-shaded: ambient
// light plus the share of the light that falls on a face.
const Vec3 kLightDirection = {-0.6, -0.8, 1.5};
constexpr double kAmbientLight = 0.35;
constexpr double kDiffuseLight = 0.65;
// The steel ball: a light spot towards the light.
constexpr double kBallHighlightShare = 0.35;  // radius of the spot, as a share of the ball radius
constexpr double kBallHighlightOffset = 0.35;  // how far the spot lies from the centre, as a share of the radius
constexpr std::uint32_t kBallHighlightColour = 0xffffff;
constexpr float kAiTargetLineThickness = 2.0F;

// The TypeScript view used the minus sign U+2212; ImGui's built-in font has ASCII only, so a hyphen stands for it.
const std::array<const char*, 4> kSideLabelNames = {"+x", "-x", "+y", "-y"};

double dot(const Vec3& a, const Vec3& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
Vec3 minus(const Vec3& a, const Vec3& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
Vec3 cross(const Vec3& a, const Vec3& b) {
  return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
Vec3 normalised(const Vec3& v) {
  const double length = std::sqrt(dot(v, v));
  return {v[0] / length, v[1] / length, v[2] / length};
}

BoardPoint cell_centre_mm(const msg::VisionMaze& maze, Cell cell) {
  return {maze.origin_x_mm + (cell.col + kCellCentreOffsetCells) * maze.cell_size_mm,
          maze.origin_y_mm + (cell.row + kCellCentreOffsetCells) * maze.cell_size_mm};
}

// ------------------------------------------------------------------ walls

struct Side {
  int bit;
  double offset_x;  // towards the cell edge, in units of the distance to it
  double offset_y;
};

// walls[row][col] bit flags (IF-04): N, E, S, W.
constexpr std::array<Side, 4> kWallSides = {{{1, 0.0, 1.0}, {2, 1.0, 0.0}, {4, 0.0, -1.0}, {8, -1.0, 0.0}}};

bool is_outer_wall(const msg::VisionMaze& maze, int row, int col, const Side& side) {
  return (side.bit == 1 && row == maze.rows - 1) || (side.bit == 4 && row == 0) ||
         (side.bit == 2 && col == maze.cols - 1) || (side.bit == 8 && col == 0);
}

// A wall on a cell edge. A wall is one cell long plus its thickness, so walls meeting at a corner close it. An outer
// wall is thicker, but its inner face is where an inner wall's face would be, so it grows outwards.
TwinBox wall_box(const msg::VisionMaze& maze, int row, int col, const Side& side) {
  const bool is_outer = is_outer_wall(maze, row, col, side);
  const double thickness_mm = is_outer ? kOuterWallThicknessMm : maze.wall_thickness_mm;
  const double length_mm = maze.cell_size_mm + thickness_mm;
  const bool is_along_x = side.bit == 1 || side.bit == 4;
  const BoardPoint centre_mm = cell_centre_mm(maze, Cell{row, col});
  const double outward_shift_mm = is_outer ? (kOuterWallThicknessMm - maze.wall_thickness_mm) / 2.0 : 0.0;
  const double to_edge_mm = maze.cell_size_mm / 2.0 + outward_shift_mm;
  TwinBox box;
  box.centre_mm = {centre_mm.x_mm + side.offset_x * to_edge_mm, centre_mm.y_mm + side.offset_y * to_edge_mm,
                   maze.wall_height_mm / 2.0};
  box.size_mm = {is_along_x ? length_mm : thickness_mm, is_along_x ? thickness_mm : length_mm, maze.wall_height_mm};
  box.is_outer = is_outer;
  return box;
}

// JavaScript's toFixed(1) of a wall position, as the key of the TypeScript viewport: the nearest tenth, a tie to the
// larger one.
long long wall_key(double position_mm) { return static_cast<long long>(std::floor(position_mm * kWallKeyScale + kHalf)); }

// ------------------------------------------------------------------ drawing

ImU32 colour(std::uint32_t rgb, double shade = 1.0, double opacity = 1.0) {
  const auto channel = [shade](std::uint32_t value) {
    return static_cast<int>(std::lround(std::clamp(static_cast<double>(value) * shade, 0.0, 255.0)));
  };
  return IM_COL32(channel((rgb >> 16U) & 0xffU), channel((rgb >> 8U) & 0xffU), channel(rgb & 0xffU),
                  static_cast<int>(std::lround(std::clamp(opacity, 0.0, 1.0) * 255.0)));
}

double light_on(const Vec3& normal) {
  return kAmbientLight + kDiffuseLight * std::max(0.0, dot(normal, normalised(kLightDirection)));
}

double ball_opacity(BallLook look) {
  switch (look) {
    case BallLook::kPredicted:
      return kPredictedBallOpacity;
    case BallLook::kLost:
      return kLostBallOpacity;
    case BallLook::kNormal:
    case BallLook::kStale:
      break;
  }
  return 1.0;
}

// One thing to draw, sorted back to front by depth.
struct Drawable {
  double depth_mm = 0.0;
  std::function<void()> draw;
};

class SceneDrawer {
 public:
  SceneDrawer(ImDrawList& draw_list, const TwinCamera& camera, ImVec2 view_min, ImVec2 view_size, const TwinFrame& frame)
      : draw_list_(draw_list), camera_(camera), view_min_(view_min), view_size_(view_size), frame_(frame) {}

  [[nodiscard]] Vec3 tilted(const Vec3& point_mm) const {
    return tilted_point(point_mm, frame_.tilt_x_deg, frame_.tilt_y_deg);
  }
  [[nodiscard]] std::optional<ScreenPoint> screen(const Vec3& plate_point_mm) const {
    return project(camera_, tilted(plate_point_mm), view_min_, view_size_);
  }
  [[nodiscard]] double depth_of(const Vec3& plate_point_mm) const {
    const Vec3 camera_mm = camera_.position_mm();
    const Vec3 forward = normalised(minus(Vec3{camera_.target_mm.x_mm, camera_.target_mm.y_mm, 0.0}, camera_mm));
    return dot(minus(tilted(plate_point_mm), camera_mm), forward);
  }

  // The faces of a box that face the camera, flat-shaded.
  void draw_box(const TwinBox& box, std::uint32_t rgb) const {
    const Vec3 camera_mm = camera_.position_mm();
    for (int axis = 0; axis < 3; ++axis) {
      for (const double sign : {-1.0, 1.0}) {
        Vec3 normal{0.0, 0.0, 0.0};
        normal[static_cast<std::size_t>(axis)] = sign;
        const Vec3 face_centre = offset(box.centre_mm, normal, box.size_mm[static_cast<std::size_t>(axis)] * kHalf);
        const Vec3 world_normal = minus(tilted(normal), tilted({0.0, 0.0, 0.0}));
        if (dot(world_normal, minus(camera_mm, tilted(face_centre))) <= 0.0) {
          continue;  // facing away
        }
        draw_polygon(face_corners(box, static_cast<std::size_t>(axis), sign), colour(rgb, light_on(world_normal)));
      }
    }
  }

  void draw_polygon(const std::vector<Vec3>& plate_points_mm, ImU32 fill) const {
    std::vector<ImVec2> points;
    for (const Vec3& point : plate_points_mm) {
      const std::optional<ScreenPoint> on_screen = screen(point);
      if (!on_screen) {
        return;
      }
      points.push_back(on_screen->position);
    }
    draw_list_.AddConvexPolyFilled(points.data(), static_cast<int>(points.size()), fill);
  }

  // A sphere as a disc of its projected size; a sphere looks the same from every side.
  void draw_sphere(const Vec3& centre_mm, double radius_mm, std::uint32_t rgb, double opacity,
                   bool has_highlight) const {
    const std::optional<ScreenPoint> centre = screen(centre_mm);
    if (!centre) {
      return;
    }
    const float radius_px = static_cast<float>(focal_px() * radius_mm / centre->depth_mm);
    draw_list_.AddCircleFilled(centre->position, radius_px, colour(rgb, light_on({0.0, 0.0, 1.0}), opacity));
    if (has_highlight) {
      const ImVec2 towards_light{-static_cast<float>(kBallHighlightOffset) * radius_px,
                                 -static_cast<float>(kBallHighlightOffset) * radius_px};
      draw_list_.AddCircleFilled(ImVec2{centre->position.x + towards_light.x, centre->position.y + towards_light.y},
                                 radius_px * static_cast<float>(kBallHighlightShare),
                                 colour(kBallHighlightColour, 1.0, opacity * kBallHighlightShare));
    }
  }

  void draw_line(const std::vector<Vec3>& plate_points_mm, std::uint32_t rgb) const {
    std::vector<ImVec2> points;
    for (const Vec3& point : plate_points_mm) {
      if (const std::optional<ScreenPoint> on_screen = screen(point)) {
        points.push_back(on_screen->position);
      }
    }
    draw_list_.AddPolyline(points.data(), static_cast<int>(points.size()), colour(rgb), ImDrawFlags_None,
                           kAiTargetLineThickness);
  }

  void draw_text(const Vec3& plate_point_mm, const char* text) const {
    const std::optional<ScreenPoint> at = screen(plate_point_mm);
    if (!at) {
      return;
    }
    const ImVec2 size = ImGui::CalcTextSize(text);
    draw_list_.AddText(ImVec2{at->position.x - size.x / 2.0F, at->position.y - size.y / 2.0F},
                       colour(kSideLabelColour), text);
  }

 private:
  [[nodiscard]] double focal_px() const {
    return (static_cast<double>(view_size_.y) / 2.0) / std::tan(kCameraFovDeg * kRadPerDeg / 2.0);
  }

  static Vec3 offset(const Vec3& point, const Vec3& direction, double distance) {
    return {point[0] + direction[0] * distance, point[1] + direction[1] * distance,
            point[2] + direction[2] * distance};
  }

  // The 4 corners of one face, in order around it.
  static std::vector<Vec3> face_corners(const TwinBox& box, std::size_t axis, double sign) {
    const std::size_t u = (axis + 1) % 3;
    const std::size_t v = (axis + 2) % 3;
    std::vector<Vec3> corners;
    for (const auto& [su, sv] : {std::pair{-1.0, -1.0}, std::pair{1.0, -1.0}, std::pair{1.0, 1.0}, std::pair{-1.0, 1.0}}) {
      Vec3 corner = box.centre_mm;
      corner[axis] += sign * box.size_mm[axis] * kHalf;
      corner[u] += su * box.size_mm[u] * kHalf;
      corner[v] += sv * box.size_mm[v] * kHalf;
      corners.push_back(corner);
    }
    return corners;
  }

  ImDrawList& draw_list_;
  const TwinCamera& camera_;
  ImVec2 view_min_;
  ImVec2 view_size_;
  const TwinFrame& frame_;
};

}  // namespace

// ------------------------------------------------------------------ maze

double view_turn_rad(const msg::VisionMaze& maze) {
  const BoardPoint start_mm =
      maze.start_cell ? cell_centre_mm(maze, *maze.start_cell)
                      : BoardPoint{maze.origin_x_mm + maze.cols * maze.cell_size_mm / 2.0,
                                   maze.origin_y_mm + maze.rows * maze.cell_size_mm / 2.0};
  const double to_exit_x_mm = maze.exit_x_mm - start_mm.x_mm;
  const double to_exit_y_mm = maze.exit_y_mm - start_mm.y_mm;
  double best_turn_rad = kViewTurnsRad[0];
  double best_depth_mm = -std::numeric_limits<double>::infinity();
  for (const double turn_rad : kViewTurnsRad) {
    // How far the exit lies behind the start, seen from the camera at this side (camera side: sin t, -cos t).
    const double depth_mm = -(to_exit_x_mm * std::sin(turn_rad) + to_exit_y_mm * -std::cos(turn_rad));
    if (depth_mm > best_depth_mm) {
      best_turn_rad = turn_rad;
      best_depth_mm = depth_mm;
    }
  }
  return best_turn_rad;
}

TwinMazeParts twin_maze_parts(const msg::VisionMaze& maze) {
  TwinMazeParts parts;
  const double width_mm = maze.cols * maze.cell_size_mm;
  const double depth_mm = maze.rows * maze.cell_size_mm;
  parts.maze_centre_mm = {maze.origin_x_mm + width_mm / 2.0, maze.origin_y_mm + depth_mm / 2.0};
  // Top face at z = 0, centred on the maze area.
  parts.plate.centre_mm = {parts.maze_centre_mm.x_mm, parts.maze_centre_mm.y_mm, -kPlateThicknessMm / 2.0};
  parts.plate.size_mm = {width_mm + 2.0 * kPlateMarginMm, depth_mm + 2.0 * kPlateMarginMm, kPlateThicknessMm};
  parts.plate.is_outer = true;

  // Every wall once, in the order of its first flag; a later flag of the same wall replaces it, as Map.set did.
  std::map<std::pair<long long, long long>, std::size_t> index_of;
  for (int row = 0; row < maze.rows; ++row) {
    for (int col = 0; col < maze.cols; ++col) {
      const int flags = maze.walls[static_cast<std::size_t>(row)][static_cast<std::size_t>(col)];
      for (const Side& side : kWallSides) {
        if ((flags & side.bit) == 0) {
          continue;
        }
        const TwinBox box = wall_box(maze, row, col, side);
        const auto key = std::pair{wall_key(box.centre_mm[0]), wall_key(box.centre_mm[1])};
        const auto [found, is_new] = index_of.emplace(key, parts.walls.size());
        if (is_new) {
          parts.walls.push_back(box);
        } else {
          parts.walls[found->second] = box;
        }
      }
    }
  }

  // PORTING.md section 8: the Twin shows the current target, the selected cell or the exit marker.
  parts.target_mm = maze.target_cell ? cell_centre_mm(maze, *maze.target_cell) : BoardPoint{maze.exit_x_mm, maze.exit_y_mm};
  parts.target_radius_mm = maze.exit_radius_mm;
  parts.ball_radius_mm = maze.ball_diameter_mm / 2.0;
  parts.view_size_mm = std::max(width_mm, depth_mm) + 2.0 * (kPlateMarginMm + kSideLabelGapMm);  // labels in view
  parts.view_turn_rad = view_turn_rad(maze);

  // ASSUMPTION (as the TypeScript viewport): not in the document. "+x", "-x", "+y" and "-y" beside the four plate
  // edges, so every side is named from any view and a tilt can be read off directly (D4: tilt_x_deg > 0 lowers the
  // +x side). They tilt with the plate.
  const double half_width_mm = width_mm / 2.0 + kPlateMarginMm + kSideLabelGapMm;
  const double half_depth_mm = depth_mm / 2.0 + kPlateMarginMm + kSideLabelGapMm;
  const BoardPoint& centre = parts.maze_centre_mm;
  parts.side_label_mm = {BoardPoint{centre.x_mm + half_width_mm, centre.y_mm},
                         BoardPoint{centre.x_mm - half_width_mm, centre.y_mm},
                         BoardPoint{centre.x_mm, centre.y_mm + half_depth_mm},
                         BoardPoint{centre.x_mm, centre.y_mm - half_depth_mm}};
  return parts;
}

// ------------------------------------------------------------------ tilt and camera

Vec3 tilted_point(const Vec3& plate_point_mm, double tilt_x_deg, double tilt_y_deg) {
  // D4: tilt_x_deg = positive rotation about +y (the plate), tilt_y_deg = negative rotation about +x (the middle
  // frame). Then tilt_x_deg > 0 lowers the +x side, so the ball rolls to +x; tilt_y_deg > 0 lowers the +y side.
  const double about_y_rad = tilt_x_deg * kRadPerDeg;
  const double about_x_rad = -tilt_y_deg * kRadPerDeg;
  const Vec3& p = plate_point_mm;
  const Vec3 on_middle = {p[0] * std::cos(about_y_rad) + p[2] * std::sin(about_y_rad), p[1],
                          -p[0] * std::sin(about_y_rad) + p[2] * std::cos(about_y_rad)};
  return {on_middle[0], on_middle[1] * std::cos(about_x_rad) - on_middle[2] * std::sin(about_x_rad),
          on_middle[1] * std::sin(about_x_rad) + on_middle[2] * std::cos(about_x_rad)};
}

Vec3 TwinCamera::position_mm() const {
  const double horizontal_mm = distance_mm * std::sin(polar_rad);
  return {target_mm.x_mm + horizontal_mm * std::sin(turn_rad), target_mm.y_mm - horizontal_mm * std::cos(turn_rad),
          distance_mm * std::cos(polar_rad)};
}

TwinCamera default_camera(BoardPoint target_mm, double view_size_mm, double turn_rad) {
  TwinCamera camera;
  camera.target_mm = target_mm;
  camera.turn_rad = turn_rad;
  camera.polar_rad = std::atan2(kFrontViewSide, kFrontViewUp);
  camera.distance_mm = view_size_mm * kViewDistancePerPlate;
  camera.min_distance_mm = view_size_mm * kMinZoomPerPlate;
  camera.max_distance_mm = view_size_mm * kMaxZoomPerPlate;
  return camera;
}

void turn_camera(TwinCamera& camera, double turn_delta_rad, double polar_delta_rad) {
  camera.turn_rad += turn_delta_rad;
  camera.polar_rad = std::clamp(camera.polar_rad + polar_delta_rad, kSmallestPolarRad, kLowestViewDeg * kRadPerDeg);
}

void zoom_camera(TwinCamera& camera, double wheel_steps) {
  camera.distance_mm = std::clamp(camera.distance_mm * std::pow(kZoomPerWheelStep, wheel_steps),
                                  camera.min_distance_mm, camera.max_distance_mm);
}

std::optional<ScreenPoint> project(const TwinCamera& camera, const Vec3& point_mm, ImVec2 view_min, ImVec2 view_size) {
  const Vec3 eye = camera.position_mm();
  const Vec3 forward = normalised(minus(Vec3{camera.target_mm.x_mm, camera.target_mm.y_mm, 0.0}, eye));
  const Vec3 right = normalised(cross(forward, Vec3{0.0, 0.0, 1.0}));
  const Vec3 up = cross(right, forward);
  const Vec3 from_eye = minus(point_mm, eye);
  const double depth_mm = dot(from_eye, forward);
  if (depth_mm < kCameraNearMm) {
    return std::nullopt;
  }
  const double focal_px = (static_cast<double>(view_size.y) / 2.0) / std::tan(kCameraFovDeg * kRadPerDeg / 2.0);
  const double x_px = static_cast<double>(view_min.x) + static_cast<double>(view_size.x) / 2.0 +
                      focal_px * dot(from_eye, right) / depth_mm;
  const double y_px = static_cast<double>(view_min.y) + static_cast<double>(view_size.y) / 2.0 -
                      focal_px * dot(from_eye, up) / depth_mm;
  return ScreenPoint{ImVec2{static_cast<float>(x_px), static_cast<float>(y_px)}, depth_mm};
}

// ------------------------------------------------------------------ scene

TwinScene::TwinScene() : camera_(default_camera(BoardPoint{0.0, 0.0}, kNoMazeViewMm, kViewTurnsRad[0])) {}

void TwinScene::set_maze(const msg::VisionMaze& vision_maze) {
  maze_ = twin_maze_parts(vision_maze);
  if (maze_id_ != vision_maze.maze_id) {
    reset_view();
  }
  maze_id_ = vision_maze.maze_id;
}

void TwinScene::update(const TwinFrame& frame) {
  if (!is_stale_) {
    shown_.ball_mm = frame.ball_mm;
    shown_.tilt_x_deg = frame.tilt_x_deg;
    shown_.tilt_y_deg = frame.tilt_y_deg;
    shown_.target_points_mm = frame.target_points_mm;
  } else if (frame.target_points_mm.empty()) {
    shown_.target_points_mm.clear();
  }
  shown_.ball_look = frame.ball_look;
}

void TwinScene::set_stale(bool is_stale) { is_stale_ = is_stale; }

void TwinScene::reset_view() {
  if (maze_) {
    camera_ = default_camera(maze_->maze_centre_mm, maze_->view_size_mm, maze_->view_turn_rad);
  } else {
    camera_ = default_camera(BoardPoint{0.0, 0.0}, kNoMazeViewMm, kViewTurnsRad[0]);
  }
}

void TwinScene::draw(ImDrawList& draw_list, ImVec2 view_min, ImVec2 view_size) const {
  const ImVec2 view_max{view_min.x + view_size.x, view_min.y + view_size.y};
  draw_list.PushClipRect(view_min, view_max, true);
  draw_list.AddRectFilled(view_min, view_max, colour(kBackgroundColour));
  if (!maze_) {
    draw_list.PopClipRect();
    return;  // without a maze there is no plate to put the ball and the AI points on
  }
  const TwinMazeParts& parts = *maze_;
  const SceneDrawer drawer(draw_list, camera_, view_min, view_size, shown_);

  // The plate and the target marker lie under everything else.
  drawer.draw_box(parts.plate, kPlateColour);
  std::vector<Vec3> marker;
  for (int i = 0; i < kTargetMarkerSegments; ++i) {
    const double angle_rad = 2.0 * kPi * i / kTargetMarkerSegments;
    marker.push_back({parts.target_mm.x_mm + parts.target_radius_mm * std::cos(angle_rad),
                      parts.target_mm.y_mm + parts.target_radius_mm * std::sin(angle_rad), kTargetMarkerHeightMm});
  }
  const Vec3 plate_up = minus(tilted_point({0.0, 0.0, 1.0}, shown_.tilt_x_deg, shown_.tilt_y_deg), Vec3{0.0, 0.0, 0.0});
  drawer.draw_polygon(marker, colour(kTargetMarkerColour, light_on(plate_up)));

  // Walls, the ball and the AI points, back to front.
  std::vector<Drawable> drawables;
  for (const TwinBox& wall : parts.walls) {
    drawables.push_back({drawer.depth_of(wall.centre_mm), [&drawer, &wall] {
                           drawer.draw_box(wall, wall.is_outer ? kOuterWallColour : kInnerWallColour);
                         }});
  }
  if (shown_.ball_mm) {
    const Vec3 ball_mm{shown_.ball_mm->x_mm, shown_.ball_mm->y_mm, parts.ball_radius_mm};
    const BallLook look = shown_.ball_look;
    drawables.push_back({drawer.depth_of(ball_mm), [&drawer, ball_mm, &parts, look] {
                           drawer.draw_sphere(ball_mm, parts.ball_radius_mm,
                                              look == BallLook::kStale ? kStaleBallColour : kBallColour,
                                              ball_opacity(look), true);
                         }});
  }
  const std::size_t target_count = std::min(shown_.target_points_mm.size(), kMaxAiTargets);
  std::vector<Vec3> target_points;
  for (std::size_t i = 0; i < target_count; ++i) {
    target_points.push_back({shown_.target_points_mm[i].x_mm, shown_.target_points_mm[i].y_mm, kAiTargetRadiusMm});
  }
  for (const Vec3& point : target_points) {
    drawables.push_back({drawer.depth_of(point), [&drawer, point] {
                           drawer.draw_sphere(point, kAiTargetRadiusMm, kAiTargetColour, 1.0, false);
                         }});
  }
  std::stable_sort(drawables.begin(), drawables.end(),
                   [](const Drawable& a, const Drawable& b) { return a.depth_mm > b.depth_mm; });
  for (const Drawable& drawable : drawables) {
    drawable.draw();
  }
  if (target_points.size() > 1) {
    drawer.draw_line(target_points, kAiTargetColour);
  }
  for (std::size_t i = 0; i < parts.side_label_mm.size(); ++i) {
    drawer.draw_text({parts.side_label_mm[i].x_mm, parts.side_label_mm[i].y_mm, 0.0}, kSideLabelNames[i]);
  }
  draw_list.PopClipRect();
}

}  // namespace ondos::control_station
