#pragma once
#include <cstdint>
#include <string>
#include <vector>

struct ImDrawData;
struct GLFWwindow;
struct App;

namespace remote {
inline constexpr int kPort = 47810;

void init(App& a);
void shutdown();

void pump();  // before the frame: messages, connecting, size and scale
void before_frame(GLFWwindow* w);  // before ImGui::NewFrame
void after_new_frame();  // after ImGui::NewFrame
void present(ImDrawData* d, GLFWwindow* w);  // after ImGui::Render
bool animating();

bool serving();
bool active();
float own_scale(float s);  // the scale to save: ours, not the other screen's

// false: do it here
bool set_clipboard(const std::string& s);
bool copy_image(const std::string& png);
bool get_clipboard(std::string& s);
bool clipboard_image(const std::string& to_png);
bool open(const std::string& url_or_path, bool page = false, const std::string& anchor = "");
void notify(const std::string& title, const std::string& body);

void tex_new(unsigned id, int w, int h);
void tex_gone(unsigned id);

bool draw(float W, float H);
bool drop(const std::vector<std::string>& paths);
void show_pc(bool on);
bool showing_pc();
bool have_pc();
void draw_pc_button(float w);
void draw_page(float W);
}  // namespace remote
