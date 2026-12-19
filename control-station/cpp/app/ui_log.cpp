#include "app/ui_log.h"

#include <utility>

#include "ondos/clock.h"

namespace ondos::control_station {
namespace {

std::string_view panel_name(ButtonPanel panel) {
  switch (panel) {
    case ButtonPanel::kGamePanel:
      return "start_tab";  // the TypeScript app's name, which E-T2 reads
    case ButtonPanel::kTopBar:
      return "top_bar";
  }
  return "";
}

Json line_of_kind(std::string_view kind) { return Json{{"t_s", now_s()}, {"kind", kind}}; }

}  // namespace

UiLog::UiLog(TestLog log) : log_(std::move(log)) {}

void UiLog::log_buttons(ButtonPanel panel, const std::vector<std::string>& enabled) {
  if (!log_.is_on()) {
    return;
  }
  // GamePanel updates its buttons on every game/state and plan/route message; only changes are logged.
  const auto last = last_buttons_.find(panel);
  if (last != last_buttons_.end() && last->second == enabled) {
    return;
  }
  last_buttons_[panel] = enabled;
  Json line = line_of_kind("buttons");
  line["panel"] = panel_name(panel);
  line["enabled"] = enabled;
  log_.write_line(line);
}

void UiLog::log_click(std::string_view command) {
  if (!log_.is_on()) {
    return;
  }
  Json line = line_of_kind("click");
  line["command"] = command;
  log_.write_line(line);
}

void UiLog::log_banner(std::string_view banner, bool is_on) {
  if (!log_.is_on()) {
    return;
  }
  // TopBar sets ball_not_visible on every ball message and the bus banner on a timer: only changes are logged.
  const auto last = last_banners_.find(banner);
  if (last != last_banners_.end() && last->second == is_on) {
    return;
  }
  last_banners_[std::string(banner)] = is_on;
  Json line = line_of_kind("banner");
  line["banner"] = banner;
  line["is_on"] = is_on;
  log_.write_line(line);
}

void UiLog::log_layout(const std::vector<std::string>& top_bar, const std::vector<ShownPanel>& panels) {
  if (!log_.is_on()) {
    return;
  }
  Json shown = Json::array();
  for (const ShownPanel& panel : panels) {
    shown.push_back(Json{{"title", panel.title}, {"controls", panel.controls}});
  }
  Json line = line_of_kind("layout");
  line["top_bar"] = top_bar;
  line["panels"] = shown;
  log_.write_line(line);
}

}  // namespace ondos::control_station
