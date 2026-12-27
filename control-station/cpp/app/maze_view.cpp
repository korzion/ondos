#include "app/maze_view.h"

#include <imgui.h>

#include <algorithm>
#include <cstddef>
#include <utility>

#include "app/replayed.h"
#include "app/theme.h"
#include "ondos/clock.h"
#include "ondos/command_rules.h"
#include "ondos/variable_rules.h"

namespace ondos::control_station {
namespace {

constexpr char kAppVariablesKey[] = "cs";
constexpr char kRateVariable[] = "maze_view_rate_hz";

constexpr double kWallHitShownS = 1.0;    // as the TypeScript app; the design gives no time
constexpr std::size_t kMaxWallHits = 64;  // so that a closed panel cannot collect them without end

constexpr char kCanvasId[] = "##maze";
constexpr char kNoMazeText[] = "No maze";
constexpr char kNoPathToExitText[] = "No path to the exit";
constexpr char kNoPathToTargetText[] = "No path to the target";
constexpr char kSelectHint[] = "click a cell to select the target";
constexpr char kStatusSeparator[] = "  |  ";

constexpr float kNoteMarginPx = 12.0F;
constexpr float kPathWidthPx = 3.0F;
constexpr float kPathLinePx = 2.0F;       // the dark line on each side of the route
constexpr float kMinLineWidthPx = 2.0F;
constexpr float kBallLineWidthPx = 3.0F;  // the dark ring around the ball, as the prototype on #327

// The colours of the design (theme.h): light walls on the dark panel, the start a little lighter than the panel, the
// exit and the target in green, the route in the accent blue, the ball light with a dark ring. A wall the ball hit is
// amber: a hit is an event, and red is for the E-stop and faults only.
// Made before ImGui has a context, so without the style's alpha.
ImU32 to_u32(const ImVec4& color) { return ImGui::ColorConvertFloat4ToU32(color); }
const ImU32 kBackgroundColor = to_u32(theme::kPanel);
const ImU32 kStartCellColor = to_u32(theme::kStartCell);
const ImU32 kWallColor = to_u32(theme::kWall);
const ImU32 kWallHitColor = to_u32(theme::kWallHit);
const ImU32 kTargetColor = to_u32(theme::kExit);
const ImU32 kCellFrameColor = to_u32(theme::kAccentStrong);  // the cell under the mouse, the focus colour
const ImU32 kPathColor = to_u32(theme::kRoute);
const ImU32 kPathLineColor = to_u32(theme::kRouteLine);
const ImU32 kBallColor = to_u32(theme::kBall);
const ImU32 kBallLineColor = to_u32(theme::kBallLine);
const ImU32 kLostBallColor = to_u32(theme::kTextMuted);
const ImU32 kNoteColor = to_u32(theme::kText);

// The default until VariablesPanel (#329) gives the value of the cs key.
double maze_view_rate_hz() { return default_variables(kAppVariablesKey).at(kRateVariable).get<double>(); }

// Draws a scene into one rectangle of the window.
class MazePainter {
 public:
  MazePainter(const MazeScene& scene, ImVec2 top_left, ImVec2 size)
      : scene_(scene),
        scale_(scene.maze, size.x, size.y),
        top_left_(top_left),
        draw_list_(*ImGui::GetWindowDrawList()) {}

  void draw() const {
    draw_start_cell();
    draw_walls();
    draw_list_.AddCircleFilled(to_screen(scene_.target), length_px(scene_.maze.exit_radius_mm()), kTargetColor);
    draw_path();
    draw_ball();
  }

  void draw_cell_frame(Cell cell) const {
    const CellBox box = cell_box(cell);
    draw_list_.AddRect(box.top_left, box.bottom_right, kCellFrameColor, 0.0F, theme::scaled(kMinLineWidthPx));
  }

  [[nodiscard]] std::optional<Cell> cell_at(ImVec2 screen) const {
    return scale_.cell_at(scene_.maze, {screen.x - top_left_.x, screen.y - top_left_.y});
  }

 private:
  struct CellBox {
    ImVec2 top_left;
    ImVec2 bottom_right;
  };

  [[nodiscard]] ImVec2 to_screen(BoardPoint point) const {
    const MazeScale::Pixel pixel = scale_.point_px(point);
    return {top_left_.x + static_cast<float>(pixel.x), top_left_.y + static_cast<float>(pixel.y)};
  }

  [[nodiscard]] float length_px(double length_mm) const { return static_cast<float>(scale_.length_px(length_mm)); }

  [[nodiscard]] CellBox cell_box(Cell cell) const {
    const BoardPoint centre = scene_.maze.cell_centre_mm(cell);
    const double half_cell_mm = scene_.maze.cell_size_mm() / 2.0;
    return {to_screen({centre.x_mm - half_cell_mm, centre.y_mm + half_cell_mm}),
            to_screen({centre.x_mm + half_cell_mm, centre.y_mm - half_cell_mm})};
  }

