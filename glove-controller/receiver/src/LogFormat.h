#pragma once
#include <cstddef>
#include <cstdint>

namespace ondos {

// The serial lines of the receiver (text, one line each, no line end). t_us is micros() of the receiver.
// Every function returns the number of characters written (the buffer always ends with '\0'; 0 on a bad buffer).
//
//   rx,<seq>,<t_us>,<tilt_x_deg>,<tilt_y_deg>,<is_calibrated>   a GloveData arrived (is_calibrated 0/1)
//   ok,<command>,<t_us>                                          a command was done
//   err,<word>                                                   a command was not understood, or an error
//   ready,<mac>                                                  the board is up (its own MAC address)
//
// ASSUMPTION (#41): the first three fields of "rx" are the ones the B-T1 script reads (rx,<seq>,<t_us>); the
// tilt columns after them are for the demo (the receiver "prints the tilt and the arrival time", B.9), and
// is_calibrated is for B-T4 (the script waits for it after a calibrate command).
size_t formatRx(char* out, size_t capacity, uint16_t seq, uint32_t t_us, float tilt_x_deg, float tilt_y_deg,
                bool is_calibrated);
size_t formatAck(char* out, size_t capacity, const char* command, uint32_t t_us);
size_t formatError(char* out, size_t capacity, const char* word);
size_t formatReady(char* out, size_t capacity, const char* mac);

}  // namespace ondos
