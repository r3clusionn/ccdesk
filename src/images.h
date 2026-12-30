#pragma once
#include <cstdint>
#include <string>
#include <vector>

struct Tex {
  unsigned id = 0;
  int w = 0, h = 0;
  float descent = 0;  // px below the text baseline
  bool failed = false;
  void* imid() const { return (void*)(uintptr_t)id; }
};

namespace images {
Tex upload(const unsigned char* rgba, int w, int h);
void destroy(Tex& t);
const Tex* file(const std::string& path);
// 0 = intrinsic size
const Tex* svg(const std::string& svg_text, float width_px, unsigned rgba_tint = 0);
// thread-safe, no GL
bool rasterize_svg(const std::string& svg_text, int w, int h, std::vector<unsigned char>& rgba_out);
std::string as_png(const std::string& path, const std::string& svg_text = "");  // "" = can't
}  // namespace images
