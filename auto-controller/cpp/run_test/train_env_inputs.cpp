#include "run_test/train_env_inputs.h"

#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <stdexcept>

namespace ondos::auto_controller::test_runner {
namespace {

namespace fs = std::filesystem;

fs::path repo_dir() { return fs::path(ONDOS_MODULE_DIR).parent_path(); }

}  // namespace

void run_with_inputs(TestContext& t, void (*test)(TestContext&)) {
  try {
    test(t);
  } catch (const RefusedInput& refused) {
    t.check(refused.check, false, refused.detail);
  }
}

std::uint64_t whole_number(const Json& params, const char* name) {
  const Json& value = params.at(name);
  if (!value.is_number_unsigned()) {
    throw std::invalid_argument(std::string(name) + " must be a whole number of at least 0, got " + value.dump());
  }
  return value.get<std::uint64_t>();
}

MazeGrid load_maze(const TestContext& t, const std::string& name) {
  return required("the maze file can be used", [&] {
    const fs::path in_fixture = t.fixture_dir() / fs::u8path(name);
    return MazeGrid::load(fs::exists(in_fixture) ? in_fixture : repo_dir() / fs::u8path(name));
  });
}

TrainEnvConfig load_config() {
  return load_train_env_config(repo_dir() / "auto-controller" / "ai" / "config" / "train_env.json");
}

RefusedInput refused_maze(const MazeGrid& maze, const std::exception& error) {
  return {"TrainEnv accepts maze " + maze.maze_id(), error.what()};
}

std::string number_text(const char* format, double value) {
  constexpr std::size_t kTextSize = 64;
  char text[kTextSize];
  std::snprintf(text, sizeof text, format, value);
  return text;
}

}  // namespace ondos::auto_controller::test_runner
