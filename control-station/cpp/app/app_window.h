// The app's window (PORTING.md section 6): GLFW, an OpenGL 3.3 context and Dear ImGui with docking. Everything runs
// in the loop thread; main.cpp draws one frame per tick of a loop timer.
#pragma once

#include <memory>

struct GLFWwindow;

namespace ondos::control_station {

class AppWindow {
 public:
  // Throws std::runtime_error when there is no display or no OpenGL 3.3.
  AppWindow();
  ~AppWindow();
  AppWindow(const AppWindow&) = delete;
  AppWindow& operator=(const AppWindow&) = delete;
  AppWindow(AppWindow&&) = delete;
  AppWindow& operator=(AppWindow&&) = delete;

  // The window's close button was pressed.
  [[nodiscard]] bool is_close_requested() const;
  // Forgets the press, so that the window stays open and a new press counts again.
  void clear_close_request();
  // Restores the window when it is minimized and puts it in front, so that the operator sees it.
  void bring_to_front();

  // Reads the input, follows the display scale of the screen the window is on, and starts an ImGui frame.
  void begin_frame();
  // Draws the frame and shows it.
  void end_frame();

  // Refresh rate of the screen the window's centre is on, in Hz; 0 when it is not known (E-T14 prints it).
  [[nodiscard]] double screen_refresh_hz() const;

 private:
  // glfwInit and glfwTerminate.
  struct GlfwLibrary {
    GlfwLibrary();
    ~GlfwLibrary();
    GlfwLibrary(const GlfwLibrary&) = delete;
    GlfwLibrary& operator=(const GlfwLibrary&) = delete;
  };

  // The ImGui context and its GLFW and OpenGL 3 backends.
  struct ImGuiSession {
    explicit ImGuiSession(GLFWwindow* window);
    ~ImGuiSession();
    ImGuiSession(const ImGuiSession&) = delete;
    ImGuiSession& operator=(const ImGuiSession&) = delete;
  };

  // Destroyed in reverse order: ImGui, then the window, then GLFW.
  GlfwLibrary glfw_;
  std::unique_ptr<GLFWwindow, void (*)(GLFWwindow*)> window_;
  ImGuiSession imgui_;
};

}  // namespace ondos::control_station
