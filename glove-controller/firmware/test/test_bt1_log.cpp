// Host unit tests for the B-T1 log lines and the Echo queue of the glove (no Arduino code in them). Run from the
// repository root:
//   g++ -std=gnu++17 -Wall -Wextra -Werror glove-controller/firmware/test/test_bt1_log.cpp -o /tmp/test_bt1_log && /tmp/test_bt1_log
#include <cstdint>
#include <cstring>
#include <iostream>

#include "../src/Bt1Log.h"
#include "../src/EchoQueue.h"

using namespace ondos;

namespace {

int g_passed = 0;
int g_failed = 0;

void check(const char* name, bool ok) {
  if (ok) {
    g_passed += 1;
    return;
  }
  g_failed += 1;
  std::cerr << "  FAIL  " << name << "\n";
}

bool lineIs(const char* kind, uint16_t seq, uint32_t t_us, const char* expected) {
  char line[BT1_LINE_CAPACITY];
  const size_t length = formatBt1Line(line, sizeof(line), kind, seq, t_us);
  return length == std::strlen(expected) && std::strcmp(line, expected) == 0;
}

void testLines() {
  check("tx line", lineIs(BT1_KIND_TX, 12, 345678, "tx,12,345678"));
  check("echo line", lineIs(BT1_KIND_ECHO, 10, 99, "echo,10,99"));
  check("txfail line", lineIs(BT1_KIND_TX_FAIL, 7, 1234, "txfail,7,1234"));
  check("longest txfail line", lineIs(BT1_KIND_TX_FAIL, 65535, 4294967295u, "txfail,65535,4294967295"));
  check("error lines", std::strcmp(BT1_ERROR_ECHO_QUEUE_FULL, "err,echo_queue_full") == 0 &&
                           std::strcmp(BT1_ERROR_ESP_NOW_INIT, "err,esp_now_init") == 0);
  check("largest seq and time", lineIs(BT1_KIND_ECHO, 65535, 4294967295u, "echo,65535,4294967295"));
  check("seq 0 and time 0", lineIs(BT1_KIND_TX, 0, 0, "tx,0,0"));
  char line[BT1_LINE_CAPACITY];
  check("the longest line fits the buffer",
        formatBt1Line(line, sizeof(line), BT1_KIND_ECHO, 65535, 4294967295u) < BT1_LINE_CAPACITY);
  char small[8];
  check("too small a buffer gives 0 and an empty string",
        formatBt1Line(small, sizeof(small), BT1_KIND_ECHO, 65535, 4294967295u) == 0 && small[0] == '\0');
  check("no buffer at all gives 0", formatBt1Line(nullptr, 0, BT1_KIND_TX, 1, 1) == 0);
}

void testDelayAcrossTheClockWrap() {
  // The script uses the difference modulo 2^32: an Echo 4000 us after a send just before the wrap.
  const uint32_t tx_us = 4294965000u;
  const uint32_t echo_us = tx_us + 4000u;  // wraps to 1704
  check("the time wraps", echo_us < tx_us);
  check("the difference is right across the wrap", static_cast<uint32_t>(echo_us - tx_us) == 4000u);
}

void testQueue() {
  EchoQueue queue;
  EchoEntry entry;
  check("a new queue is empty", !queue.pop(entry));
  check("push", queue.push(10, 1000) && queue.push(20, 2000));
  check("first in, first out",
        queue.pop(entry) && entry.seq == 10 && entry.t_us == 1000 && queue.pop(entry) && entry.seq == 20);
  check("empty again", !queue.pop(entry));

  for (uint16_t seq = 0; seq < EchoQueue::CAPACITY; ++seq) {
    queue.push(seq, seq * 100u);
  }
  check("a full queue refuses one more", !queue.push(999, 1) && queue.droppedCount() == 1);
  check("the oldest entry is still the first", queue.pop(entry) && entry.seq == 0);
  check("a free place is used again", queue.push(1000, 5) && queue.droppedCount() == 1);
  bool order_is_right = true;
  for (uint16_t seq = 1; seq < EchoQueue::CAPACITY; ++seq) {
    order_is_right = order_is_right && queue.pop(entry) && entry.seq == seq && entry.t_us == seq * 100u;
  }
  check("the order stays right over the end of the buffer", order_is_right && queue.pop(entry) && entry.seq == 1000);
  check("and then it is empty", !queue.pop(entry));
}

}  // namespace

int main() {
  testLines();
  testDelayAcrossTheClockWrap();
  testQueue();
  std::cout << g_passed << " checks passed, " << g_failed << " failed\n";
  return g_failed == 0 ? 0 : 1;
}
