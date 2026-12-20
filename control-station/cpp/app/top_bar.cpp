#include "app/top_bar.h"

#include <imgui.h>

#include <chrono>
#include <cmath>
#include <string_view>

#include "ondos/generated/topics.h"

namespace ondos::control_station {
namespace {

constexpr char kEStopLabel[] = "E-STOP";
constexpr std::string_view kEStopCommand = "e_stop";
constexpr char kNoGameStateText[] = "No game state";
constexpr int kSecondsPerMinute = 60;

// The E-stop is red in every state; a banner is a warning in amber.
constexpr ImVec4 kEStopColor{0.80F, 0.10F, 0.10F, 1.00F};
constexpr ImVec4 kEStopHoveredColor{0.95F, 0.20F, 0.20F, 1.00F};
constexpr ImVec4 kEStopActiveColor{0.65F, 0.05F, 0.05F, 1.00F};
constexpr ImVec4 kBannerColor{1.00F, 0.70F, 0.20F, 1.00F};

// The E-stop's window is just the button: no frame, no padding, no background, never moved, docked or saved.
constexpr ImGuiWindowFlags kEStopWindowFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                               ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking |
                                               ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoBackground |
                                               ImGuiWindowFlags_AlwaysAutoResize;
constexpr ImVec2 kNoSpace{0.0F, 0.0F};
constexpr int kEStopWindowStyleVars = 3;  // padding, border, minimum size

struct BannerInfo {
  std::string_view name;  // the banner's kind in the UI log (E-T4)
  std::string_view text;  // E.8
};

// In the order of enum Banner.
constexpr std::array<BannerInfo, kBannerCount> kBanners{{
    {"bus_not_connected", "Bus not connected"},
    {"no_game_manager", "No GameManager"},
    {"platform_not_connected", "Platform not connected"},
    {"maze_change", "Maze change"},
    {"ball_not_visible", "Ball not visible"},
    {"e_stop_not_confirmed", "E-stop not confirmed: use the E-stop button"},
    {"replay", "Replay"},
}};

const BannerInfo& info_of(Banner kind) { return kBanners[static_cast<std::size_t>(kind)]; }

// "5" -> "05"; more digits stay as they are.
std::string two_digits(long long value) {
  const std::string text = std::to_string(value);
  return text.size() < 2 ? "0" + text : text;
}

// The size ImGui::Button gives the E-stop, so the strip can keep its place before the button is drawn.
ImVec2 e_stop_size() {
  const ImVec2 text = ImGui::CalcTextSize(kEStopLabel);
  const ImVec2 padding = ImGui::GetStyle().FramePadding;
  return {text.x + padding.x + padding.x, text.y + padding.y + padding.y};  // padding on both sides
}

}  // namespace

std::string format_elapsed(double elapsed_s) {
  const auto whole_s = static_cast<long long>(std::floor(elapsed_s));
  return two_digits(whole_s / kSecondsPerMinute) + ":" + two_digits(whole_s % kSecondsPerMinute);
}

TopBar::TopBar(EventLoop& loop, Bus& bus, CommandSender& sender, UiLog& ui_log)
    : loop_(loop), bus_(bus), sender_(sender), ui_log_(ui_log), state_text_(kNoGameStateText) {
  subscriptions_.push_back(
      bus.subscribe<msg::GameState>([this](const Delivered<msg::GameState>& m) { on_game_state(m.message); }));
  subscriptions_.push_back(bus.subscribe<msg::VisionBall>(
      [this](const Delivered<msg::VisionBall>& m) { on_ball(m.message); }, ReplayMessages::Accept));
  subscriptions_.push_back(bus.subscribe<msg::VisionEditState>(
      [this](const Delivered<msg::VisionEditState>& m) { on_edit_state(m.message); }, ReplayMessages::Accept));
  // Replayed platform/state is dropped by the bus: a replayed is_e_stop must never confirm a real E-stop (#91).
  subscriptions_.push_back(bus.subscribe<msg::PlatformState>(
      [this](const Delivered<msg::PlatformState>& m) { on_platform_state(m.message); }));
}

TopBar::~TopBar() {
  cancel_e_stop_timer();
  for (const SubscriptionId subscription : subscriptions_) {
    bus_.unsubscribe(subscription);
  }
}

void TopBar::on_game_state(const msg::GameState& msg) {
  current_state_ = msg.state;
  state_text_ = std::string(msg::to_string(msg.state)) + " · " + std::string(msg::to_string(msg.mode)) + " · " +
                format_elapsed(msg.elapsed_s);
  if (msg.state != msg::State::kPlaying) {
    set_banner(Banner::kBallNotVisible, false);
  }
}

void TopBar::on_ball(const msg::VisionBall& msg) {
  set_banner(Banner::kBallNotVisible, current_state_ == msg::State::kPlaying && !msg.is_visible);
}

void TopBar::set_banner(Banner kind, bool is_on) {
  banners_[static_cast<std::size_t>(kind)] = is_on;
  ui_log_.log_banner(info_of(kind).name, is_on);  // test E-T4
  if (kind == Banner::kBusNotConnected) {
    is_e_stop_enabled_ = !is_on;
    ui_log_.log_buttons(ButtonPanel::kTopBar,
                        is_e_stop_enabled_ ? std::vector<std::string>{std::string(kEStopCommand)}
                                           : std::vector<std::string>{});
  }
}

void TopBar::send_e_stop() {
  cancel_e_stop_timer();
  msg::CsCommand command;
  command.cmd = msg::Command::kEStop;
  e_stop_request_id_ = sender_.send_command(command);
  if (!e_stop_request_id_) {
    // The command never left the app, so the operator has to use the physical button now.
    set_banner(Banner::kEStopNotConfirmed, true);
    return;
  }
  e_stop_timer_ = loop_.call_after(std::chrono::milliseconds(constants::kEStopConfirmTimeoutMs), [this] {
    e_stop_timer_.reset();
    set_banner(Banner::kEStopNotConfirmed, true);
  });
}

void TopBar::draw() {
  draw_state_row();
  draw_banner_row();
}

void TopBar::draw_e_stop() {
  ImGui::SetNextWindowPos(e_stop_place_);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, kNoSpace);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0F);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, kNoSpace);  // no clickable empty space around the button
  const bool is_visible = ImGui::Begin(kEStopWindow, nullptr, kEStopWindowFlags);
  ImGui::PopStyleVar(kEStopWindowStyleVars);
  if (is_visible && draw_e_stop_button()) {
    ui_log_.log_click(kEStopCommand);  // test E-T3: the click time, before the command is sent
    send_e_stop();
  }
  ImGui::End();  // Begin needs End() whatever it returned
}

