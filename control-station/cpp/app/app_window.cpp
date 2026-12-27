#include "app/app_window.h"

#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>
#include <implot.h>

#include <algorithm>
#include <iostream>
#include <stdexcept>

#include "app/theme.h"

namespace ondos::control_station {
namespace {

// The size when the window is restored; it opens maximized, the size the design is made for (#327).
constexpr int kWindowWidth = 1280;  // as the Electron app
constexpr int kWindowHeight = 800;
// The smallest window the design still fits in (Arif's prototype on #327), at a display scale of 100 %.
constexpr int kMinWindowWidth = 1024;
constexpr int kMinWindowHeight = 700;
constexpr char kWindowTitle[] = "Ondos Control Station";
constexpr int kOpenGlMajorVersion = 3;
constexpr int kOpenGlMinorVersion = 3;
constexpr char kGlslVersion[] = "#version 330 core";
constexpr ImVec4 kBackgroundColor = theme::kPage;
// The fonts of the design (CMake: control-station/cpp/app/fonts).
constexpr char kFontDir[] = ONDOS_CS_FONT_DIR;

// The screen's display scale (Windows: 150 % is 1.5); the window's sizes are pixels at 100 %.
float display_scale(GLFWwindow* window) {
  float x_scale = 1.0F;
  float y_scale = 1.0F;
  glfwGetWindowContentScale(window, &x_scale, &y_scale);
  return x_scale > 0.0F ? x_scale : 1.0F;
}

int scaled_pixels(int size, float scale) { return static_cast<int>(static_cast<float>(size) * scale); }

// The smallest window at the screen's scale, but never larger than the screen without its task bar.
void set_min_size(GLFWwindow* window, float scale) {
  int min_width = scaled_pixels(kMinWindowWidth, scale);
  int min_height = scaled_pixels(kMinWindowHeight, scale);
  if (GLFWmonitor* monitor = glfwGetPrimaryMonitor(); monitor != nullptr) {
    int left = 0;
    int top = 0;
    int width = 0;
    int height = 0;
    glfwGetMonitorWorkarea(monitor, &left, &top, &width, &height);
    min_width = width > 0 ? std::min(min_width, width) : min_width;
    min_height = height > 0 ? std::min(min_height, height) : min_height;
  }
  glfwSetWindowSizeLimits(window, min_width, min_height, GLFW_DONT_CARE, GLFW_DONT_CARE);
}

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
  set_min_size(window, display_scale(window));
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
  theme::apply_style(display_scale(window));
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

void AppWindow::clear_close_request() { glfwSetWindowShouldClose(window_.get(), GLFW_FALSE); }

void AppWindow::bring_to_front() {
  if (glfwGetWindowAttrib(window_.get(), GLFW_ICONIFIED) == GLFW_TRUE) {
    glfwRestoreWindow(window_.get());
  }
  glfwFocusWindow(window_.get());
}

void AppWindow::begin_frame() {
  glfwPollEvents();
  const float scale = display_scale(window_.get());
  if (scale != theme::ui_scale()) {  // moved to another screen, e.g. from the laptop to the projector
    theme::apply_style(scale);
    set_min_size(window_.get(), scale);
  }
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
