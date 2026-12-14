#include "test_broker.h"

#include <asio/connect.hpp>
#include <asio/io_context.hpp>
#include <asio/ip/tcp.hpp>
#include <chrono>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#ifndef ONDOS_MOSQUITTO_EXECUTABLE
#define ONDOS_MOSQUITTO_EXECUTABLE ""
#endif

namespace ondos::testing {
namespace {

constexpr auto kStartLimit = std::chrono::seconds(5);
constexpr auto kRetryPause = std::chrono::milliseconds(20);
const char* const kLocalHost = "127.0.0.1";

// A port nobody listens on right now (the OS picks it).
int free_port() {
  asio::io_context io;
  asio::ip::tcp::acceptor acceptor(io, asio::ip::tcp::endpoint(asio::ip::make_address(kLocalHost), 0));
  return acceptor.local_endpoint().port();
}

bool accepts_connections(int port) {
  asio::io_context io;
  asio::ip::tcp::socket socket(io);
  asio::error_code error;
  socket.connect(asio::ip::tcp::endpoint(asio::ip::make_address(kLocalHost), static_cast<unsigned short>(port)),
                 error);
  return !error;
}

}  // namespace

#ifdef _WIN32

struct TestBroker::Process {
  PROCESS_INFORMATION info{};

  explicit Process(int port) {
    std::string command = std::string("\"") + ONDOS_MOSQUITTO_EXECUTABLE + "\" -p " + std::to_string(port);
    SECURITY_ATTRIBUTES inherit{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    HANDLE null_device = CreateFileA("NUL", GENERIC_WRITE, FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr);
    STARTUPINFOA startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdOutput = null_device;
    startup.hStdError = null_device;
    std::vector<char> line(command.begin(), command.end());
    line.push_back('\0');
    const BOOL ok =
        CreateProcessA(nullptr, line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &info);
    CloseHandle(null_device);
    if (!ok) {
      throw std::runtime_error("cannot start " + command);
    }
  }

  ~Process() {
    TerminateProcess(info.hProcess, 0);
    WaitForSingleObject(info.hProcess, INFINITE);
    CloseHandle(info.hThread);
    CloseHandle(info.hProcess);
  }

  Process(const Process&) = delete;
  Process& operator=(const Process&) = delete;
  Process(Process&&) = delete;
  Process& operator=(Process&&) = delete;
};

#else

struct TestBroker::Process {
  pid_t pid = 0;

  explicit Process(int port) {
    std::string program = ONDOS_MOSQUITTO_EXECUTABLE;
    std::string port_text = std::to_string(port);
    std::string port_flag = "-p";
    std::vector<char*> argv{program.data(), port_flag.data(), port_text.data(), nullptr};
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
    const int rc = posix_spawn(&pid, program.c_str(), &actions, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    if (rc != 0) {
      throw std::runtime_error("cannot start " + program);
    }
  }

  ~Process() {
    kill(pid, SIGTERM);
    int status = 0;
    waitpid(pid, &status, 0);
  }

  Process(const Process&) = delete;
  Process& operator=(const Process&) = delete;
  Process(Process&&) = delete;
  Process& operator=(Process&&) = delete;
};

#endif

TestBroker::TestBroker() : port_(free_port()) {}

TestBroker::~TestBroker() = default;

bool TestBroker::is_available() { return std::string(ONDOS_MOSQUITTO_EXECUTABLE).size() > 0; }

void TestBroker::start() {
  process_ = std::make_unique<Process>(port_);
  const auto limit = std::chrono::steady_clock::now() + kStartLimit;
  while (!accepts_connections(port_)) {
    if (std::chrono::steady_clock::now() > limit) {
      throw std::runtime_error("mosquitto does not accept connections on port " + std::to_string(port_));
    }
    std::this_thread::sleep_for(kRetryPause);
  }
}

void TestBroker::stop() { process_.reset(); }

}  // namespace ondos::testing
