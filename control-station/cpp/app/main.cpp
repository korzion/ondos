// Control Station app (E.5, #327): the operator's one-page window.
//
//   cs_app [mqtt://host:port]      (default: the station broker of shared/interfaces/constants.json)
//
// A console program on Windows too, so that the CTRL_BREAK of the launcher and of the test runners reaches it. A
// signal and the window's close button stop it the same way: the loop ends, the bus publishes
// sys/online/cs_app = false, then the window closes. During a game the close button asks first. The exit code is 0
// after a close: the launcher then stops the station.
#include <chrono>
#include <exception>
#include <iostream>
#include <memory>
#include <string>

#include "app/app.h"
#include "app/app_window.h"
#include "app/fine_timer.h"
#include "app/gl_camera_texture.h"
#include "ondos/bus.h"
#include "ondos/event_loop.h"
#include "program_support/program_support.h"

namespace ondos::control_station {
namespace {

// A fixed frame rate above plot_rate_hz and maze_view_rate_hz (E.7); the panels limit their own redraws (E-T1). More
// than the 60 FPS of E-R6: a message waits up to one frame, and at 60 that left too little of the 20 ms (E-T14).
constexpr int kFrameRateHz = 75;
constexpr int kMsPerS = 1000;
constexpr std::chrono::milliseconds kFramePeriod{kMsPerS / kFrameRateHz};

// E-T14: the Twin's frame log names the refresh rate of the screen the window is on, as the Electron main process did
// when the window was shown and after it moved. ASSUMPTION (#332): written when the window is shown and whenever the
// refresh rate under the window changes, which keeps the last line right without a line per moved pixel.
void log_screen_if_changed(const AppWindow& window, App& app, double& logged_hz) {
  const double refresh_hz = window.screen_refresh_hz();
  if (refresh_hz != logged_hz) {
    app.log_display(refresh_hz);
    logged_hz = refresh_hz;
  }
}

void run_frame(EventLoop& loop, AppWindow& window, App& app, double& logged_hz) {
  if (window.is_close_requested()) {
    window.clear_close_request();
    app.request_close();  // asks first during a game
    if (app.is_close_question_open()) {
      window.bring_to_front();  // a minimized window can be closed from the task bar
    }
  }
  if (app.is_close_confirmed()) {
    loop.stop();
    return;
  }
  log_screen_if_changed(window, app, logged_hz);
  window.begin_frame();
  app.draw_frame();
  window.end_frame();
}

int run(int argc, char** argv) {
  const BusOptions options = parse_broker_options(argc, argv);
  const FineTimer fine_timer;  // before the loop: the frame timer needs it
  EventLoop loop;
  AppWindow window;
  Bus bus(loop, std::string(kCsAppProgram), options);
  App app(loop, bus, std::make_unique<GlCameraTexture>());  // the texture needs the window's OpenGL context
  stop_on_signal(loop);
  app.log_display(window.screen_refresh_hz());
  double logged_hz = window.screen_refresh_hz();
  loop.call_every(kFramePeriod,
                  [&loop, &window, &app, &logged_hz] { run_frame(loop, window, app, logged_hz); });
  app.start();
  loop.run();
  bus.close();  // before the window and the panels go
  return 0;
}

}  // namespace
}  // namespace ondos::control_station

int main(int argc, char** argv) {
  try {
    return ondos::control_station::run(argc, argv);
  } catch (const std::exception& error) {
    std::cerr << "cs_app: " << error.what() << std::endl;
    return 1;
  }
}
