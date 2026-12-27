// subscribe_inputs (vision_node.h), in a file of its own: VisionNode itself publishes through the function it is given
// and uses no Bus, so a program that runs it without a Bus (run_test C-T3) does not link this file and needs no Bus
// implementation. With gcc's linker a Bus reference in vision_node.cpp would need the Bus library after ondos_vision.
#include "ondos/bus.h"
#include "ondos/generated/messages.h"
#include "ondos/generated/topics.h"
#include "ondos/message.h"
#include "ondos/vision/vision_node.h"
#include "ondos/vision/vision_variables.h"

namespace ondos::vision {

void subscribe_inputs(Bus& bus, VisionNode& node) {
  bus.subscribe<msg::CsCommand>([&node](const Delivered<msg::CsCommand>& command) { node.on_command(command); });
  bus.subscribe(topics::cs_variables(kConfigKey),
                [&node](const ReceivedMessage& received) { node.on_variables(received.message); });
  bus.subscribe<msg::GameState>(
      [&node](const Delivered<msg::GameState>& game_state) { node.on_game_state(game_state); });
}

}  // namespace ondos::vision
