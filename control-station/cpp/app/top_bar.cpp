#include "app/top_bar.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <string_view>

#include "app/theme.h"
#include "app/widgets.h"
#include "ondos/generated/topics.h"

namespace ondos::control_station {
namespace {

constexpr char kEStopLabel[] = "E-STOP";
constexpr std::string_view kEStopCommand = "e_stop";
constexpr char kNoGameStateText[] = "No game state";
constexpr int kSecondsPerMinute = 60;

constexpr char kNoGameTime[] = "--:--";
constexpr char kNoGameStateCardText[] = "no game state";
constexpr char kNoWarningsText[] = "No warnings";
constexpr char kNoMazeText[] = "No maze";
constexpr char kDistanceUnknownText[] = "Distance unknown";
constexpr char kWarningCardId[] = "##warning_card";
constexpr char kWarningDetailsPopup[] = "##warning_details";
constexpr float kPercentMax = 100.0F;

// The places of Arif's prototype (main.cpp of ui-design-prototype.zip), in pixels from a card's top left corner.
// Card widths; the warning card takes what is left.
constexpr float kStateCardWidth = 410.0F;
constexpr float kProgressCardWidth = 400.0F;
constexpr float kEStopCardWidth = 310.0F;
// Below this window width the progress card moves to the top of the Game panel.
constexpr float kProgressInTopBarMinWidth = 1600.0F;
// The time and state card.
constexpr ImVec2 kClockPlace{24.0F, (kTopBarHeight - theme::kClockSize) / 2.0F};
constexpr ImVec2 kStateIconPlace{244.0F, 34.0F};
constexpr float kStateIconSize = 22.0F;
constexpr ImVec2 kStatePlace{274.0F, 28.0F};
constexpr ImVec2 kModePlace{244.0F, 62.0F};
constexpr ImVec2 kNoStatePlace{244.0F, (kTopBarHeight - theme::kBodySize) / 2.0F};
// The progress card.
constexpr ImVec2 kPercentPlace{25.0F, 24.0F};
constexpr float kDistanceRight = 375.0F;
constexpr float kDistanceTop = 34.0F;
constexpr ImVec2 kBarMin{25.0F, 66.0F};
constexpr ImVec2 kBarMax{375.0F, 88.0F};
// The warning card. Its text stays inside it (review of #419): it takes the largest of these sizes at which it fits
// on one line, otherwise the smallest one, wrapped; and it is clipped to the card.
constexpr float kCardTextInset = 25.0F;  // between the card's left and right border and its text
constexpr float kWarningIconSize = 25.0F;
constexpr float kWarningTextLeft = 60.0F;
constexpr std::array<float, 4> kWarningSizes{theme::kStateSize, 24.0F, theme::kHeadingSize, theme::kBodySize};
constexpr std::array<float, 3> kReplySizes{theme::kBodySize, 16.0F, 14.0F};  // the E-stop's reply under a warning
constexpr float kMoreGap = 12.0F;  // between the warning and "+N more"
constexpr float kLineGap = 6.0F;   // between the warning and the E-stop's reply
constexpr ImVec2 kNoWarningsPlace{kCardTextInset, (kTopBarHeight - theme::kBodySize) / 2.0F};
// The progress row at the top of the Game panel.
constexpr float kPanelBarHeight = 14.0F;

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

// The warning card shows the first banner that is on: the E-stop warning first, because the operator must act on it.
constexpr std::array<Banner, kBannerCount> kBannerPriority{
    Banner::kEStopNotConfirmed, Banner::kBusNotConnected, Banner::kNoGameManager, Banner::kPlatformNotConnected,
    Banner::kMazeChange,        Banner::kBallNotVisible,  Banner::kReplay,
};

const BannerInfo& info_of(Banner kind) { return kBanners[static_cast<std::size_t>(kind)]; }

// "5" -> "05"; more digits stay as they are.
std::string two_digits(long long value) {
  const std::string text = std::to_string(value);
  return text.size() < 2 ? "0" + text : text;
}

// The size of a text in a font and size.
ImVec2 text_size(ImFont* font, float size, const std::string& text) {
  const theme::FontScope scope(font, size);
  return ImGui::CalcTextSize(text.c_str());
}

// Draws a text with its top left at pos.
void draw_text(ImDrawList* draw_list, ImVec2 pos, ImFont* font, float size, const ImVec4& color,
               const std::string& text) {
  const theme::FontScope scope(font, size);
  draw_list->AddText(ImGui::GetFont(), ImGui::GetFontSize(), pos, color_of(color), text.c_str());
}

// A text fitted to a width: the largest of the sizes at which it fits on one line, otherwise the last size, wrapped.
struct FittedText {
  ImFont* font = nullptr;
  float size = 0.0F;
  float wrap_width = 0.0F;  // 0: one line
  ImVec2 extent;            // the width and height it takes
};

template <std::size_t kCount>
FittedText fit_text(ImFont* font, const std::array<float, kCount>& sizes, float width, const std::string& text) {
  FittedText fitted;
  fitted.font = font;
  for (const float size : sizes) {
    fitted.size = size;
    fitted.extent = text_size(font, size, text);
    if (fitted.extent.x <= width) {
      return fitted;
    }
  }
  fitted.wrap_width = std::max(width, 1.0F);
  const theme::FontScope scope(font, fitted.size);
  fitted.extent = ImGui::CalcTextSize(text.c_str(), nullptr, false, fitted.wrap_width);
  return fitted;
}

void draw_fitted(ImDrawList* draw_list, ImVec2 pos, const FittedText& fitted, const ImVec4& color,
                 const std::string& text) {
  const theme::FontScope scope(fitted.font, fitted.size);
  draw_list->AddText(ImGui::GetFont(), ImGui::GetFontSize(), pos, color_of(color), text.c_str(), nullptr,
                     fitted.wrap_width);
}

double percent_of(const std::optional<msg::GameState>& state) {
  return state ? std::clamp(state->progress_pct, 0.0, static_cast<double>(kPercentMax)) : 0.0;
}

// A white bar, filled dark to percent, with a dark line around it.
void draw_progress_bar(ImDrawList* draw_list, ImVec2 min, ImVec2 max, double percent) {
  draw_list->AddRectFilled(min, max, color_of(theme::kWhite));
  const float filled = (max.x - min.x) * static_cast<float>(percent) / kPercentMax;
  draw_list->AddRectFilled(min, {min.x + filled, max.y}, color_of(theme::kInk));
  draw_frame(draw_list, min, max, color_of(theme::kInk), theme::kButtonLine);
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
  game_state_ = msg;
  state_text_ = std::string(msg::to_string(msg.state)) + " · " + std::string(msg::to_string(msg.mode)) + " · " +
                format_elapsed(msg.elapsed_s);
  if (msg.state != msg::State::kPlaying) {
    set_banner(Banner::kBallNotVisible, false);
  }
}

void TopBar::on_ball(const msg::VisionBall& msg) {
  const bool is_playing = game_state_ && game_state_->state == msg::State::kPlaying;
  set_banner(Banner::kBallNotVisible, is_playing && !msg.is_visible);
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
  const ImVec2 origin = ImGui::GetCursorScreenPos();
  const float width = ImGui::GetContentRegionAvail().x;
  const float top = origin.y;
  const float bottom = origin.y + kTopBarHeight;
  is_progress_in_top_bar_ = ImGui::GetMainViewport()->Size.x >= kProgressInTopBarMinWidth;

  float left = origin.x;
  draw_state_card({left, top}, {left + kStateCardWidth, bottom});
  left += kStateCardWidth + theme::kGap;
  if (is_progress_in_top_bar_) {
    draw_progress_card({left, top}, {left + kProgressCardWidth, bottom});
    left += kProgressCardWidth + theme::kGap;
  }
  const float e_stop_left = std::max(left, origin.x + width - kEStopCardWidth);
  e_stop_place_ = {e_stop_left, top};
  e_stop_size_ = {kEStopCardWidth, kTopBarHeight};
  draw_warning_card({left, top}, {std::max(left, e_stop_left - theme::kGap), bottom});

  // The cards were drawn at fixed places; this item gives the strip its size.
  ImGui::SetCursorScreenPos(origin);
  ImGui::Dummy(ImVec2(width, kTopBarHeight));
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

// One row as in the prototype: the percentage, the distance, and a thin bar under them.
void TopBar::draw_progress_in_panel() const {
  {
    const theme::FontScope heading(theme::fonts().black, theme::kHeadingSize);
    ImGui::TextUnformatted((std::to_string(std::lround(percent_of(game_state_))) + "%").c_str());
  }
  ImGui::SameLine();
  ImGui::TextUnformatted(progress_text().c_str());
  const ImVec2 origin = ImGui::GetCursorScreenPos();
  const float width = ImGui::GetContentRegionAvail().x;
  draw_progress_bar(ImGui::GetWindowDrawList(), origin, {origin.x + width, origin.y + kPanelBarHeight},
                    percent_of(game_state_));
  ImGui::Dummy(ImVec2(width, kPanelBarHeight));
}

bool TopBar::is_progress_in_top_bar() const { return is_progress_in_top_bar_; }

std::vector<std::string> TopBar::controls() const { return {kEStopLabel}; }

bool TopBar::is_banner_on(Banner kind) const { return banners_[static_cast<std::size_t>(kind)]; }

bool TopBar::is_e_stop_enabled() const { return is_e_stop_enabled_; }

const std::string& TopBar::state_text() const { return state_text_; }

std::string TopBar::progress_text() const {
  if (!game_state_) {
    return {};
  }
  if (!game_state_->maze_id) {
    return kNoMazeText;
  }
  if (!game_state_->distance_to_exit_cells) {
    return kDistanceUnknownText;
  }
  const int cells = *game_state_->distance_to_exit_cells;
  return std::to_string(cells) + (cells == 1 ? " cell" : " cells") + " to the exit";
}

std::vector<std::string> TopBar::warning_texts() const {
  std::vector<std::string> texts;
  for (const Banner kind : kBannerPriority) {
    if (is_banner_on(kind)) {
      texts.push_back(banner_text(kind));
    }
  }
  return texts;
}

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

std::string TopBar::e_stop_reply_text() const {
  if (!e_stop_request_id_) {
    return {};
  }
  const TrackedRequest* request = sender_.tracker().find(*e_stop_request_id_);
  return request == nullptr ? std::string() : "E-stop: " + describe(*request);
}

// Blue: the game time large on the left; the state with its icon and the mode on the right.
void TopBar::draw_state_card(ImVec2 min, ImVec2 max) const {
  ImDrawList* draw_list = ImGui::GetWindowDrawList();
  draw_card(draw_list, min, max, theme::kBlue);
  const theme::Fonts& fonts = theme::fonts();
  const std::string time = game_state_ ? format_elapsed(game_state_->elapsed_s) : kNoGameTime;
  draw_text(draw_list, add(min, kClockPlace), fonts.black, theme::kClockSize, theme::kWhite, time);
  if (!game_state_) {
    draw_text(draw_list, add(min, kNoStatePlace), fonts.body, theme::kBodySize, theme::kWhite, kNoGameStateCardText);
    return;
  }
  draw_icon(draw_list, state_icon(game_state_->state), add(min, kStateIconPlace), kStateIconSize,
            color_of(theme::kWhite), color_of(theme::kBlue));
  draw_text(draw_list, add(min, kStatePlace), fonts.black, theme::kStateSize, theme::kWhite,
            std::string(msg::to_string(game_state_->state)));
  draw_text(draw_list, add(min, kModePlace), fonts.body, theme::kBodySize, theme::kWhite,
            "mode: " + std::string(msg::to_string(game_state_->mode)));
}

// Yellow: the percentage and the distance in words above a bar (game/state progress_pct, distance_to_exit_cells).
void TopBar::draw_progress_card(ImVec2 min, ImVec2 max) const {
  ImDrawList* draw_list = ImGui::GetWindowDrawList();
  draw_card(draw_list, min, max, theme::kYellow);
  const theme::Fonts& fonts = theme::fonts();
  const double percent = percent_of(game_state_);
  draw_text(draw_list, add(min, kPercentPlace), fonts.black, theme::kStateSize, theme::kInk,
            std::to_string(std::lround(percent)) + "%");
  const std::string words = progress_text();
  const float words_width = text_size(fonts.body, theme::kBodySize, words).x;
  draw_text(draw_list, {min.x + kDistanceRight - words_width, min.y + kDistanceTop}, fonts.body, theme::kBodySize,
            theme::kInk, words);
  draw_progress_bar(draw_list, add(min, kBarMin), add(min, kBarMax), percent);
}

// Dark with the most urgent banner while any is on, "+N more" when there are several, and the E-stop's reply under
// it (as in #405, where both were shown). White with the E-stop's reply alone, or "No warnings" in grey. A click
// shows every banner and the E-stop's reply in a pop-up ("details in pop-ups", #327).
void TopBar::draw_warning_card(ImVec2 min, ImVec2 max) const {
  const float width = max.x - min.x;
  if (width <= 0.0F) {
    return;
  }
  const float height = max.y - min.y;
  ImDrawList* draw_list = ImGui::GetWindowDrawList();
  const theme::Fonts& fonts = theme::fonts();
  const std::vector<std::string> warnings = warning_texts();
  const std::string reply = e_stop_reply_text();
  const float right = max.x - kCardTextInset;
  draw_card(draw_list, min, max, warnings.empty() ? theme::kWhite : theme::kInk);
  draw_list->PushClipRect({min.x + theme::kLine, min.y + theme::kLine}, {max.x - theme::kLine, max.y - theme::kLine},
                          true);
  if (!warnings.empty()) {
    const float text_left = min.x + kWarningTextLeft;
    const std::string more = warnings.size() > 1 ? "+" + std::to_string(warnings.size() - 1) + " more" : "";
    const float more_width = more.empty() ? 0.0F : text_size(fonts.black, theme::kHeadingSize, more).x + kMoreGap;
    const FittedText warning = fit_text(fonts.black, kWarningSizes, right - more_width - text_left, warnings.front());
    const FittedText reply_line = fit_text(fonts.body, kReplySizes, right - text_left, reply);
    const float block = warning.extent.y + (reply.empty() ? 0.0F : kLineGap + reply_line.extent.y);
    const float top = min.y + std::max(theme::kLine, (height - block) / 2.0F);
    // The icon and "+N more" are centred on the warning's first line.
    draw_icon(draw_list, Icon::kWarning,
              {min.x + kCardTextInset, top + std::ceil((warning.size - kWarningIconSize) / 2.0F)}, kWarningIconSize,
              color_of(theme::kYellow), color_of(theme::kInk));
    draw_fitted(draw_list, {text_left, top}, warning, theme::kYellow, warnings.front());
    if (!more.empty()) {
      draw_text(draw_list, {right - more_width + kMoreGap, top + (warning.size - theme::kHeadingSize) / 2.0F},
                fonts.black, theme::kHeadingSize, theme::kYellow, more);
    }
    if (!reply.empty()) {
      draw_fitted(draw_list, {text_left, top + warning.extent.y + kLineGap}, reply_line, theme::kWhite, reply);
    }
  } else if (!reply.empty()) {
    const float text_left = min.x + kCardTextInset;
    const FittedText reply_text = fit_text(fonts.black, kWarningSizes, right - text_left, reply);
    draw_fitted(draw_list, {text_left, min.y + std::max(theme::kLine, (height - reply_text.extent.y) / 2.0F)},
                reply_text, theme::kInk, reply);
  } else {
    draw_text(draw_list, add(min, kNoWarningsPlace), fonts.body, theme::kBodySize, theme::kMuted, kNoWarningsText);
  }
  draw_list->PopClipRect();

  ImGui::SetCursorScreenPos(min);
  if (ImGui::InvisibleButton(kWarningCardId, ImVec2(width, height)) && (!warnings.empty() || !reply.empty())) {
    ImGui::OpenPopup(kWarningDetailsPopup);
  }
  draw_warning_details({min.x, max.y});
}

void TopBar::draw_warning_details(ImVec2 top_left) const {
  ImGui::SetNextWindowPos(top_left);
  if (!ImGui::BeginPopup(kWarningDetailsPopup)) {
    return;
  }
  const std::vector<std::string> warnings = warning_texts();
  for (const std::string& warning : warnings) {
    status_icon(StatusLevel::kWarning);
    ImGui::TextUnformatted(warning.c_str());
  }
  const std::string reply = e_stop_reply_text();
  if (!reply.empty()) {
    ImGui::TextUnformatted(reply.c_str());
  }
  if (warnings.empty() && reply.empty()) {
    ImGui::TextUnformatted(kNoWarningsText);
  }
  ImGui::EndPopup();
}

bool TopBar::draw_e_stop_button() const {
  const theme::FontScope font(theme::fonts().black, theme::kEStopSize);
  ImGui::BeginDisabled(!is_e_stop_enabled_);
  ImGui::PushStyleColor(ImGuiCol_Button, theme::kRed);
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, theme::kRedHovered);
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, theme::kRedActive);
  ImGui::PushStyleColor(ImGuiCol_Text, theme::kWhite);
  ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0F);  // draw_frame draws the card's thicker line
  const bool is_released = ImGui::Button(kEStopLabel, e_stop_size_);
  // While a menu or a list is open, ImGui gives a click outside it only to closing it, and the button under the mouse
  // never sees it. The E-stop takes that first click too (E-R2). Disabled, it is never hovered.
  const bool is_clicked_past_popup = ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGui::IsItemHovered() &&
                                     ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByPopup);
  draw_frame(ImGui::GetWindowDrawList(), ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), color_of(theme::kInk),
             theme::kLine);
  ImGui::PopStyleVar();
  ImGui::PopStyleColor(4);
  ImGui::EndDisabled();
  return is_released || is_clicked_past_popup;
}

}  // namespace ondos::control_station
