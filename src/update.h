#pragma once
#include <string>
struct App;
namespace update {
void init(App& app);
void pump(App& app);
void draw_button(float w);
void draw_card(App& app);
void check();
std::string version();
std::string relaunch();
}  // namespace update
