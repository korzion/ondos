#include "app/close_question.h"

#include <imgui.h>
#include <imgui_internal.h>  // BringWindowToDisplayFront

#include "app/widgets.h"

namespace ondos::control_station {
namespace {

constexpr char kGameText[] = "A game is running. Closing the app stops the station and ends the recording.";
constexpr char kPlatformText[] = "In a glove game the plate keeps following the hand.";
constexpr char kKeepOpenButton[] = "Keep open";
constexpr char kStopButton[] = "Stop the station";
constexpr ImVec2 kCentre{0.5F, 0.5F};
constexpr ImGuiWindowFlags kQuestionFlags = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse |
                                            ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoMove |
                                            ImGuiWindowFlags_NoSavedSettings;

bool is_game_running(std::optional<msg::State> state) {
  return state == msg::State::kPlaying || state == msg::State::kPaused;
}

}  // namespace

void CloseQuestion::request_close(std::optional<msg::State> state) {
  is_open_ = is_game_running(state);
  is_close_confirmed_ = !is_open_;
}

bool CloseQuestion::is_close_confirmed() const { return is_close_confirmed_; }

bool CloseQuestion::is_open() const { return is_open_; }

void CloseQuestion::draw(std::optional<msg::State> state) {
  is_open_ = is_open_ && is_game_running(state);
  if (!is_open_) {
    return;
  }
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, kCentre);
  if (ImGui::Begin(kCloseQuestionWindow, nullptr, kQuestionFlags)) {
    ImGui::TextUnformatted(kGameText);
    ImGui::TextUnformatted(kPlatformText);
    if (action_button(kKeepOpenButton, ImVec2(0.0F, 0.0F), true)) {
      is_open_ = false;
    }
    ImGui::SameLine();
    if (action_button(kStopButton, ImVec2(0.0F, 0.0F), true)) {
      is_open_ = false;
      is_close_confirmed_ = true;
    }
  }
  ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());  // a click on a panel does not hide the question
  ImGui::End();  // Begin needs End() whatever it returned
}

}  // namespace ondos::control_station
