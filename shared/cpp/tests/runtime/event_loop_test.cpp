// The real EventLoop on Asio (#267). Real time: delays are short and the checks leave room for a busy CI runner.
#include <gtest/gtest.h>

#include <asio/io_context.hpp>
#include <asio/post.hpp>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <stdexcept>
#include <thread>
#include <vector>

#include "ondos/clock.h"
#include "ondos/event_loop.h"

namespace ondos {
namespace {

using std::chrono::milliseconds;

double elapsed_ms(MonotonicClock::time_point since) {
  return std::chrono::duration<double, std::milli>(MonotonicClock::now() - since).count();
}

// A guard against a hanging test: the loop stops after this long whatever happens.
constexpr milliseconds kTestLimit{5000};

TEST(RuntimeEventLoop, PostsFromHelperThreadsRunInTheLoopThreadInOrder) {
  EventLoop loop;
  constexpr int kThreads = 4;
  constexpr int kPostsPerThread = 200;
  std::vector<std::vector<int>> seen(kThreads);
  int total = 0;
  bool all_in_loop = true;
  std::vector<std::thread> helpers;
  for (int t = 0; t < kThreads; ++t) {
    helpers.emplace_back([&, t] {
      for (int i = 0; i < kPostsPerThread; ++i) {
        loop.post([&, t, i] {
          all_in_loop = all_in_loop && loop.is_loop_thread();
          seen[t].push_back(i);
          if (++total == kThreads * kPostsPerThread) {
            loop.stop();
          }
        });
      }
    });
  }
  loop.call_after(kTestLimit, [&] { loop.stop(); });
  loop.run();
  for (auto& h : helpers) {
    h.join();
  }
  EXPECT_EQ(total, kThreads * kPostsPerThread);
  EXPECT_TRUE(all_in_loop);
  for (const auto& order : seen) {
    ASSERT_EQ(order.size(), static_cast<std::size_t>(kPostsPerThread));
    for (int i = 0; i < kPostsPerThread; ++i) {
      EXPECT_EQ(order[static_cast<std::size_t>(i)], i);
    }
  }
  EXPECT_EQ(loop.queue_wait().task_count, static_cast<std::uint64_t>(kThreads * kPostsPerThread));
  EXPECT_FALSE(loop.is_loop_thread());
}

TEST(RuntimeEventLoop, CallAfterRunsOnceAfterItsDelay) {
  EventLoop loop;
  const auto start = MonotonicClock::now();
  int runs = 0;
  double fired_ms = 0.0;
  loop.call_after(milliseconds(30), [&] {
    ++runs;
    fired_ms = elapsed_ms(start);
  });
  loop.call_after(milliseconds(120), [&] { loop.stop(); });
  loop.run();
  EXPECT_EQ(runs, 1);
  EXPECT_GE(fired_ms, 30.0);
}

TEST(RuntimeEventLoop, CallEverySkipsMissedTicksInsteadOfBursting) {
  EventLoop loop;
  constexpr double kPeriodMs = 20.0;
  std::vector<double> ticks_ms;
  double slow_end_ms = 0.0;
  const auto start = MonotonicClock::now();
  loop.call_every(milliseconds(20), [&] {
    ticks_ms.push_back(elapsed_ms(start));
    if (ticks_ms.size() == 2) {
      std::this_thread::sleep_for(milliseconds(75));  // a slow task: about three ticks are missed
      slow_end_ms = elapsed_ms(start);
    }
  });
  loop.call_after(milliseconds(300), [&] { loop.stop(); });
  loop.call_after(kTestLimit, [&] { loop.stop(); });
  loop.run();
  ASSERT_GE(ticks_ms.size(), 4U);
  // After the slow task, one late tick runs at once and the next one comes at the next planned time. A burst of
  // the missed ticks would put four ticks in the period after the slow task; skipping leaves at most two.
  const auto after_slow = std::count_if(ticks_ms.begin(), ticks_ms.end(), [&](double t) {
    return t >= slow_end_ms && t < slow_end_ms + kPeriodMs;
  });
  EXPECT_GE(after_slow, 1);
  EXPECT_LE(after_slow, 2);
  EXPECT_LE(ticks_ms.size(), 15U);  // 300 ms / 20 ms, minus the missed ticks
}

TEST(RuntimeEventLoop, CancelledTimersDoNotRunAlsoFromTheirOwnTask) {
  EventLoop loop;
  bool cancelled_ran = false;
  int self_cancelling_runs = 0;
  const auto cancelled = loop.call_after(milliseconds(20), [&] { cancelled_ran = true; });
  loop.cancel(cancelled);
  EventLoop::TimerId self = 0;
  self = loop.call_every(milliseconds(10), [&] {
    ++self_cancelling_runs;
    loop.cancel(self);
  });
  loop.call_after(milliseconds(100), [&] { loop.stop(); });
  loop.run();
  EXPECT_FALSE(cancelled_ran);
  EXPECT_EQ(self_cancelling_runs, 1);
}

TEST(RuntimeEventLoop, RunsAgainAfterStop) {
  EventLoop loop;
  int runs = 0;
  for (int round = 0; round < 2; ++round) {
    loop.post([&] {
      ++runs;
      loop.stop();
    });
    loop.run();
  }
  EXPECT_EQ(runs, 2);
}

TEST(RuntimeEventLoop, ATaskThatThrowsEndsRunAndTheLoopCanRunAgain) {
  EventLoop loop;
  loop.post([] { throw std::runtime_error("bad task"); });
  EXPECT_THROW(loop.run(), std::runtime_error);
  EXPECT_FALSE(loop.is_loop_thread());
  bool ran = false;
  loop.post([&] {
    ran = true;
    loop.stop();
  });
  loop.run();
  EXPECT_TRUE(ran);
}

TEST(RuntimeEventLoop, CallEveryNeedsAPositivePeriod) {
  EventLoop loop;
  EXPECT_THROW(loop.call_every(milliseconds(0), [] {}), std::invalid_argument);
}

// The Bus socket and the SerialPort run their I/O on the same io_context.
TEST(RuntimeEventLoop, AsioWorkOnTheContextRunsInTheLoop) {
  EventLoop loop;
  bool in_loop = false;
  asio::post(loop.io_context(), [&] {
    in_loop = loop.is_loop_thread();
    loop.stop();
  });
  loop.run();
  EXPECT_TRUE(in_loop);
}

TEST(RuntimeEventLoop, QueueWaitMeasuresHowLongPostedTasksWaited) {
  EventLoop loop;
  loop.post([] { std::this_thread::sleep_for(milliseconds(30)); });
  loop.post([&] { loop.stop(); });  // waited behind the 30 ms task
  loop.run();
  const QueueWait wait = loop.queue_wait();
  EXPECT_EQ(wait.task_count, 2U);
  EXPECT_GE(wait.max_ms, 25.0);
  EXPECT_GE(wait.last_ms, 25.0);
}

}  // namespace
}  // namespace ondos
