#include "ondos/auto_controller/parallel.h"

#include <algorithm>
#include <atomic>
#include <exception>
#include <mutex>
#include <system_error>
#include <thread>
#include <vector>

namespace ondos::auto_controller {

void parallel_for(std::size_t count, std::size_t thread_count, const std::function<void(std::size_t)>& work) {
  std::atomic<std::size_t> next{0};
  std::exception_ptr error;
  std::mutex error_mutex;
  const auto run = [&] {
    try {
      for (std::size_t i = next++; i < count; i = next++) {
        work(i);
      }
    } catch (...) {
      next = count;
      const std::lock_guard<std::mutex> lock(error_mutex);
      error = std::current_exception();
    }
  };
  std::vector<std::thread> helpers;  // this thread works too
  try {
    for (std::size_t i = 1; i < std::min(count, thread_count); ++i) {
      helpers.emplace_back(run);
    }
  } catch (const std::system_error&) {
    // The system gives no more threads: the ones there are do all the work.
  }
  run();
  for (std::thread& helper : helpers) {
    helper.join();
  }
  if (error) {
    std::rethrow_exception(error);
  }
}

std::size_t available_threads() { return std::max(1U, std::thread::hardware_concurrency()); }

}  // namespace ondos::auto_controller
