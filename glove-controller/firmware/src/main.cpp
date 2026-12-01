#include <Arduino.h>

#include "ondos_packets.h"
#include "ondos_pairing.h"
#ifdef ONDOS_B_T1_LOG
#include "EspNowLink.h"
#endif

namespace {
constexpr uint32_t SERIAL_BAUD_RATE = 115200;
#ifdef ONDOS_B_T1_LOG
// ASSUMPTION (B-T1, #41): the test build sends GloveData with an all-zero sample, because B-T1 measures the rate,
// the loss and the delay of the link, not the IMU. The real main() replaces this when the glove loop is written.
ondos::EspNowLink g_glove_link;
const ondos::GloveImuSample EMPTY_SAMPLE;
#endif
}  // namespace

void setup() {
  Serial.begin(SERIAL_BAUD_RATE);
#ifdef ONDOS_B_T1_LOG
  if (!g_glove_link.begin()) {
    Serial.println(ondos::BT1_ERROR_ESP_NOW_INIT);  // update() then does nothing, so this is the only line
  }
#endif
}

void loop() {
#ifdef ONDOS_B_T1_LOG
  g_glove_link.update(millis(), EMPTY_SAMPLE);
#endif
}
