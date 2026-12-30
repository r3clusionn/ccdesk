#include "images.h"
#include "remote.h"

#include "gl.h"
#include <lunasvg.h>

#include <cstdint>
#include <cstring>
#include <unordered_map>

#include "plat.h"
#include "util.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_PSD
#define STBI_NO_HDR
#define STBI_NO_PIC
#define STBI_NO_PNM
#include "stb_image.h"
#include "stb_image_write.h"

namespace images {
Tex upload(const unsigned char* rgba, int w, int h) {
  Tex t;
  t.w = w;
  t.h = h;
  glGenTextures(1, &t.id);
  glBindTexture(GL_TEXTURE_2D, t.id);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
  remote::tex_new(t.id, w, h);
  return t;
}

void destroy(Tex& t) {
  if (t.id) glDeleteTextures(1, &t.id), remote::tex_gone(t.id);
  t.id = 0;
}

bool rasterize_svg(const std::string& svg_text, int w, int h, std::vector<unsigned char>& out) {
  auto doc = lunasvg::Document::loadFromData(svg_text);
  if (!doc) return false;
  auto bmp = doc->renderToBitmap(w, h);
  if (bmp.isNull()) return false;
  bmp.convertToRGBA();
  out.resize((size_t)bmp.width() * bmp.height() * 4);
  for (int y = 0; y < bmp.height(); y++)
    memcpy(out.data() + (size_t)y * bmp.width() * 4, bmp.data() + (size_t)y * bmp.stride(), (size_t)bmp.width() * 4);
  return true;
}

namespace {
struct Entry {
  Tex tex;
  double mtime = 0;
};
std::unordered_map<std::string, Entry> g_files;
std::unordered_map<std::string, Tex> g_svgs;
}  // namespace

const Tex* file(const std::string& path) {
  double mt = util::mtime(path);
  auto it = g_files.find(path);
  if (it != g_files.end() && it->second.mtime == mt) return &it->second.tex;
  if (it != g_files.end()) destroy(it->second.tex);
  Entry e;
  e.mtime = mt;
  if (util::ends_with(util::lower(path), ".svg")) {
    auto s = util::read_file(path);
    auto doc = s ? lunasvg::Document::loadFromData(*s) : nullptr;
    if (doc) {
      int w = (int)doc->width(), h = (int)doc->height();
      if (w <= 0 || h <= 0) w = h = 512;
      float scale = w < 900 ? 900.0f / w : 1.0f;
      w = (int)(w * scale);
      h = (int)(h * scale);
      std::vector<unsigned char> px;
      if (rasterize_svg(*s, w, h, px)) e.tex = upload(px.data(), w, h);
      else e.tex.failed = true;
    } else {
      e.tex.failed = true;
    }
  } else {
    int w, h, n;
    unsigned char* px = stbi_load(path.c_str(), &w, &h, &n, 4);
    if (px) {
      e.tex = upload(px, w, h);
      stbi_image_free(px);
    } else {
      e.tex.failed = true;
    }
  }
  auto& slot = g_files[path] = e;
  return &slot.tex;
}

std::string as_png(const std::string& path, const std::string& svg_text) {
  std::string l = util::lower(path), out = util::home() + "/.cache/ccdesk/copy.png";
  if (util::ends_with(l, ".png")) return util::exists(path) ? path : "";
  util::mkdirs(util::dirname(out));
  if (path.empty() || util::ends_with(l, ".svg")) {
    std::string src = path.empty() ? svg_text : util::read_file(path).value_or("");
    auto doc = lunasvg::Document::loadFromData(src);
    if (!doc) return "";
    float w = doc->width(), h = doc->height();
    if (w <= 0 || h <= 0) w = h = 512;
    float scale = std::min(w < 900 ? 900 / w : 1.0f, 4000 / std::max(w, h));
    std::vector<unsigned char> px;
    int W = (int)(w * scale), H = (int)(h * scale);
    if (W <= 0 || H <= 0 || !rasterize_svg(src, W, H, px)) return "";
    return stbi_write_png(out.c_str(), W, H, 4, px.data(), W * 4) ? out : "";
  }
  int w, h, n;
  unsigned char* px = stbi_load(path.c_str(), &w, &h, &n, 4);
  if (!px) return "";
  bool ok = stbi_write_png(out.c_str(), w, h, 4, px, w * 4);
  stbi_image_free(px);
  return ok ? out : "";
}

const Tex* svg(const std::string& text, float width_px, unsigned tint) {
  std::string key = std::to_string((int)width_px) + ":" + std::to_string(tint) + ":" + text;
  auto it = g_svgs.find(key);
  if (it != g_svgs.end()) return &it->second;
  Tex t;
  std::string src = text;
  if (tint) {
    char hex[8];
    snprintf(hex, sizeof hex, "#%02x%02x%02x", tint & 0xFF, (tint >> 8) & 0xFF, (tint >> 16) & 0xFF);
    src = util::replace_all(src, "currentColor", hex);
  }
  auto doc = lunasvg::Document::loadFromData(src);
  if (!doc || doc->width() <= 0) {
    t.failed = true;
  } else {
    float w = doc->width(), h = doc->height();
    float target = width_px > 0 ? width_px : w;
    if (target > 2400) target = 2400;
    int W = (int)target, H = (int)(h * target / w);
    std::vector<unsigned char> px;
    if (W > 0 && H > 0 && rasterize_svg(src, W, H, px)) t = upload(px.data(), W, H);
    else t.failed = true;
  }
  if (g_svgs.size() > 400) {
    for (auto& [k, v] : g_svgs) destroy(v);
    g_svgs.clear();
  }
  return &(g_svgs[key] = t);
}

}  // namespace images
