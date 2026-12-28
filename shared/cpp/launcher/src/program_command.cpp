#include "program_command.h"

#include <stdexcept>
#include <string_view>
#include <utility>

namespace ondos::launcher {
namespace {

constexpr std::string_view kStationBrokerConfig = "shared/bus/station.conf";

// Where the C++ Vision keeps its variable values (bus fix 3), relative to the repository root, where it runs. Vision
// creates the file at the first change; git ignores it.
constexpr std::string_view kVisionVariablesFile = "vision/cpp/config/vision_variables.json";

constexpr std::string_view kFixPython = "create the virtual environment .venv in the repository root (README)";
constexpr std::string_view kFixNode = "install Node.js and put node on PATH";
constexpr std::string_view kFixMosquitto = "install Mosquitto (README)";
constexpr std::string_view kFixNodePackages = "run npm install in the repository root and in control-station/";
constexpr std::string_view kFixAppBuild = "build the app: npm run build in control-station/";
constexpr std::string_view kFixRepository = "start the launcher from the repository root of an up-to-date checkout";

// Relative to control-station/: tsx is installed in the repository root (package.json), and npm is a .cmd file on
// Windows that cannot be started without a shell.
constexpr std::string_view kTsx = "../node_modules/tsx/dist/cli.mjs";
constexpr std::string_view kElectron = "node_modules/electron/cli.js";

enum class Interpreter { Python, Node };

// A file a script needs, relative to the script's working folder.
struct ScriptFile {
  std::string_view path;
  std::string_view fix;
};

// How a program starts in python mode: as today, before its port.
struct ScriptStart {
  std::string_view program;
  Interpreter interpreter;
  std::string_view working_folder;          // relative to the repository; empty = the repository root
  std::vector<std::string_view> arguments;  // after the interpreter
  std::vector<ScriptFile> required_files;
};

const std::vector<ScriptStart>& script_starts() {
  static const std::vector<ScriptStart> starts = {
      {"bridge", Interpreter::Python, "tilting-platform", {"-m", "bridge"},
       {{"bridge/__main__.py", kFixRepository}}},
      {"vision", Interpreter::Python, "", {"-m", "vision"}, {{"vision/__main__.py", kFixRepository}}},
      {"auto_controller", Interpreter::Python, "", {"auto-controller/auto_controller_app.py"},
       {{"auto-controller/auto_controller_app.py", kFixRepository}}},
      {"game_manager", Interpreter::Node, "control-station", {kTsx, "game-manager/main.ts"},
       {{kTsx, kFixNodePackages}, {"node_modules", kFixNodePackages},
        {"game-manager/main.ts", kFixRepository}}},
      {"cs_app", Interpreter::Node, "control-station", {kElectron, "."},
       {{kElectron, kFixNodePackages}, {"out/main/main.js", kFixAppBuild}}},
      {"recorder", Interpreter::Node, "control-station", {kTsx, "recorder.ts"},
       {{kTsx, kFixNodePackages}, {"node_modules", kFixNodePackages},
        {"recorder.ts", kFixRepository}}},
      {"replay", Interpreter::Python, "",
       {"-m", "shared.tools.replay", "listen", "--recordings", "control-station/recordings"},
       {{"shared/tools/replay/__main__.py", kFixRepository}}},
  };
  return starts;
}

// How a program starts in cpp mode: its executable in cpp_folder (the CMake target) and its working folder. Programs
// without a C++ version yet are listed under their program id; their port corrects the row if needed.
struct CppStart {
  std::string_view program;
  std::string_view target;          // file name without .exe
  std::string_view working_folder;  // relative to the repository; empty = the repository root
};

const std::vector<CppStart>& cpp_starts() {
  static const std::vector<CppStart> starts = {
      {"bridge", "platform_bridge", "tilting-platform"},
      {"vision", "vision", ""},
      {"auto_controller", "auto_controller", ""},
      {"game_manager", "game_manager", "control-station"},
      {"cs_app", "cs_app", "control-station"},
      // It writes recordings/ in its working folder, where replay reads them (control-station/recordings).
      {"recorder", "recorder", "control-station"},
      {"replay", "replay", "control-station"},
  };
  return starts;
}

template <typename Start>
const Start* find_start(const std::vector<Start>& starts, std::string_view program) {
  for (const auto& start : starts) {
    if (start.program == program) {
      return &start;
    }
  }
  return nullptr;
}

std::filesystem::path folder_in(const StationPaths& paths, std::string_view working_folder) {
  return working_folder.empty() ? paths.repository : paths.repository / working_folder;
}

// The hardware settings that are set at start (bus fix 6), the same for every mode.
std::vector<std::string> hardware_arguments(const std::string& program, const LauncherConfig& config) {
  if (program == "bridge") {
    return {"--port", config.serial_port};
  }
  if (program == "vision") {
    return {"--camera", std::to_string(config.camera_index)};
  }
  return {};
}

std::vector<std::string> cpp_arguments(const std::string& program, const LauncherConfig& config) {
  std::vector<std::string> arguments = hardware_arguments(program, config);
  if (program == "vision") {
    arguments.insert(arguments.end(), {"--variables-file", std::string(kVisionVariablesFile)});
  }
  return arguments;
}

// -u: the output reaches the log file at once, not when a buffer is full or never if the program is killed.
std::vector<std::string> python_arguments(std::vector<std::string> arguments) {
  arguments.insert(arguments.begin(), "-u");
  return arguments;
}

RequiredFile interpreter_file(Interpreter interpreter, const StationPaths& paths) {
  if (interpreter == Interpreter::Python) {
    return {paths.python, std::string(kFixPython)};
  }
  return {paths.node, std::string(kFixNode)};
}

ProgramCommand cpp_command(const CppStart& start, const LauncherConfig& config, const StationPaths& paths) {
  const std::filesystem::path executable =
      paths.repository / config.cpp_folder / executable_file_name(start.target);
  const std::string fix = "build the C++ programs (README), or set cpp_folder to where they are";
  return {Command{executable, cpp_arguments(std::string(start.program), config),
                  folder_in(paths, start.working_folder)},
          {{executable, fix}}};
}

ProgramCommand script_command(const ScriptStart& start, const LauncherConfig& config, const StationPaths& paths) {
  const std::filesystem::path folder = folder_in(paths, start.working_folder);
  std::vector<std::string> arguments(start.arguments.begin(), start.arguments.end());
  const std::vector<std::string> hardware = hardware_arguments(std::string(start.program), config);
  arguments.insert(arguments.end(), hardware.begin(), hardware.end());
  if (start.interpreter == Interpreter::Python) {
    arguments = python_arguments(std::move(arguments));
  }
  ProgramCommand command{Command{interpreter_file(start.interpreter, paths).path, arguments, folder}, {}};
  command.required_files.push_back(interpreter_file(start.interpreter, paths));
  for (const auto& file : start.required_files) {
    command.required_files.push_back({folder / file.path, std::string(file.fix)});
  }
  return command;
}

// The script is passed relative to the repository root, where it runs: the argument is UTF-8, and a full path
// could hold characters of the local code page.
ProgramCommand stub_command(const ProgramSetting& setting, const StationPaths& paths) {
  const std::filesystem::path script = paths.repository / setting.stub_script;
  const std::string fix = "set programs." + setting.program + ".stub_script to an existing script";
  return {Command{paths.python, python_arguments({setting.stub_script.u8string()}), paths.repository},
          {interpreter_file(Interpreter::Python, paths), {script, fix}}};
}

std::string missing_file_problem(const std::string& program, const RequiredFile& file) {
  if (file.path.empty()) {
    return program + ": " + file.fix;
  }
  return program + ": " + file.path.lexically_normal().string() + " is missing: " + file.fix;
}

void add_missing_files(const std::string& program, const ProgramCommand& command, std::vector<std::string>& problems) {
  for (const auto& file : command.required_files) {
    if (file.path.empty() || !std::filesystem::exists(file.path)) {
      problems.push_back(missing_file_problem(program, file));
    }
  }
}

}  // namespace

ProgramCommand program_command(const ProgramSetting& setting, const LauncherConfig& config, const StationPaths& paths) {
  if (setting.mode == RunMode::Stub) {
    return stub_command(setting, paths);
  }
  const CppStart* cpp_start = find_start(cpp_starts(), setting.program);
  if (setting.mode == RunMode::Cpp && cpp_start != nullptr) {
    return cpp_command(*cpp_start, config, paths);
  }
  const ScriptStart* script_start = find_start(script_starts(), setting.program);
  if (setting.mode == RunMode::Python && script_start != nullptr) {
    return script_command(*script_start, config, paths);
  }
  throw std::invalid_argument("no command for " + setting.program + " in mode " + std::string(mode_name(setting.mode)));
}

CommandOf program_commands(const StationPaths& paths) {
  return [paths](const ProgramSetting& setting, const LauncherConfig& config) {
    return program_command(setting, config, paths).command;
  };
}

ProgramCommand broker_command(const StationPaths& paths) {
  return {Command{paths.mosquitto, {"-c", std::string(kStationBrokerConfig)}, paths.repository},
          {{paths.mosquitto, std::string(kFixMosquitto)},
           {paths.repository / kStationBrokerConfig, std::string(kFixRepository)}}};
}

std::vector<std::string> start_problems(const LauncherConfig& config, const StationPaths& paths) {
  std::vector<std::string> problems;
  add_missing_files("broker", broker_command(paths), problems);
  for (const auto& setting : config.programs) {
    if (setting.mode != RunMode::Off) {
      add_missing_files(setting.program, program_command(setting, config, paths), problems);
    }
  }
  return problems;
}

}  // namespace ondos::launcher