std::vector<std::string> TopBar::controls() const { return {kEStopLabel}; }

bool TopBar::is_banner_on(Banner kind) const { return banners_[static_cast<std::size_t>(kind)]; }

bool TopBar::is_e_stop_enabled() const { return is_e_stop_enabled_; }

const std::string& TopBar::state_text() const { return state_text_; }

void TopBar::on_edit_state(const msg::VisionEditState& msg) {
  maze_change_reason_ = msg.reason ? std::string(msg::to_string(*msg.reason)) : std::string();
  set_banner(Banner::kMazeChange, msg.state != msg::EditState::kClear);
}

void TopBar::on_platform_state(const msg::PlatformState& msg) {
  if (!msg.is_e_stop) {
    return;
  }
  cancel_e_stop_timer();
  set_banner(Banner::kEStopNotConfirmed, false);
}

void TopBar::cancel_e_stop_timer() {
  if (e_stop_timer_) {
    loop_.cancel(*e_stop_timer_);
    e_stop_timer_.reset();
  }
}

std::string TopBar::banner_text(Banner kind) const {
  const std::string text(info_of(kind).text);
  if (kind == Banner::kMazeChange && !maze_change_reason_.empty()) {
    return text + ": " + maze_change_reason_;
  }
  return text;
}

bool TopBar::draw_e_stop_button() const {
  ImGui::BeginDisabled(!is_e_stop_enabled_);
  ImGui::PushStyleColor(ImGuiCol_Button, kEStopColor);
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, kEStopHoveredColor);
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, kEStopActiveColor);
  const bool is_released = ImGui::Button(kEStopLabel);
  // While a menu or a list is open, ImGui gives a click outside it only to closing it, and the button under the mouse
  // never sees it. The E-stop takes that first click too (E-R2). Disabled, it is never hovered.
  const bool is_clicked_past_popup = ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGui::IsItemHovered() &&
                                     ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByPopup);
  ImGui::PopStyleColor(3);
  ImGui::EndDisabled();
  return is_released || is_clicked_past_popup;
}

void TopBar::draw_state_row() {
  ImGui::AlignTextToFramePadding();  // the state text lines up with the button, as it did next to it
  e_stop_place_ = ImGui::GetCursorScreenPos();
  ImGui::Dummy(e_stop_size());  // draw_e_stop() draws the button here
  ImGui::SameLine();
  ImGui::TextUnformatted(state_text_.c_str());
  if (!e_stop_request_id_) {
    return;
  }
  if (const TrackedRequest* request = sender_.tracker().find(*e_stop_request_id_)) {
    ImGui::SameLine();
    ImGui::TextUnformatted(("E-stop: " + describe(*request)).c_str());
  }
}

void TopBar::draw_banner_row() {
  ImGui::PushStyleColor(ImGuiCol_Text, kBannerColor);
  bool is_first = true;
  for (std::size_t index = 0; index < kBannerCount; ++index) {
    if (!banners_[index]) {
      continue;
    }
    if (!is_first) {
      ImGui::SameLine();
    }
    is_first = false;
    ImGui::TextUnformatted(banner_text(static_cast<Banner>(index)).c_str());
  }
  ImGui::PopStyleColor();
}

}  // namespace ondos::control_station