  void draw_start_cell() const {
    const std::optional<Cell> start = scene_.maze.start_cell();
    if (!start || !is_in_maze(scene_.maze, *start)) {
      return;
    }
    const CellBox box = cell_box(*start);
    draw_list_.AddRectFilled(box.top_left, box.bottom_right, kStartCellColor);
  }

  // A wall is a filled box that is half a wall longer at each end, so that corners are closed.
  void draw_walls() const {
    const float half_width_px =
        std::max(theme::scaled(kMinLineWidthPx), length_px(scene_.maze.wall_thickness_mm())) / 2.0F;
    for (const WallLine& wall : scene_.walls) {
      const ImVec2 start = to_screen(wall.start);
      const ImVec2 end = to_screen(wall.end);
      draw_list_.AddRectFilled({std::min(start.x, end.x) - half_width_px, std::min(start.y, end.y) - half_width_px},
                               {std::max(start.x, end.x) + half_width_px, std::max(start.y, end.y) + half_width_px},
                               wall.is_hit ? kWallHitColor : kWallColor);
    }
  }

  void draw_path() const {
    std::vector<ImVec2> points;
    for (const BoardPoint& point : scene_.path) {
      points.push_back(to_screen(point));
    }
    if (!points.empty()) {
      draw_list_.AddPolyline(points.data(), static_cast<int>(points.size()), kPathLineColor,
                             theme::scaled(kPathWidthPx + 2.0F * kPathLinePx));
      draw_list_.AddPolyline(points.data(), static_cast<int>(points.size()), kPathColor, theme::scaled(kPathWidthPx));
    }
  }

  void draw_ball() const {
    if (!scene_.ball) {
      return;
    }
    const ImVec2 centre = to_screen(scene_.ball->centre);
    const float radius_px = length_px(scene_.maze.ball_diameter_mm() / 2.0);
    if (scene_.ball->is_live) {
      draw_list_.AddCircleFilled(centre, radius_px, kBallColor);
      draw_list_.AddCircle(centre, radius_px, kBallLineColor, 0, theme::scaled(kBallLineWidthPx));
    } else {
      draw_list_.AddCircle(centre, radius_px, kLostBallColor, 0, theme::scaled(kBallLineWidthPx));
    }
  }

