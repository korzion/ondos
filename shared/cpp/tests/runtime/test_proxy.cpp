#include "test_proxy.h"

#include <array>
#include <asio/connect.hpp>
#include <asio/io_context.hpp>
#include <asio/ip/tcp.hpp>
#include <asio/post.hpp>
#include <asio/write.hpp>
#include <atomic>
#include <cstddef>
#include <future>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace ondos::testing {
namespace {

using asio::ip::tcp;

constexpr std::size_t kBufferSize = 16 * 1024;
const char* const kLocalHost = "127.0.0.1";

// What the clients sent, for the test to read while the proxy thread keeps writing.
class SentBytes {
 public:
  void add(const char* data, std::size_t size) {
    const std::lock_guard<std::mutex> lock(mutex_);
    bytes_.append(data, size);
  }

  [[nodiscard]] std::string get() const {
    const std::lock_guard<std::mutex> lock(mutex_);
    return bytes_;
  }

 private:
  mutable std::mutex mutex_;
  std::string bytes_;
};

// One client connection and its connection to the broker. Its handlers keep it alive until both sockets close.
class Pipe : public std::enable_shared_from_this<Pipe> {
 public:
  Pipe(tcp::socket client, tcp::socket broker, const std::atomic<bool>& is_losing, SentBytes& sent)
      : client_(std::move(client)), broker_(std::move(broker)), is_losing_(is_losing), sent_(sent) {}

  void start() {
    forward_up();
    forward_down();
  }

  void close() {
    asio::error_code ignored;
    client_.close(ignored);
    broker_.close(ignored);
  }

 private:
  void forward_up() {
    client_.async_read_some(asio::buffer(up_), [self = shared_from_this()](asio::error_code error, std::size_t size) {
      if (error) {
        self->close();
        return;
      }
      self->sent_.add(self->up_.data(), size);
      if (self->is_losing_) {
        self->forward_up();
      } else {
        asio::async_write(self->broker_, asio::buffer(self->up_, size), [self](asio::error_code e, std::size_t) {
          e ? self->close() : self->forward_up();
        });
      }
    });
  }

  void forward_down() {
    broker_.async_read_some(asio::buffer(down_), [self = shared_from_this()](asio::error_code error, std::size_t size) {
      if (error) {
        self->close();
        return;
      }
      asio::async_write(self->client_, asio::buffer(self->down_, size), [self](asio::error_code e, std::size_t) {
        e ? self->close() : self->forward_down();
      });
    });
  }

  tcp::socket client_;
  tcp::socket broker_;
  const std::atomic<bool>& is_losing_;
  SentBytes& sent_;
  std::array<char, kBufferSize> up_{};
  std::array<char, kBufferSize> down_{};
};

}  // namespace

struct TestProxy::State {
  explicit State(int broker_port)
      : acceptor(io, tcp::endpoint(asio::ip::make_address(kLocalHost), 0)),
        broker(asio::ip::make_address(kLocalHost), static_cast<unsigned short>(broker_port)) {}

  void accept() {
    acceptor.async_accept([this](asio::error_code error, tcp::socket client) {
      if (error) {
        return;  // the acceptor is closed
      }
      tcp::socket to_broker(io);
      asio::error_code connect_error;
      if (!is_refusing) {
        to_broker.connect(broker, connect_error);
      }
      if (is_refusing || connect_error) {
        client.close(connect_error);
      } else {
        auto pipe = std::make_shared<Pipe>(std::move(client), std::move(to_broker), is_losing, sent);
        pipes.push_back(pipe);
        pipe->start();
      }
      accept();
    });
  }

  // Runs task in the proxy thread and returns when it is done.
  template <typename Task>
  void run_in_thread(Task task) {
    std::promise<void> done;
    asio::post(io, [&] {
      task();
      done.set_value();
    });
    done.get_future().wait();
  }

  asio::io_context io;
  tcp::acceptor acceptor;
  tcp::endpoint broker;
  std::atomic<bool> is_losing{false};
  std::atomic<bool> is_refusing{false};
  SentBytes sent;
  std::vector<std::weak_ptr<Pipe>> pipes;  // proxy thread only
  std::thread thread;
};

TestProxy::TestProxy(int broker_port) : state_(std::make_unique<State>(broker_port)) {
  state_->accept();
  state_->thread = std::thread([state = state_.get()] { state->io.run(); });
}

TestProxy::~TestProxy() {
  state_->run_in_thread([state = state_.get()] {
    asio::error_code ignored;
    state->acceptor.close(ignored);
    for (const auto& weak : state->pipes) {
      if (auto pipe = weak.lock()) {
        pipe->close();
      }
    }
  });
  state_->io.stop();
  state_->thread.join();
}

int TestProxy::port() const { return state_->acceptor.local_endpoint().port(); }

void TestProxy::lose_client_data() { state_->is_losing = true; }

void TestProxy::cut() {
  state_->is_refusing = true;
  state_->run_in_thread([state = state_.get()] {
    for (const auto& weak : state->pipes) {
      if (auto pipe = weak.lock()) {
        pipe->close();
      }
    }
    state->pipes.clear();
  });
}

std::string TestProxy::bytes_from_clients() const { return state_->sent.get(); }

void TestProxy::reopen() {
  state_->is_losing = false;
  state_->is_refusing = false;
}

}  // namespace ondos::testing
