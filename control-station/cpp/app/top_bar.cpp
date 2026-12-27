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

using theme::scaled;  // every size of the strip is at the screen's scale

namespace {

constexpr char kEStopLabel[] = "E-STOP";
constexpr std::string_view kEStopCommand = "e_stop";
constexpr char kNoGameStateText[] = "No game state";
constexpr int kSecondsPerMinute = 60;

constexpr char kNoGameTime[] = "--:--";
constexpr char kNoGameStateCardText[] = "no game state";
constexpr char kNoValueText[] = "-";
constexpr char kStateLabel[] = "STATE";
constexpr char kModeLabel[] = "MODE";
constexpr char kTimeLabel[] = "TIME";
constexpr char kProgressLabel[] = "PROGRESS";
constexpr char kNoWarningsText[] = "No warnings";
constexpr char kNoMazeText[] = "No maze";
constexpr char kDistanceUnknownText[] = "Distance unknown";
constexpr char kWarningCardId[] = "##warning_card";
constexpr char kWarningDetailsPopup[] = "##warning_details";
constexpr float kPercentMax = 100.0F;

// The strip of the redesign (#327), in pixels from its top. Each part is a small label over its value, with a thin
// line on its right.
constexpr float kLabelTop = 9.0F;
constexpr float kValueTop = 27.0F;
constexpr float kPartPadding = 20.0F;   // between a part's text and the lines on its sides
constexpr float kDividerInset = 14.0F;  // the lines between the parts stop this far from the strip's top and bottom
constexpr float kDividerWidth = 1.0F;
constexpr float kStateIconSize = 16.0F;
constexpr float kStateIconGap = 8.0F;
constexpr float kStatePartWidth = 150.0F;  // the state's text; the widest state, "finished", fits
constexpr float kModePartWidth = 70.0F;
constexpr float kTimePartWidth = 80.0F;
constexpr float kBarWidth = 150.0F;
constexpr float kBarHeight = 10.0F;
constexpr float kBarGap = 12.0F;  // between the bar, the percentage and the words
constexpr float kProgressWordsWidth = 175.0F;  // "12 cells to the exit", so the parts after it never move
// Below this window width the progress moves to the top of the Game panel.
constexpr float kProgressInTopBarMinWidth = 1600.0F;
// The warnings: a tag the height of the E-stop. Its text stays inside it (review of #419): it takes the largest of
// these sizes at which it fits on one line, otherwise the smallest one, wrapped; and it is clipped to the tag.
constexpr float kTagHeight = 40.0F;
constexpr float kTagInset = 14.0F;  // between the tag's border and its text
constexpr float kWarningIconSize = 18.0F;
constexpr float kWarningIconGap = 10.0F;
constexpr std::array<float, 3> kWarningSizes{theme::kStateSize, theme::kBodySize, 15.0F};
constexpr std::array<float, 3> kReplySizes{theme::kBodySize, 15.0F, 13.0F};  // the E-stop's reply after a warning
constexpr float kMoreGap = 12.0F;   // between the warning and "+N more"
constexpr float kReplyGap = 16.0F;  // between the tag and the E-stop's reply
constexpr float kEStopWidth = 200.0F;
constexpr float kEStopHeight = kTagHeight;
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

// A grey bar, filled in the accent to percent, with a line around it.
void draw_progress_bar(ImDrawList* draw_list, ImVec2 min, ImVec2 max, double percent) {
  draw_list->AddRectFilled(min, max, color_of(theme::kControl));
  const float filled = (max.x - min.x) * static_cast<float>(percent) / kPercentMax;
  draw_list->AddRectFilled(min, {min.x + filled, max.y}, color_of(theme::kAccent));
  draw_frame(draw_list, min, max, color_of(theme::kStroke), scaled(theme::kButtonLine));
}

// A part's small grey label, at the top of the strip.
void draw_label(ImDrawList* draw_list, float left, float top, const char* label) {
  draw_text(draw_list, {left, top + scaled(kLabelTop)}, theme::fonts().body, theme::kLabelSize, theme::kTextMuted,
            label);
}

// The thin line on the right of a part.
void draw_divider(ImDrawList* draw_list, float x, float top) {
  draw_list->AddRectFilled({x, top + scaled(kDividerInset)},
                           {x + scaled(kDividerWidth), top + scaled(kTopBarHeight) - scaled(kDividerInset)},
                           color_of(theme::kRule));
}

// A tag of the strip: fill and a thin border.
void draw_tag(ImDrawList* draw_list, ImVec2 min, ImVec2 max, const ImVec4& fill, const ImVec4& border) {
  draw_list->AddRectFilled(min, max, color_of(fill));
  draw_frame(draw_list, min, max, color_of(border), scaled(theme::kButtonLine));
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
  is_progress_in_top_bar_ = ImGui::GetMainViewport()->Size.x >= scaled(kProgressInTopBarMinWidth);

  float left = draw_state_parts(origin.x, top);
  if (is_progress_in_top_bar_) {
    left = draw_progress_part(left, top);
  }
  left += scaled(kPartPadding);
  const float tag_top = top + (scaled(kTopBarHeight) - scaled(kTagHeight)) / 2.0F;
  const float e_stop_left = std::max(left, origin.x + width - scaled(kEStopWidth));
  e_stop_place_ = {e_stop_left, tag_top};
  e_stop_size_ = {scaled(kEStopWidth), scaled(kEStopHeight)};
  draw_warnings({left, tag_top}, {std::max(left, e_stop_left - scaled(theme::kGap)), tag_top + scaled(kTagHeight)});

  // The parts were drawn at fixed places; this item gives the strip its size.
  ImGui::SetCursorScreenPos(origin);
  ImGui::Dummy(ImVec2(width, scaled(kTopBarHeight)));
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
    const theme::FontScope heading(theme::fonts().bold, theme::kHeadingSize);
    ImGui::TextUnformatted((std::to_string(std::lround(percent_of(game_state_))) + "%").c_str());
  }
  ImGui::SameLine();
  ImGui::TextUnformatted(progress_text().c_str());
  const ImVec2 origin = ImGui::GetCursorScreenPos();
  const float width = ImGui::GetContentRegionAvail().x;
  draw_progress_bar(ImGui::GetWindowDrawList(), origin, {origin.x + width, origin.y + scaled(kPanelBarHeight)},
                    percent_of(game_state_));
  ImGui::Dummy(ImVec2(width, scaled(kPanelBarHeight)));
}

