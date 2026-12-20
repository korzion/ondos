// Shared bus subscription list for AutoControllerApp (used by main.cpp and D-T3).
#pragma once

#include "ondos/auto_controller/auto_controller_app.h"
#include "ondos/bus.h"
#include "ondos/generated/messages.h"
#include "ondos/generated/topics.h"
#include "ondos/message.h"

namespace ondos::auto_controller {

inline void subscribe_inputs(Bus& bus, AutoControllerApp& app) {
  bus.subscribe<msg::VisionBall>([&app](const Delivered<msg::VisionBall>& m) { app.on_ball(m); },
                                 ReplayMessages::Ignore);
  bus.subscribe<msg::VisionMaze>([&app](const Delivered<msg::VisionMaze>& m) { app.on_maze(m); },
                                 ReplayMessages::Ignore);
  bus.subscribe<msg::PlanDistanceMap>(
      [&app](const Delivered<msg::PlanDistanceMap>& m) { app.on_distance_map(m); },
      ReplayMessages::Ignore);
  bus.subscribe<msg::PlanRoute>([&app](const Delivered<msg::PlanRoute>& m) { app.on_route(m); },
                                ReplayMessages::Ignore);
  bus.subscribe<msg::PlatformState>(
      [&app](const Delivered<msg::PlatformState>& m) { app.on_platform_state(m); },
      ReplayMessages::Ignore);
  bus.subscribe<msg::GameState>(
      [&app](const Delivered<msg::GameState>& m) { app.on_game_state(m); },
      ReplayMessages::Ignore);
  bus.subscribe(
      topics::variables_spec("platform"),
      [&app](const ReceivedMessage& received) {
        CheckLog log;
        if (const auto spec = parse_message<msg::VariablesSpec>(received.message, log)) {
          app.on_platform_variables_spec(*spec);
        }
      },
      ReplayMessages::Ignore);
  bus.subscribe(
      topics::cs_variables("ai"),
      [&app](const ReceivedMessage& received) { app.on_ai_variables(received.message); },
      ReplayMessages::Ignore);
  bus.subscribe(
      topics::cs_variables("pid"),
      [&app](const ReceivedMessage& received) { app.on_pid_variables(received.message); },
      ReplayMessages::Ignore);
  bus.subscribe(
      topics::sys_online("vision"),
      [&app](const ReceivedMessage& received) {
        if (received.message.is_boolean()) {
          app.on_vision_online(received.message.get<bool>());
        }
      },
      ReplayMessages::Ignore);
}

}  // namespace ondos::auto_controller
