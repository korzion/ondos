// Asks the operator before the app closes during a game: the launcher stops the whole station with the app.
#pragma once

#include <optional>

#include "ondos/generated/messages.h"

namespace ondos::control_station {

inline constexpr char kCloseQuestionWindow[] = "Stop the station?";

class CloseQuestion {
 public:
  // The window's close button was pressed. During a game (playing or paused) the question opens; otherwise the app
  // may close at once.
  void request_close(std::optional<msg::State> state);
  // The app may close: there was no game, or the operator said yes.
  [[nodiscard]] bool is_close_confirmed() const;
  [[nodiscard]] bool is_open() const;
  // An ordinary window, not a modal one, which would take the clicks on the E-stop (E-R2). Draws nothing while there
  // is no question, and takes the question away when the game has ended; the app then stays open.
  void draw(std::optional<msg::State> state);

 private:
  bool is_open_ = false;
  bool is_close_confirmed_ = false;
};

}  // namespace ondos::control_station
