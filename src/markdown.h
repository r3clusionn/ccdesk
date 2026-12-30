#pragma once
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "imgui.h"

namespace md {
struct Opts {
  float size = 0;  // body text px (0 = theme default)
  ImU32 color = 0;  // body text color (0 = theme text)
  bool compact = false;  // tighter spacing (tool output, side panels)
  bool breaks = false;  // a new line stays a new line (what you typed)
};

struct Hooks {
  std::function<void(const std::string& html, const std::string& title)> open_html;
  std::function<void(const std::string& mermaid)> open_mermaid;
  std::function<void(const std::string& path)> open_path;
  std::function<void(const std::string& url)> open_link;
};
extern Hooks hooks;

float render(const std::string& text, int version, std::shared_ptr<void>& cache, float width, const Opts& o = {});
// The width its text needs to break no line that fits into `max` (for a bubble around it).
float fit_width(const std::string& text, int version, std::shared_ptr<void>& cache, float max, const Opts& o = {});

void code_block(const std::string& code, const std::string& lang, float width, std::shared_ptr<void>& cache,
                int version, float max_height = 0);

void sel_begin();
void sel_end();
bool sel_dragging();
void sel_item(int i, float screen_top);
bool sel_needs(float screen_y, float h);  // h < 0: height unknown

struct FindHit { int item; ImVec2 a, b; };
void find_set(const std::string& q);
void find_item(int item);
const std::vector<FindHit>& find_hits();
size_t find_in(const std::string& hay, const std::string& q, size_t from);  // case-insensitive, npos if none

bool sel_any();
void invalidate_all();

}  // namespace md