float TopBar::progress_in_panel_height() {
  const float spacing = ImGui::GetStyle().ItemSpacing.y;
  return scaled(theme::kHeadingSize) + spacing + scaled(kPanelBarHeight) + spacing;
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

// The state with its icon, the mode and the game time, each under its label.
float TopBar::draw_state_parts(float left, float top) const {
  ImDrawList* draw_list = ImGui::GetWindowDrawList();
  const theme::Fonts& fonts = theme::fonts();
  const float value_top = top + scaled(kValueTop);
  draw_label(draw_list, left, top, kStateLabel);
  if (game_state_) {
    draw_icon(draw_list, state_icon(game_state_->state),
              {left, value_top + (scaled(theme::kStateSize) - scaled(kStateIconSize)) / 2.0F}, scaled(kStateIconSize),
              color_of(theme::kText), color_of(theme::kPage));
    draw_text(draw_list, {left + scaled(kStateIconSize) + scaled(kStateIconGap), value_top}, fonts.bold,
              theme::kStateSize, theme::kText, std::string(msg::to_string(game_state_->state)));
  } else {
    draw_text(draw_list, {left, value_top}, fonts.body, theme::kStateSize, theme::kTextMuted, kNoGameStateCardText);
  }
  float right = left + scaled(kStatePartWidth) + scaled(kPartPadding);
  draw_divider(draw_list, right, top);

  left = right + scaled(kPartPadding);
  draw_label(draw_list, left, top, kModeLabel);
  draw_text(draw_list, {left, value_top}, fonts.bold, theme::kStateSize, theme::kText,
            game_state_ ? std::string(msg::to_string(game_state_->mode)) : kNoValueText);
  right = left + scaled(kModePartWidth) + scaled(kPartPadding);
  draw_divider(draw_list, right, top);

  left = right + scaled(kPartPadding);
  draw_label(draw_list, left, top, kTimeLabel);
  draw_text(draw_list, {left, value_top}, fonts.mono, theme::kClockSize, theme::kText,
            game_state_ ? format_elapsed(game_state_->elapsed_s) : kNoGameTime);
  right = left + scaled(kTimePartWidth) + scaled(kPartPadding);
  draw_divider(draw_list, right, top);
  return right;
}

// The bar, the percentage and the distance in words (game/state progress_pct, distance_to_exit_cells).
float TopBar::draw_progress_part(float left, float top) const {
  ImDrawList* draw_list = ImGui::GetWindowDrawList();
  const theme::Fonts& fonts = theme::fonts();
  const float value_top = top + scaled(kValueTop);
  left += scaled(kPartPadding);
  draw_label(draw_list, left, top, kProgressLabel);
  const double percent = percent_of(game_state_);
  const float bar_top = value_top + (scaled(theme::kStateSize) - scaled(kBarHeight)) / 2.0F;
  draw_progress_bar(draw_list, {left, bar_top}, {left + scaled(kBarWidth), bar_top + scaled(kBarHeight)}, percent);
  float x = left + scaled(kBarWidth) + scaled(kBarGap);
  const std::string percent_text = std::to_string(std::lround(percent)) + "%";
  draw_text(draw_list, {x, value_top}, fonts.bold, theme::kStateSize, theme::kText, percent_text);
  x += text_size(fonts.bold, theme::kStateSize, "100%").x + scaled(kBarGap);
  draw_text(draw_list, {x, value_top + (scaled(theme::kStateSize) - scaled(theme::kBodySize)) / 2.0F}, fonts.body,
            theme::kBodySize, theme::kTextMuted, progress_text());
  const float right = x + scaled(kProgressWordsWidth) + scaled(kPartPadding);
  draw_divider(draw_list, right, top);
  return right;
}

// An amber tag with the most urgent banner while any is on, "+N more" when there are several, and the E-stop's reply
// after it (as in #405, where both were shown) if it fits there on one line. The E-stop's reply alone in a grey tag, or "No warnings" in grey. A
// click shows every banner and the E-stop's reply in a pop-up ("details in pop-ups", #327).
void TopBar::draw_warnings(ImVec2 min, ImVec2 max) const {
  const float width = max.x - min.x;
  if (width <= 0.0F) {
    return;
  }
  const float height = max.y - min.y;
  ImDrawList* draw_list = ImGui::GetWindowDrawList();
  const theme::Fonts& fonts = theme::fonts();
  const std::vector<std::string> warnings = warning_texts();
  const std::string reply = e_stop_reply_text();
  draw_list->PushClipRect(min, max, true);
  if (!warnings.empty()) {
    const std::string more = warnings.size() > 1 ? "+" + std::to_string(warnings.size() - 1) + " more" : "";
    const float more_width = more.empty() ? 0.0F : text_size(fonts.bold, theme::kBodySize, more).x + scaled(kMoreGap);
    const float text_left = min.x + scaled(kTagInset) + scaled(kWarningIconSize) + scaled(kWarningIconGap);
    const FittedText warning =
        fit_text(fonts.bold, kWarningSizes, max.x - scaled(kTagInset) - more_width - text_left, warnings.front());
    const float tag_right = std::min(max.x, text_left + warning.extent.x + more_width + scaled(kTagInset));
    draw_tag(draw_list, min, {tag_right, max.y}, theme::kWarnBackground, theme::kWarn);
    draw_icon(draw_list, Icon::kWarning,
              {min.x + scaled(kTagInset), min.y + (height - scaled(kWarningIconSize)) / 2.0F}, scaled(kWarningIconSize),
              color_of(theme::kWarn), color_of(theme::kWarnBackground));
    draw_fitted(draw_list,
                {text_left, min.y + std::max(scaled(theme::kButtonLine), (height - warning.extent.y) / 2.0F)}, warning,
                theme::kWarn, warnings.front());
    if (!more.empty()) {
      draw_text(draw_list,
                {tag_right - scaled(kTagInset) - more_width + scaled(kMoreGap),
                 min.y + (height - scaled(theme::kBodySize)) / 2.0F},
                fonts.bold, theme::kBodySize, theme::kWarn, more);
    }
    if (!reply.empty()) {
      const float reply_left = tag_right + scaled(kReplyGap);
      const FittedText reply_line = fit_text(fonts.body, kReplySizes, max.x - reply_left, reply);
      if (reply_line.wrap_width == 0.0F) {  // wrapped, it would be cut into pieces; the pop-up always has it
        draw_fitted(draw_list, {reply_left, min.y + (height - reply_line.extent.y) / 2.0F}, reply_line, theme::kText,
                    reply);
      }
    }
  } else if (!reply.empty()) {
    const FittedText reply_text = fit_text(fonts.bold, kWarningSizes, width - 2.0F * scaled(kTagInset), reply);
    const float tag_right = std::min(max.x, min.x + reply_text.extent.x + 2.0F * scaled(kTagInset));
    draw_tag(draw_list, min, {tag_right, max.y}, theme::kRaised, theme::kStroke);
    draw_fitted(draw_list,
                {min.x + scaled(kTagInset),
                 min.y + std::max(scaled(theme::kButtonLine), (height - reply_text.extent.y) / 2.0F)},
                reply_text, theme::kText, reply);
  } else {
    draw_text(draw_list, {min.x, min.y + (height - scaled(theme::kBodySize)) / 2.0F}, fonts.body, theme::kBodySize,
              theme::kTextMuted, kNoWarningsText);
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
  const theme::FontScope font(theme::fonts().bold, theme::kEStopSize);
  ImGui::BeginDisabled(!is_e_stop_enabled_);
  ImGui::PushStyleColor(ImGuiCol_Button, theme::kEStop);
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, theme::kEStopHovered);
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, theme::kEStopActive);
  ImGui::PushStyleColor(ImGuiCol_Text, theme::kOnEStop);
  ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0F);  // a solid red button, no border
  const bool is_released = ImGui::Button(kEStopLabel, e_stop_size_);
  // While a menu or a list is open, ImGui gives a click outside it only to closing it, and the button under the mouse
  // never sees it. The E-stop takes that first click too (E-R2). Disabled, it is never hovered.
  const bool is_clicked_past_popup = ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGui::IsItemHovered() &&
                                     ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByPopup);
  ImGui::PopStyleVar();
  ImGui::PopStyleColor(4);
  ImGui::EndDisabled();
  return is_released || is_clicked_past_popup;
}

}  // namespace ondos::control_station
