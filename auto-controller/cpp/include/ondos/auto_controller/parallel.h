// parallel_for: the only use of threads in the training. Every call has its own piece of the work and its own place for
// the result, so nothing is shared and the result does not depend on the number of threads.
#pragma once

#include <cstddef>
#include <functional>

namespace ondos::auto_controller {

// Calls work(0) ... work(count - 1) on up to thread_count threads and waits for all of them. When calls throw, the rest
// of the work is dropped and one of the exceptions is thrown here.
void parallel_for(std::size_t count, std::size_t thread_count, const std::function<void(std::size_t)>& work);

// The threads of this computer, at least 1.
[[nodiscard]] std::size_t available_threads();

}  // namespace ondos::auto_controller
