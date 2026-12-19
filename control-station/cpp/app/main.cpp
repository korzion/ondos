// Control Station app (E.5, #327): the operator's one-page window.
//
//   cs_app [mqtt://host:port]      (default: the station broker of shared/interfaces/constants.json)
//
// A console program on Windows too, so that the CTRL_BREAK of the launcher and of the test runners reaches it. A
// signal and the window's close button stop it the same way: the loop ends, the bus publishes
// sys/online/cs_app = false, then the window closes.
#include <chrono>
#include <exception>
#include <iostream>
#include <string>

#include "app/app.h"
#include "app/app_window.h"
#include "ondos/bus.h"
#include "ondos/event_loop.h"
#include "program_support/program_support.h"

namespace ondos::control_station {
namespace {

// A fixed frame rate above plot_rate_hz and maze_view_rate_hz (E.7); the panels limit their own redraws (E-T1).
constexpr int kFrameRateHz = 60;
constexpr int kMsPerS = 1000;
constexpr std::chrono::milliseconds kFramePeriod{kMsPerS / kFrameRateHz};

void run_frame(EventLoop& loop, AppWindow& window, App& app) {
  if (window.is_close_requested()) {
    loop.stop();
    return;
  }
  window.begin_frame();
  app.draw_frame();
  window.end_frame();
}

int run(int argc, char** argv) {
  const BusOptions options = parse_broker_options(argc, argv);
  EventLoop loop;
  AppWindow window;
  Bus bus(loop, std::string(kCsAppProgram), options);
  App app(loop, bus);
  stop_on_signal(loop);
  loop.call_every(kFramePeriod, [&loop, &window, &app] { run_frame(loop, window, app); });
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