  const MazeScene& scene_;
  MazeScale scale_;
  ImVec2 top_left_;
  ImDrawList& draw_list_;
};

// A short text in the corner of the picture.
void draw_note(ImVec2 top_left, const char* text) {
  ImGui::GetWindowDrawList()->AddText(
      {top_left.x + theme::scaled(kNoteMarginPx), top_left.y + theme::scaled(kNoteMarginPx)}, kNoteColor, text);
}

std::string target_text(const std::optional<Cell>& target) {
  if (!target) {
    return "Target: exit marker";
  }
  return "Target: cell " + std::to_string(target->row) + "," + std::to_string(target->col);
}

}  // namespace

MazeView::MazeView(Bus& bus, CommandSender& sender, UiLog& ui_log)
    : bus_(bus), sender_(sender), ui_log_(ui_log), redraw_timer_(maze_view_rate_hz()) {
  subscriptions_.push_back(bus.subscribe<msg::GameState>(
      [this](const Delivered<msg::GameState>& m) { game_state_ = m.message.state; }));
  subscriptions_.push_back(bus.subscribe<msg::VisionMaze>(
      [this](const Delivered<msg::VisionMaze>& m) { on_maze(m); }, ReplayMessages::Accept));
  subscriptions_.push_back(bus.subscribe<msg::PlanDistanceMap>(
      [this](const Delivered<msg::PlanDistanceMap>& m) { on_distance_map(m); }, ReplayMessages::Accept));
  subscriptions_.push_back(bus.subscribe<msg::PlanRoute>(
      [this](const Delivered<msg::PlanRoute>& m) {
        inputs_.route = m.message;
        inputs_.route_freshness.mark(m.envelope.timestamp_s);
      },
      ReplayMessages::Accept));
  subscriptions_.push_back(bus.subscribe<msg::VisionEditState>(
      [this](const Delivered<msg::VisionEditState>& m) {
        inputs_.edit_state = m.message.state;
        inputs_.edit_state_freshness.mark(m.envelope.timestamp_s);
      },
      ReplayMessages::Accept));
  subscriptions_.push_back(bus.subscribe<msg::VisionBall>(
      [this](const Delivered<msg::VisionBall>& m) { on_ball(m); }, ReplayMessages::Accept));
  subscriptions_.push_back(bus.subscribe<msg::VisionEvent>(
      [this](const Delivered<msg::VisionEvent>& m) { on_event(m.message); }, ReplayMessages::Accept));
}

MazeView::~MazeView() {
  for (const SubscriptionId subscription : subscriptions_) {
    bus_.unsubscribe(subscription);
  }
}

void MazeView::on_maze(const Delivered<msg::VisionMaze>& maze) {
  const bool is_same_maze = inputs_.maze && inputs_.maze->maze_id() == maze.message.maze_id;
  if (!is_same_maze) {
    has_sent_target_ = false;  // the answer under the maze was about a cell of the old one
  }
  inputs_.maze = read_maze(maze.message);
  inputs_.target_cell = maze.message.target_cell;
  inputs_.wall_hits.clear();
  is_maze_replayed_ = maze.envelope.writer == kReplayWriter;
  redraw_timer_.renew_now();  // a click must never meet the cells of the maze before
}

void MazeView::on_distance_map(const Delivered<msg::PlanDistanceMap>& map) { inputs_.distance_map = map.message; }

void MazeView::on_ball(const Delivered<msg::VisionBall>& ball) {
  inputs_.ball = ball.message;
  inputs_.ball_freshness.mark(ball.envelope.timestamp_s);
}

void MazeView::on_event(const msg::VisionEvent& event) {
  const bool is_wall_hit = event.kind == msg::EventKind::kWallHit && event.wall_side.has_value();
  if (!is_wall_hit || !inputs_.maze || !is_in_maze(*inputs_.maze, event.cell)) {
    return;
  }
  std::vector<WallHit>& hits = inputs_.wall_hits;
  if (hits.size() == kMaxWallHits) {
    hits.erase(hits.begin());
  }
  hits.push_back(WallHit{event.cell, *event.wall_side, now_s() + kWallHitShownS});
}

bool MazeView::can_select_target() const {
  return game_state_ && is_command_allowed(msg::Command::kSetTarget, *game_state_) && inputs_.maze &&
         !is_maze_replayed_;
}

void MazeView::select_target(int row, int col) {
  const Cell cell{row, col};
  if (!can_select_target() || !is_in_maze(*inputs_.maze, cell)) {
    return;
  }
  ui_log_.log_click(msg::to_string(msg::Command::kSetTarget));  // before the command is sent, as the buttons do
  msg::CsCommand command;
  command.cmd = msg::Command::kSetTarget;
  command.target_cell = cell;
  last_request_id_ = sender_.send_command(std::move(command));
  has_sent_target_ = true;
}

std::string MazeView::status_line() const {
  if (!inputs_.maze) {
    return {};
  }
  std::string line = target_text(inputs_.target_cell);
  if (has_sent_target_) {
    line += kStatusSeparator + sender_.command_status(msg::Command::kSetTarget, last_request_id_);
  } else if (can_select_target()) {
    line += std::string(kStatusSeparator) + kSelectHint;
  }
  return line;
}

const std::optional<MazeScene>& MazeView::scene() const { return scene_; }

void MazeView::renew_scene() {
  const double at_s = now_s();
  if (redraw_timer_.is_due(at_s)) {
    scene_ = build_maze_scene(inputs_, at_s);
  }
}

void MazeView::draw() {
  renew_scene();
  const ImVec2 top_left = ImGui::GetCursorScreenPos();
  ImVec2 size = ImGui::GetContentRegionAvail();
  size.y -= ImGui::GetTextLineHeightWithSpacing();  // room for the status line
  if (size.x <= 0.0F || size.y <= 0.0F) {
    return;
  }
  const bool is_clicked = ImGui::InvisibleButton(kCanvasId, size);
  const bool is_hovered = ImGui::IsItemHovered();
  ImDrawList& draw_list = *ImGui::GetWindowDrawList();
  const ImVec2 bottom_right{top_left.x + size.x, top_left.y + size.y};
  draw_list.AddRectFilled(top_left, bottom_right, kBackgroundColor);
  if (!scene_) {
    draw_note(top_left, kNoMazeText);
    return;
  }

  const MazePainter painter(*scene_, top_left, size);
  draw_list.PushClipRect(top_left, bottom_right, true);  // the ball may be reported outside the maze
  painter.draw();
  const ImGuiIO& io = ImGui::GetIO();
  const std::optional<Cell> cell = is_hovered && can_select_target() ? painter.cell_at(io.MousePos) : std::nullopt;
  if (cell) {
    painter.draw_cell_frame(*cell);
  }
  if (scene_->has_no_path) {
    draw_note(top_left, scene_->target_cell ? kNoPathToTargetText : kNoPathToExitText);
  }
  draw_list.PopClipRect();

  // Pressed on one cell and released on another is not a choice.
  if (cell && is_clicked && painter.cell_at(io.MouseClickedPos[ImGuiMouseButton_Left]) == cell) {
    select_target(cell->row, cell->col);
  }
  ImGui::TextUnformatted(status_line().c_str());
}

}  // namespace ondos::control_station
