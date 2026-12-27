#include "app/app_window.h"

#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>
#include <implot.h>

#include <iostream>
#include <stdexcept>

#include "app/theme.h"

namespace ondos::control_station {
namespace {

// The size when the window is restored; it opens maximized, the size the design is made for (#327).
constexpr int kWindowWidth = 1280;  // as the Electron app
constexpr int kWindowHeight = 800;
// The smallest window the design still fits in (Arif's prototype on #327).
constexpr int kMinWindowWidth = 1024;
constexpr int kMinWindowHeight = 700;
constexpr char kWindowTitle[] = "Ondos Control Station";
constexpr int kOpenGlMajorVersion = 3;
constexpr int kOpenGlMinorVersion = 3;
constexpr char kGlslVersion[] = "#version 330 core";
constexpr ImVec4 kBackgroundColor = theme::kPaper;
// The fonts of the design (CMake: control-station/cpp/app/fonts).
constexpr char kFontDir[] = ONDOS_CS_FONT_DIR;

void print_glfw_error(int code, const char* description) {
  std::cerr << "cs_app: GLFW error " << code << ": " << description << std::endl;
}

GLFWwindow* create_window() {
  glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, kOpenGlMajorVersion);
  glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, kOpenGlMinorVersion);
  glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
  glfwWindowHint(GLFW_MAXIMIZED, GLFW_TRUE);
  GLFWwindow* window = glfwCreateWindow(kWindowWidth, kWindowHeight, kWindowTitle, nullptr, nullptr);
  if (window == nullptr) {
    throw std::runtime_error("cannot open the window with OpenGL 3.3");
  }
  glfwSetWindowSizeLimits(window, kMinWindowWidth, kMinWindowHeight, GLFW_DONT_CARE, GLFW_DONT_CARE);
  glfwMakeContextCurrent(window);
  // Vsync off: the loop's frame timer sets the frame rate, and a buffer swap that waits for the screen would hold up
  // the bus messages and timers of the loop thread.
  glfwSwapInterval(0);
  return window;
}

}  // namespace

AppWindow::GlfwLibrary::GlfwLibrary() {
  glfwSetErrorCallback(print_glfw_error);
  if (glfwInit() == GLFW_FALSE) {
    throw std::runtime_error("cannot start GLFW (is there a display?)");
  }
}

AppWindow::GlfwLibrary::~GlfwLibrary() { glfwTerminate(); }

AppWindow::ImGuiSession::ImGuiSession(GLFWwindow* window) {
  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImPlot::CreateContext();
  ImPlot::GetStyle().UseLocalTime = true;  // the time axes show the clock of the laptop
  ImPlot::GetStyle().Use24HourClock = true;
  ImPlot::GetStyle().UseISO8601 = true;  // 2026-12-20, not 12/20/26
  ImGuiIO& io = ImGui::GetIO();
  io.IniFilename = nullptr;  // the default layout at every start, no layout file (#327)
  io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
  theme::apply_style();
  theme::load_fonts(kFontDir);
  ImGui_ImplGlfw_InitForOpenGL(window, true);
  if (!ImGui_ImplOpenGL3_Init(kGlslVersion)) {
    ImGui_ImplGlfw_Shutdown();
    ImPlot::DestroyContext();
    ImGui::DestroyContext();
    throw std::runtime_error("cannot start the ImGui OpenGL 3 backend");
  }
}

AppWindow::ImGuiSession::~ImGuiSession() {
  ImGui_ImplOpenGL3_Shutdown();
  ImGui_ImplGlfw_Shutdown();
  ImPlot::DestroyContext();
  ImGui::DestroyContext();
}

AppWindow::AppWindow() : window_(create_window(), glfwDestroyWindow), imgui_(window_.get()) {}

AppWindow::~AppWindow() = default;

bool AppWindow::is_close_requested() const { return glfwWindowShouldClose(window_.get()) != GLFW_FALSE; }

void AppWindow::begin_frame() {
  glfwPollEvents();
  ImGui_ImplOpenGL3_NewFrame();
  ImGui_ImplGlfw_NewFrame();
  ImGui::NewFrame();
}

double AppWindow::screen_refresh_hz() const {
  int window_x = 0;
  int window_y = 0;
  int window_width = 0;
  int window_height = 0;
  glfwGetWindowPos(window_.get(), &window_x, &window_y);
  glfwGetWindowSize(window_.get(), &window_width, &window_height);
  const int centre_x = window_x + window_width / 2;
  const int centre_y = window_y + window_height / 2;
  int monitor_count = 0;
  GLFWmonitor** monitors = glfwGetMonitors(&monitor_count);
  for (int i = 0; i < monitor_count; ++i) {
    int monitor_x = 0;
    int monitor_y = 0;
    glfwGetMonitorPos(monitors[i], &monitor_x, &monitor_y);
    const GLFWvidmode* mode = glfwGetVideoMode(monitors[i]);
    if (mode != nullptr && centre_x >= monitor_x && centre_x < monitor_x + mode->width && centre_y >= monitor_y &&
        centre_y < monitor_y + mode->height) {
      return mode->refreshRate;
    }
  }
  return 0.0;  // off every screen, or no screen reports a video mode (e.g. some Wayland set-ups)
}

void AppWindow::end_frame() {
  ImGui::Render();
  int width = 0;
  int height = 0;
  glfwGetFramebufferSize(window_.get(), &width, &height);
  glViewport(0, 0, width, height);
  glClearColor(kBackgroundColor.x, kBackgroundColor.y, kBackgroundColor.z, kBackgroundColor.w);
  glClear(GL_COLOR_BUFFER_BIT);
  ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
  glfwSwapBuffers(window_.get());
}

}  // namespace ondos::control_station
