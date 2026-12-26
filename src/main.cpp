#define GLAD_GL_IMPLEMENTATION
#include "gl.h"
#include <GLFW/glfw3.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <vector>

#include "app.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"
#include "imgui_internal.h"
#include "implot.h"
#include "proc.h"
#include "settings_ui.h"

GLFWwindow* g_window = nullptr;

void vt_shutdown();
void drafts_install_crash_handler();
// Why the main loop woke up. Only kNow and kPicture are drawn at once.
enum { kNow = 1, kOutput = 2, kMoves = 4, kPicture = 8 };
static std::atomic<int> g_why{0};
static void wake(int why) { g_why |= why, glfwPostEmptyEvent(); }
void wake_ui() { wake(kNow); }
void wake_output() { wake(kOutput); }    // text from a chat or a command
void wake_moves() { wake(kMoves); }      // the mouse moves or scrolls on the linked laptop
void wake_picture() { wake(kPicture); }  // the linked PC sent a picture

static App app;

static void on_drop(GLFWwindow*, int n, const char** paths) {
  std::vector<std::string> files(paths, paths + n);
  if (remote::drop(files)) return;
  Session* s = app.cur();
  if (!s) return;
  app.add_attachments(app.composers[s], files);
  app.view = View::Chat;
}

static void on_focus(GLFWwindow*, int f) {
  if (!remote::active()) app.focused = f != 0;
}

static GLFWwindow* open_window() {
  if (plat::win) {
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_MAXIMIZED, GLFW_TRUE);
  } else {
    glfwWindowHint(GLFW_CONTEXT_CREATION_API, GLFW_EGL_CONTEXT_API);
    glfwWindowHint(GLFW_CLIENT_API, GLFW_OPENGL_ES_API);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
  }
  glfwWindowHintString(GLFW_X11_CLASS_NAME, "ccdesk");
  glfwWindowHintString(GLFW_X11_INSTANCE_NAME, "ccdesk");
  int w = 1600, h = 1000;
  if (GLFWmonitor* mon = glfwGetPrimaryMonitor()) {
    int x, y, mw = 0, mh = 0;
    glfwGetMonitorWorkarea(mon, &x, &y, &mw, &mh);
    if (mw > 0 && mh > 0) w = mw * 4 / 5, h = mh * 4 / 5;
  }
  GLFWwindow* win = glfwCreateWindow(w, h, "CCDesk", nullptr, nullptr);
  if (!win) {
    glfwWindowHint(GLFW_CONTEXT_CREATION_API, GLFW_NATIVE_CONTEXT_API);
    win = glfwCreateWindow(w, h, "CCDesk", nullptr, nullptr);
  }
  return win;
}

int main(int argc, char** argv) {
  if (argc == 2 && std::string(argv[1]) == "--version") return printf("%s\n", update::version().c_str()), 0;
  if (argc == 3 && std::string(argv[1]) == "--record") return plat::record_main(argv[2]);
  plat::init();
  drafts_install_crash_handler();
  glfwSetErrorCallback([](int e, const char* d) { fprintf(stderr, "glfw %d: %s\n", e, d); });
#ifndef _WIN32
  glfwInitHint(GLFW_PLATFORM, GLFW_PLATFORM_X11);
#endif
  if (!glfwInit()) return plat::fatal("CCDesk couldn't start: no display found."), 1;
  g_window = open_window();
  if (!g_window) return plat::fatal("CCDesk couldn't open its window (OpenGL 3.3 is needed). Update the graphics driver."), 1;
  glfwMakeContextCurrent(g_window);
#ifdef _WIN32
  if (!gladLoadGL(glfwGetProcAddress)) return plat::fatal("CCDesk needs OpenGL 3.3. Update the graphics driver."), 1;
#endif
  plat::style_window(g_window);
  glfwSwapInterval(0);  // vsync can block for 500 ms on X11 without a compositor, so the loop paces itself
  glfwSetDropCallback(g_window, on_drop);
  glfwSetWindowFocusCallback(g_window, on_focus);

  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImPlot::CreateContext();
  ImGuiIO& io = ImGui::GetIO();
  io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
  io.IniFilename = nullptr;
  io.ConfigInputTextCursorBlink = true;
  ImGui_ImplGlfw_InitForOpenGL(g_window, true);
  ImGui_ImplOpenGL3_Init(GLSL_HEADER);

  Proc::on_output = wake_output;
  app.init();
  remote::init(app);
  update::init(app);
  theme::load_fonts(theme::scale);
  theme::compact = app.store.cfg.value("compact", false);
  theme::text_pt = theme::compact ? 13.0f : 15.0f;
  theme_load(app.store.cfg);
  theme::apply_style(theme::scale);
  float styled_scale = theme::scale;

  double busy_until = 0, drawn = 0;
  while (!glfwWindowShouldClose(g_window)) {
    // ImGui opens popups a frame after the click, so keep drawing for a moment after any input.
    double t = util::now();
    bool quick = remote::animating() || t < busy_until || io.MouseDown[0];
    bool moving = remote::showing_pc() ? !app.toasts.empty() : app.animating();  // the PC's picture covers our spinners
    double pause = ui::wheel_moving() ? 1.0 / 120 : quick ? 1.0 / 60 : moving ? 1.0 / 20 : 0.5;
    glfwWaitEventsTimeout(pause);
    // Without input, a working chat's spinner and text are drawn 20 times a second at most.
    int why;
    for (;;) {
      why = g_why | (ImGui::GetCurrentContext()->InputEventsQueue.empty() ? 0 : kNow);
      double every = why & (kNow | kPicture) ? 0 : why & kMoves ? (ui::wheel_moving() ? 1.0 / 120 : 1.0 / 60) : why & kOutput && pause > 0.04 ? 1.0 / 20 : 0;
      double left = drawn + every - util::now();
      if (left <= 0.001) break;
      glfwWaitEventsTimeout(left);
    }
    why |= g_why.exchange(0);
    if (why & (kNow | kMoves) || (!why && util::now() - t < pause - 0.002)) busy_until = util::now() + 0.3;  // !why: a window event
    drawn = util::now();
    plat::resync_held(g_window);
    app.pump();
    remote::pump();
    update::pump(app);
    if (theme::scale != styled_scale || theme::style_dirty) {
      theme::apply_style(theme::scale);
      styled_scale = theme::scale;
    }
    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    remote::before_frame(g_window);
    ui::smooth_wheel(remote::showing_pc());
    ImGui::NewFrame();
    remote::after_new_frame();
    app.frame(io.DisplaySize.x, io.DisplaySize.y);
    ImGui::Render();
    remote::present(ImGui::GetDrawData(), g_window);
    int fw, fh;
    glfwGetFramebufferSize(g_window, &fw, &fh);
    glViewport(0, 0, fw, fh);
    ImVec4 bg = theme::v4(theme::bg);
    glClearColor(bg.x, bg.y, bg.z, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    glfwSwapBuffers(g_window);
  }

  remote::shutdown();
  app.shutdown();
  ImGui_ImplOpenGL3_Shutdown();
  ImGui_ImplGlfw_Shutdown();
  ImPlot::DestroyContext();
  vt_shutdown();
  util::write_flush();
  Proc::finish_all();  // before a restart opens the same chats again
  ImGui::DestroyContext();
  glfwDestroyWindow(g_window);
  glfwTerminate();
  if (std::string me = update::relaunch(); !me.empty()) plat::relaunch(me);
  return 0;
}
