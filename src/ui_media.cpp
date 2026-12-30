#include <unistd.h>

#include <algorithm>
#include <cmath>

#include <GLFW/glfw3.h>

#include "settings_ui.h"
#include "app.h"
#include "images.h"
#include "imgui_stdlib.h"
#include "stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

using namespace theme;

extern GLFWwindow* g_window;

namespace {
bool is_image(const std::string& p) {
  std::string l = util::lower(p);
  for (auto e : {".png", ".jpg", ".jpeg", ".gif", ".webp", ".bmp"})
    if (util::ends_with(l, e)) return true;
  return false;
}

std::string media_dir() {
  std::string d = util::home() + "/.cache/ccdesk/paste";
  util::mkdirs(d);
  return d;
}

std::string stamp(const char* prefix, const char* ext) {
  return media_dir() + "/" + prefix + "-" + util::fmt_date(util::now(), "%Y%m%d-%H%M%S") + ext;
}

const char* file_icon(const std::string& p) {
  if (util::is_dir(p)) return IC_FOLDER;
  if (is_image(p)) return IC_IMAGE;
  std::string l = util::lower(p);
  if (util::ends_with(l, ".pdf")) return IC_FILE_PDF;
  for (auto e : {".c", ".h", ".cpp", ".hpp", ".py", ".rs", ".js", ".ts", ".java", ".go", ".sh", ".json", ".lua"})
    if (util::ends_with(l, e)) return IC_CODE;
  return IC_FILE;
}

}  // namespace

FileLook file_look(const std::string& p, bool dir) {
  if (dir) return {IC_FOLDER, ui::tint(6)};
  std::string l = util::lower(p);
  auto is = [&](std::initializer_list<const char*> v) { return std::any_of(v.begin(), v.end(), [&](auto e) { return util::ends_with(l, e); }); };
  if (is({".png", ".jpg", ".jpeg", ".gif", ".webp", ".bmp", ".svg"})) return {IC_IMAGE, ui::tint(4)};
  if (is({".pdf"})) return {IC_FILE_PDF, ui::tint(7)};
  if (is({".md", ".markdown", ".txt"})) return {IC_BOOK, ui::tint(2)};
  if (is({".html", ".htm"})) return {IC_GLOBE, ui::tint(1)};
  if (is({".json", ".toml", ".yaml", ".yml", ".ini", ".conf", ".csv", ".xml"})) return {IC_LIST, ui::tint(5)};
  if (is({".step", ".stp", ".stl", ".3mf", ".glb", ".gltf"})) return {IC_CUBE, ui::tint(8)};
  if (is({".c", ".h", ".cpp", ".cc", ".hpp", ".py", ".rs", ".js", ".ts", ".java", ".kt", ".go", ".sh", ".lua", ".gradle"})) return {IC_CODE, ui::tint(0)};
  return {IC_FILE, dim};
}

namespace {
struct Picker {
  bool open = false, images_only = false;
  std::string dir, filter;
  std::vector<std::string> sel;
  std::function<void(const std::vector<std::string>&)> done;
} g_pick;

struct Stroke {
  int tool;
  ImU32 col;
  float width;
  std::vector<ImVec2> pts;
};
struct Annot {
  bool open = false;
  std::string path;
  int w = 0, h = 0;
  std::vector<Stroke> strokes;
  int tool = 1;
  int color = 0;
  float width = 6;
  bool cropping = false;
  ImVec4 crop{0, 0, 0, 0};
  std::function<void(const std::string&)> done;
} g_ann;

const ImU32 kAnnColors[] = {IM_COL32(0xf0, 0x40, 0x40, 255), IM_COL32(0xff, 0xd0, 0x30, 255),
                            IM_COL32(0x40, 0xd0, 0x70, 255), IM_COL32(0x40, 0x9c, 0xff, 255),
                            IM_COL32(0xff, 0xff, 0xff, 255), IM_COL32(0x10, 0x10, 0x10, 255)};

void blend(std::vector<unsigned char>& px, int w, int h, int x, int y, ImU32 c, float a) {
  if (x < 0 || y < 0 || x >= w || y >= h) return;
  unsigned char* p = &px[((size_t)y * w + x) * 4];
  float r = (c & 0xff) / 255.f, g = ((c >> 8) & 0xff) / 255.f, b = ((c >> 16) & 0xff) / 255.f;
  p[0] = (unsigned char)(p[0] * (1 - a) + r * 255 * a);
  p[1] = (unsigned char)(p[1] * (1 - a) + g * 255 * a);
  p[2] = (unsigned char)(p[2] * (1 - a) + b * 255 * a);
  p[3] = 255;
}
void seg(std::vector<unsigned char>& px, int w, int h, ImVec2 a, ImVec2 b, float rad, ImU32 c, float alpha_) {
  int x0 = (int)std::floor(std::min(a.x, b.x) - rad - 1), x1 = (int)std::ceil(std::max(a.x, b.x) + rad + 1);
  int y0 = (int)std::floor(std::min(a.y, b.y) - rad - 1), y1 = (int)std::ceil(std::max(a.y, b.y) + rad + 1);
  ImVec2 d(b.x - a.x, b.y - a.y);
  float l2 = d.x * d.x + d.y * d.y;
  for (int y = std::max(0, y0); y <= std::min(h - 1, y1); y++)
    for (int x = std::max(0, x0); x <= std::min(w - 1, x1); x++) {
      float t = l2 > 0 ? std::clamp(((x - a.x) * d.x + (y - a.y) * d.y) / l2, 0.f, 1.f) : 0;
      float dx = a.x + d.x * t - x, dy = a.y + d.y * t - y;
      float dist = std::sqrt(dx * dx + dy * dy);
      float cov = std::clamp(rad + 0.5f - dist, 0.f, 1.f);
      if (cov > 0) blend(px, w, h, x, y, c, cov * alpha_);
    }
}
void arrow_head(ImVec2 a, ImVec2 b, float size, ImVec2& l, ImVec2& r) {
  ImVec2 d(b.x - a.x, b.y - a.y);
  float len = std::max(1.f, std::sqrt(d.x * d.x + d.y * d.y));
  d.x /= len;
  d.y /= len;
  ImVec2 n(-d.y, d.x);
  l = ImVec2(b.x - d.x * size + n.x * size * 0.6f, b.y - d.y * size + n.y * size * 0.6f);
  r = ImVec2(b.x - d.x * size - n.x * size * 0.6f, b.y - d.y * size - n.y * size * 0.6f);
}

std::string export_annotated() {
  int w, h, n;
  unsigned char* data = stbi_load(g_ann.path.c_str(), &w, &h, &n, 4);
  if (!data) return "";
  std::vector<unsigned char> px(data, data + (size_t)w * h * 4);
  stbi_image_free(data);
  for (auto& s : g_ann.strokes) {
    float rad = s.width * 0.5f;
    if (s.tool == 0 || s.tool == 3) {
      float a = s.tool == 3 ? 0.35f : 1.f;
      float r = s.tool == 3 ? rad * 3 : rad;
      for (size_t i = 1; i < s.pts.size(); i++) seg(px, w, h, s.pts[i - 1], s.pts[i], r, s.col, a);
    } else if (s.tool == 1 && s.pts.size() >= 2) {
      ImVec2 a = s.pts.front(), b = s.pts.back(), l, r;
      seg(px, w, h, a, b, rad, s.col, 1);
      arrow_head(a, b, s.width * 4, l, r);
      seg(px, w, h, b, l, rad, s.col, 1);
      seg(px, w, h, b, r, rad, s.col, 1);
    } else if (s.tool == 2 && s.pts.size() >= 2) {
      ImVec2 a = s.pts.front(), b = s.pts.back();
      seg(px, w, h, a, ImVec2(b.x, a.y), rad, s.col, 1);
      seg(px, w, h, ImVec2(b.x, a.y), b, rad, s.col, 1);
      seg(px, w, h, b, ImVec2(a.x, b.y), rad, s.col, 1);
      seg(px, w, h, ImVec2(a.x, b.y), a, rad, s.col, 1);
    }
  }
  int cx0 = 0, cy0 = 0, cw = w, ch = h;
  if (g_ann.crop.z > g_ann.crop.x + 4 && g_ann.crop.w > g_ann.crop.y + 4) {
    cx0 = std::clamp((int)g_ann.crop.x, 0, w - 1);
    cy0 = std::clamp((int)g_ann.crop.y, 0, h - 1);
    cw = std::clamp((int)g_ann.crop.z, cx0 + 1, w) - cx0;
    ch = std::clamp((int)g_ann.crop.w, cy0 + 1, h) - cy0;
  }
  std::string out = stamp("annotated", ".png");
  int ok = stbi_write_png(out.c_str(), cw, ch, 4, &px[((size_t)cy0 * w + cx0) * 4], w * 4);
  return ok ? out : "";
}

}  // namespace

std::string App::take_screenshot() {
  int w = 0, h = 0;
  std::vector<unsigned char> px;
  if (!plat::grab_screen(w, h, px)) return "";
  std::string out = stamp("screenshot", ".png");
  if (!stbi_write_png(out.c_str(), w, h, 4, px.data(), w * 4)) return "";
  return out;
}

std::string App::camera_device() {
  for (int i = 0; i < 4; i++) {
    std::string d = "/dev/video" + std::to_string(i);
    if (util::exists(d)) return d;
  }
  return "";
}

void App::capture_camera(std::function<void(const std::string&)> done) {
  std::string dev = camera_device();
  std::string ff = util::find_exe("ffmpeg");
  if (dev.empty() || ff.empty()) {
    toast(dev.empty() ? "No camera found (no /dev/video device)." : "ffmpeg is needed for the camera.", warn);
    return;
  }
  std::string out = stamp("camera", ".jpg");
  run_job("camera", {ff, "-loglevel", "error", "-f", "v4l2", "-i", dev, "-frames:v", "1", "-y", out}, 0,
          util::home(), [this, out, done](bool ok, const std::string& err) {
            if (ok && util::fsize(out) > 0) done(out);
            else toast("Camera capture failed: " + util::ellipsize(util::trim(err), 120), bad);
          });
}

void App::open_picker(bool images_only, std::function<void(const std::vector<std::string>&)> done) {
  g_pick = Picker{};
  g_pick.open = true;
  g_pick.images_only = images_only;
  std::string last = store.cfg.value(images_only ? "picker_dir_images" : "picker_dir", std::string());
  g_pick.dir = util::is_dir(last) ? last
               : images_only && util::is_dir(util::home() + "/Pictures") ? util::home() + "/Pictures"
                                                                         : (util::is_dir(project) ? project : util::home());
  g_pick.done = std::move(done);
}

void App::draw_picker() {
  if (g_pick.open) {
    ImGui::OpenPopup("##picker");
    g_pick.open = false;
  }
  float ts = text_size();
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSize(ImVec2(S(900), S(720)));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(20), S(18)));
  if (!ImGui::BeginPopupModal("##picker", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoTitleBar)) {
    ImGui::PopStyleVar();
    return;
  }
  auto& P = g_pick;
  ui::dialog_head(P.images_only ? IC_IMAGE : IC_FILE, ui::tint(P.images_only ? 5 : 0), P.images_only ? "Choose photos" : "Choose files",
                  "Click to select, several at once is fine. Double-click takes that one right away.");
  ImGui::Dummy(ImVec2(0, S(2)));
  static double moved = 0;  // the second click of a double click must not pick a file
  std::string was = P.dir;
  struct Place {
    const char* label;
    std::string path;
  } places[] = {{"Home", util::home()},
                {"Project", project},
                {"Pictures", util::home() + "/Pictures"},
                {"Downloads", util::home() + "/Downloads"},
                {"Screenshots", media_dir()}};
  bool first = true;
  for (auto& pl : places) {
    if (!util::is_dir(pl.path)) continue;
    if (!first) ui::chip_line(pl.label);
    first = false;
    if (ui::chip(pl.label, pl.label, P.dir == pl.path)) P.dir = pl.path;
  }
  if (ui::icon_button("up", IC_ARROW_UP, "Up one folder", false, ts * 0.9f) && P.dir != "/") P.dir = util::dirname(P.dir);
  ImGui::SameLine();
  ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - S(260));
  ImGui::InputText("##dir", &P.dir);
  ImGui::SameLine();
  ui::search_box("f", "Find a file", &P.filter, -1);

  float cancel_w = ui::text_w("Cancel", F.ui, 0) + ImGui::GetStyle().FramePadding.x * 2 + ImGui::GetStyle().ItemSpacing.x;
  auto names = util::list_dir(P.dir);
  std::vector<std::string> dirs, files;
  for (auto& n : names) {
    if (n.starts_with(".")) continue;
    if (!P.filter.empty() && !util::icontains(n, P.filter)) continue;
    std::string p = P.dir + (P.dir.ends_with("/") ? "" : "/") + n;
    if (util::is_dir(p)) dirs.push_back(n);
    else if (!P.images_only || is_image(p)) files.push_back(n);
  }
  std::sort(files.begin(), files.end(), [&](auto& a, auto& b) {
    return util::mtime(P.dir + "/" + a) > util::mtime(P.dir + "/" + b);
  });
  ImGui::BeginChild("##pl", ImVec2(0, -S(56)), ImGuiChildFlags_Borders);
  ui::vscroll_only();
  for (auto& d : dirs) {
    ui::Row r;
    r.icon = IC_FOLDER, r.col = ui::tint_for(d);
    if (ui::row(("d" + d).c_str(), d.c_str(), r)) P.dir = P.dir + (P.dir.ends_with("/") ? "" : "/") + d;
  }
  if (P.dir != was) moved = ImGui::GetTime();
  bool dbl = ImGui::IsMouseDoubleClicked(0) && ImGui::GetTime() - moved > 0.6;
  if (dirs.empty() && files.empty())
    ui::text(!P.filter.empty() ? "Nothing here has that in its name." : P.images_only ? "No pictures in this folder." : "This folder is empty.", F.ui, ts * 0.88f, faint);
  auto toggle = [&](const std::string& p) {
    auto it = std::find(P.sel.begin(), P.sel.end(), p);
    if (it == P.sel.end()) P.sel.push_back(p);
    else P.sel.erase(it);
  };
  if (P.images_only) {
    float cell = S(150);
    int cols = std::max(1, (int)(ImGui::GetContentRegionAvail().x / (cell + S(8))));
    int i = 0;
    for (auto& f : files) {
      std::string p = P.dir + "/" + f;
      if (i % cols) ImGui::SameLine(0, S(8));
      ImGui::PushID(p.c_str());
      ImVec2 q = ImGui::GetCursorScreenPos();
      bool on = std::find(P.sel.begin(), P.sel.end(), p) != P.sel.end();
      if (ImGui::InvisibleButton("c", ImVec2(cell, cell + ts * 1.3f))) toggle(p);
      if (ImGui::IsItemHovered() && dbl) {
        P.sel = {p};
        ImGui::PopID();
        goto finish;
      }
      {
        auto* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(q, ImVec2(q.x + cell, q.y + cell), panel2, S(8));
        if (ImGui::IsRectVisible(q, ImVec2(q.x + cell, q.y + cell))) {
          const Tex* t = images::file(p);
          if (t && !t->failed && t->w > 0) {
            float sc = std::min(cell / t->w, cell / t->h);
            float iw = t->w * sc, ih = t->h * sc;
            ImVec2 o(q.x + (cell - iw) * 0.5f, q.y + (cell - ih) * 0.5f);
            dl->AddImageRounded((ImTextureID)t->imid(), o, ImVec2(o.x + iw, o.y + ih), ImVec2(0, 0), ImVec2(1, 1),
                                IM_COL32_WHITE, S(6));
          }
        }
        if (on) {
          dl->AddRect(q, ImVec2(q.x + cell, q.y + cell), accent, S(8), 0, S(3));
          dl->AddCircleFilled(ImVec2(q.x + cell - S(14), q.y + S(14)), S(10), accent);
          dl->AddText(F.ui, ts * 0.8f, ImVec2(q.x + cell - S(19), q.y + S(6)), on_accent, IC_CHECK);
        }
        dl->AddText(F.ui, ts * 0.72f, ImVec2(q.x, q.y + cell + S(3)), dim, util::ellipsize(f, 22).c_str());
      }
      ImGui::PopID();
      i++;
    }
  } else {
    for (auto& f : files) {
      std::string p = P.dir + "/" + f;
      bool on = std::find(P.sel.begin(), P.sel.end(), p) != P.sel.end();
      int64_t sz = util::fsize(p);
      std::string facts = (sz > 1 << 20 ? std::to_string(sz >> 20) + " MB" : std::to_string(std::max<int64_t>(1, sz >> 10)) + " KB") + "   " +
                          util::fmt_date(util::mtime(p), "%b %d");
      FileLook k = file_look(p, false);
      ui::Row r;
      r.icon = k.icon, r.col = k.col, r.sel = on, r.right = facts.c_str();
      if (ui::row(("f" + f).c_str(), f.c_str(), r)) toggle(p);
      if (ImGui::IsItemHovered() && dbl) {
        P.sel = {p};
        goto finish;
      }
    }
  }
  ImGui::EndChild();
  ImGui::Dummy(ImVec2(0, S(4)));
  ImGui::AlignTextToFramePadding();
  ui::text(P.sel.empty() ? "Nothing selected" : (std::to_string(P.sel.size()) + " selected").c_str(), F.ui, ts * 0.85f, P.sel.empty() ? faint : dim);
  ImGui::SameLine();
  ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.f, ImGui::GetContentRegionAvail().x - S(150) - cancel_w));
  if (ui::ghost_button("Cancel") || ui::esc()) {
    ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    ImGui::PopStyleVar();
    return;
  }
  ImGui::SameLine();
  if (ui::button(IC_CHECK "  Attach", ImVec2(S(150), 0), true, !P.sel.empty())) {
  finish:
    store.cfg[P.images_only ? "picker_dir_images" : "picker_dir"] = P.dir;
    auto sel = P.sel;
    auto done = P.done;
    ImGui::CloseCurrentPopup();
    if (done) done(sel);
  }
  ImGui::EndPopup();
  ImGui::PopStyleVar();
}

void App::open_annotator(const std::string& path, std::function<void(const std::string&)> done) {
  int w, h, n;
  if (!stbi_info(path.c_str(), &w, &h, &n)) {
    toast("Can't open that image.", bad);
    return;
  }
  g_ann = Annot{};
  g_ann.open = true;
  g_ann.path = path;
  g_ann.w = w;
  g_ann.h = h;
  g_ann.width = std::max(3.f, std::min(w, h) / 220.f);
  g_ann.done = std::move(done);
}

void App::draw_annotator() {
  if (g_ann.open) {
    ImGui::OpenPopup("##annot");
    g_ann.open = false;
  }
  float ts = text_size();
  ImVec2 vs = ImGui::GetMainViewport()->Size;
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSize(ImVec2(vs.x * 0.86f, vs.y * 0.88f));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(18), S(14)));
  if (!ImGui::BeginPopupModal("##annot", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoTitleBar)) {
    ImGui::PopStyleVar();
    return;
  }
  auto& A = g_ann;
  const char* tools[] = {IC_PENCIL "  Pen", IC_ARROW_RIGHT "  Arrow", IC_SQUARE "  Box", IC_HIGHLIGHT "  Highlight",
                         IC_CROP "  Crop"};
  int tsel = A.cropping ? 4 : A.tool;
  if (ui::segmented("tools", &tsel, tools, 5, std::min(S(620), ImGui::GetContentRegionAvail().x - ts * 9.6f - S(260)))) {
    A.cropping = tsel == 4;
    if (!A.cropping) A.tool = tsel;
  }
  ImGui::SameLine(0, S(16));
  for (int i = 0; i < 6; i++) {
    ImGui::PushID(i);
    ImVec2 q = ImGui::GetCursorScreenPos();
    float d = ts * 1.6f;
    if (ImGui::InvisibleButton("c", ImVec2(d, d))) A.color = i;
    auto* dl = ImGui::GetWindowDrawList();
    dl->AddCircleFilled(ImVec2(q.x + d / 2, q.y + d / 2 + S(4)), d * 0.38f, kAnnColors[i]);
    if (A.color == i) dl->AddCircle(ImVec2(q.x + d / 2, q.y + d / 2 + S(4)), d * 0.5f, text, 0, S(2));
    ImGui::SameLine(0, S(2));
    ImGui::PopID();
  }
  ImGui::SameLine(0, S(12));
  char px[16];
  snprintf(px, sizeof px, "%.0f px", A.width);
  ImGui::SetNextItemWidth(S(210));
  sui::slider(&A.width, 2, 40, true, px);

  ImVec2 avail = ImGui::GetContentRegionAvail();
  avail.y -= S(56);
  const Tex* t = images::file(A.path);
  ImVec2 c0 = ImGui::GetCursorScreenPos();
  float sc = std::min(avail.x / A.w, avail.y / A.h);
  ImVec2 sz(A.w * sc, A.h * sc);
  ImVec2 o(c0.x + (avail.x - sz.x) * 0.5f, c0.y + (avail.y - sz.y) * 0.5f);
  ImGui::InvisibleButton("##canvas", avail);
  auto* dl = ImGui::GetWindowDrawList();
  if (t && !t->failed) dl->AddImage((ImTextureID)t->imid(), o, ImVec2(o.x + sz.x, o.y + sz.y));
  auto to_img = [&](ImVec2 s) { return ImVec2((s.x - o.x) / sc, (s.y - o.y) / sc); };
  auto to_scr = [&](ImVec2 i) { return ImVec2(o.x + i.x * sc, o.y + i.y * sc); };
  ImVec2 m = ImGui::GetIO().MousePos;
  if (ImGui::IsItemActivated()) {
    if (A.cropping) {
      ImVec2 p = to_img(m);
      A.crop = ImVec4(p.x, p.y, p.x, p.y);
    } else {
      A.strokes.push_back({A.tool, kAnnColors[A.color], A.width, {to_img(m)}});
    }
  }
  if (ImGui::IsItemActive()) {
    ImVec2 p = to_img(m);
    if (A.cropping) {
      A.crop.z = p.x;
      A.crop.w = p.y;
    } else if (!A.strokes.empty()) {
      auto& s = A.strokes.back();
      if (s.tool == 0 || s.tool == 3) s.pts.push_back(p);
      else {
        if (s.pts.size() < 2) s.pts.push_back(p);
        else s.pts[1] = p;
      }
    }
  }
  if (ImGui::IsItemDeactivated() && A.cropping) {
    A.crop = ImVec4(std::min(A.crop.x, A.crop.z), std::min(A.crop.y, A.crop.w), std::max(A.crop.x, A.crop.z),
                    std::max(A.crop.y, A.crop.w));
  }
  dl->PushClipRect(o, ImVec2(o.x + sz.x, o.y + sz.y), true);
  for (auto& s : A.strokes) {
    float wpx = s.width * sc;
    if (s.tool == 0 || s.tool == 3) {
      std::vector<ImVec2> pts;
      for (auto& p : s.pts) pts.push_back(to_scr(p));
      ImU32 c = s.tool == 3 ? alpha(s.col, 0.35f) : s.col;
      if (pts.size() >= 2) dl->AddPolyline(pts.data(), (int)pts.size(), c, 0, s.tool == 3 ? wpx * 3 : wpx);
    } else if (s.pts.size() >= 2) {
      ImVec2 a = to_scr(s.pts.front()), b = to_scr(s.pts.back());
      if (s.tool == 1) {
        ImVec2 l, r;
        arrow_head(a, b, wpx * 4, l, r);
        dl->AddLine(a, b, s.col, wpx);
        dl->AddLine(b, l, s.col, wpx);
        dl->AddLine(b, r, s.col, wpx);
      } else {
        dl->AddRect(ImVec2(std::min(a.x, b.x), std::min(a.y, b.y)), ImVec2(std::max(a.x, b.x), std::max(a.y, b.y)),
                    s.col, 0, 0, wpx);
      }
    }
  }
  if (A.crop.z != A.crop.x && A.crop.w != A.crop.y) {
    ImVec2 a = to_scr(ImVec2(std::min(A.crop.x, A.crop.z), std::min(A.crop.y, A.crop.w)));
    ImVec2 b = to_scr(ImVec2(std::max(A.crop.x, A.crop.z), std::max(A.crop.y, A.crop.w)));
    ImU32 shade = IM_COL32(0, 0, 0, 140);
    dl->AddRectFilled(o, ImVec2(o.x + sz.x, a.y), shade);
    dl->AddRectFilled(ImVec2(o.x, b.y), ImVec2(o.x + sz.x, o.y + sz.y), shade);
    dl->AddRectFilled(ImVec2(o.x, a.y), ImVec2(a.x, b.y), shade);
    dl->AddRectFilled(ImVec2(b.x, a.y), ImVec2(o.x + sz.x, b.y), shade);
    dl->AddRect(a, b, IM_COL32_WHITE, 0, 0, S(2));
  }
  dl->PopClipRect();

  ImGui::Dummy(ImVec2(0, S(6)));
  if (ui::ghost_button(IC_UNDO "  Undo") || (ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Z)))
    if (!A.strokes.empty()) A.strokes.pop_back();
  ImGui::SameLine();
  if (ui::ghost_button("Clear")) {
    A.strokes.clear();
    A.crop = ImVec4(0, 0, 0, 0);
  }
  ui::info("Draw on the picture to point things out. Crop keeps only the box you drag. Ctrl+Z takes the last line back.");
  ImGui::SameLine();
  float cancel_w = ui::text_w("Cancel", F.ui, 0) + ImGui::GetStyle().FramePadding.x * 2;
  ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.f, ImGui::GetContentRegionAvail().x - S(220) - ImGui::GetStyle().ItemSpacing.x - cancel_w));
  if (ui::ghost_button("Cancel")) ImGui::CloseCurrentPopup();
  ImGui::SameLine();
  if (ui::button(IC_CHECK "  Use this image", ImVec2(S(220), 0), true)) {
    std::string out = export_annotated();
    if (out.empty()) toast("Couldn't save the annotated image.", bad);
    else if (A.done) A.done(out);
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
  ImGui::PopStyleVar();
}

void App::add_attachments(Composer& c, const std::vector<std::string>& paths) {
  for (auto& p : paths) {
    if (util::is_dir(p)) {
      c.text += (c.text.empty() || c.text.ends_with(" ") || c.text.ends_with("\n") ? "@" : " @") + p + "/ ";
      continue;
    }
    auto& v = is_image(p) ? c.attachments : c.files;
    if (std::find(v.begin(), v.end(), p) == v.end()) v.push_back(p);
  }
  c.focus = true;
}

float App::attachments_height(const Composer& c) {
  return c.attachments.empty() && c.files.empty() ? 0 : S(96);
}

void App::draw_attachments(Composer& c, float w) {
  if (c.attachments.empty() && c.files.empty()) return;
  float ts = text_size();
  float th = S(84);
  ImGui::BeginChild("##att", ImVec2(w, S(92)), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
  auto* dl = ImGui::GetWindowDrawList();
  int remove_img = -1, remove_file = -1;
  bool open_prev = false;  // outside the per-image ID scope, so the popup id matches
  for (size_t i = 0; i < c.attachments.size(); i++) {
    std::string p = c.attachments[i];
    ImGui::PushID((int)i);
    const Tex* t = images::file(p);
    float tw = th;
    if (t && !t->failed && t->h > 0) tw = std::clamp(th * t->w / t->h, th * 0.6f, th * 1.8f);
    ImVec2 q = ImGui::GetCursorScreenPos();
    ImGui::SetNextItemAllowOverlap();  // the buttons drawn on top must get their clicks
    ImGui::InvisibleButton("img", ImVec2(tw, th));
    bool hv = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && ImGui::IsMouseHoveringRect(q, ImVec2(q.x + tw, q.y + th));
    if (ImGui::IsItemClicked()) {
      preview_path = p, open_prev = true;
    }
    dl->AddRectFilled(q, ImVec2(q.x + tw, q.y + th), panel2, S(8));
    if (t && !t->failed)
      dl->AddImageRounded((ImTextureID)t->imid(), q, ImVec2(q.x + tw, q.y + th), ImVec2(0, 0), ImVec2(1, 1),
                          IM_COL32_WHITE, S(8));
    dl->AddRect(q, ImVec2(q.x + tw, q.y + th), alpha(border, 0.8f), S(8));
    if (hv) {
      ImVec2 xb(q.x + tw - S(26), q.y + S(4));
      ImGui::SetCursorScreenPos(xb);
      if (ui::icon_button("x", IC_TIMES, "Remove", false, ts * 0.8f)) remove_img = (int)i;
      ImGui::SetCursorScreenPos(ImVec2(q.x + S(4), q.y + S(4)));
      if (ui::icon_button("an", IC_PENCIL, "Draw on it / crop", false, ts * 0.8f)) {
        size_t idx = i;
        open_annotator(p, [&c, idx](const std::string& out) {
          if (idx < c.attachments.size()) c.attachments[idx] = out;
        });
      }
      ImGui::SetCursorScreenPos(ImVec2(q.x + S(4), q.y + th - S(26)));
      if (ui::icon_button("big", IC_EXPAND, "Expand", false, ts * 0.8f)) {
        preview_path = p, open_prev = true;
      }
    }
    ImGui::SetCursorScreenPos(ImVec2(q.x + tw + S(8), q.y));
    ImGui::PopID();
  }
  for (size_t i = 0; i < c.files.size(); i++) {
    std::string p = c.files[i];
    ImGui::PushID(1000 + (int)i);
    float cw = S(220);
    ImVec2 q = ImGui::GetCursorScreenPos();
    ImGui::SetNextItemAllowOverlap();
    ImGui::InvisibleButton("f", ImVec2(cw, th));
    bool hv = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && ImGui::IsMouseHoveringRect(q, ImVec2(q.x + cw, q.y + th));
    dl->AddRectFilled(q, ImVec2(q.x + cw, q.y + th), panel2, S(8));
    dl->AddRect(q, ImVec2(q.x + cw, q.y + th), alpha(border, 0.8f), S(8));
    dl->AddText(F.ui, ts * 1.5f, ImVec2(q.x + S(12), q.y + S(12)), accent, file_icon(p));
    dl->AddText(F.medium, ts * 0.85f, ImVec2(q.x + S(12), q.y + th - ts * 2.3f), text,
                util::ellipsize(util::basename(p), 26).c_str());
    int64_t sz = util::fsize(p);
    std::string sz_s = sz > 1 << 20 ? std::to_string(sz >> 20) + " MB" : std::to_string(std::max<int64_t>(1, sz >> 10)) + " KB";
    dl->AddText(F.ui, ts * 0.72f, ImVec2(q.x + S(12), q.y + th - ts * 1.2f), faint, sz_s.c_str());
    if (hv) {
      ui::tooltip(util::tilde(p).c_str());
      ImGui::SetCursorScreenPos(ImVec2(q.x + cw - S(26), q.y + S(4)));
      if (ui::icon_button("x", IC_TIMES, "Remove", false, ts * 0.8f)) remove_file = (int)i;
    }
    ImGui::SetCursorScreenPos(ImVec2(q.x + cw + S(8), q.y));
    ImGui::PopID();
  }
  ImGui::Dummy(ImVec2(0, 0));
  if (remove_img >= 0) c.attachments.erase(c.attachments.begin() + remove_img);
  if (remove_file >= 0) c.files.erase(c.files.begin() + remove_file);
  if (open_prev) view_img = preview_path;
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  if (ImGui::BeginPopup("##preview")) {
    const Tex* t = images::file(preview_path);
    ImVec2 vs = ImGui::GetMainViewport()->Size;
    if (t && !t->failed) {
      float sc = std::min({vs.x * 0.8f / t->w, vs.y * 0.75f / t->h, 1.0f});
      ImGui::Image((ImTextureID)t->imid(), ImVec2(t->w * sc, t->h * sc));
    }
    ui::text(util::tilde(preview_path).c_str(), F.mono, ts * 0.78f, dim);
    if (ui::button(IC_PENCIL "  Draw / crop")) {
      std::string p = preview_path;
      open_annotator(p, [&c, p](const std::string& out) {
        for (auto& a : c.attachments)
          if (a == p) a = out;
      });
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
  }
  ImGui::EndChild();
}

void App::attach_menu(Session* s, Composer& c) {
  if (!ImGui::BeginPopup("##attachmenu")) return;
  int n = 0;
  auto item = [&](const char* icon, const char* label, const char* tip, bool enabled = true) {
    ImGui::BeginDisabled(!enabled);
    bool r = ui::row(label, label, {.icon = icon, .col = enabled ? ui::tint(n) : faint, .w = S(250), .tip = tip});
    n++;
    ImGui::EndDisabled();
    if (r && enabled) ImGui::CloseCurrentPopup();
    return r && enabled;
  };
  Composer* cp = &c;
  if (item(IC_IMAGE, "Photos", nullptr))
    open_picker(true, [this, cp](const std::vector<std::string>& v) { add_attachments(*cp, v); });
  if (item(IC_FILE, "Files", "Any file: code, PDFs, docs, folders"))
    open_picker(false, [this, cp](const std::vector<std::string>& v) { add_attachments(*cp, v); });
  if (item(IC_DESKTOP, "Screenshot", "The whole screen. Then you can crop it and draw on it.")) {
    std::string p = take_screenshot();
    if (p.empty()) toast("Screenshot failed.", bad);
    else open_annotator(p, [this, cp](const std::string& out) { add_attachments(*cp, {out}); });
  }
  if (item(IC_CLOCK, "Screenshot in 3 seconds", "Gives you time to switch to another window")) {
    after(3, [this, cp] {
      std::string p = take_screenshot();
      if (!p.empty()) open_annotator(p, [this, cp](const std::string& out) { add_attachments(*cp, {out}); });
    });
  }
  bool cam = !camera_device().empty();
  if (item(IC_CAMERA, "Camera", cam ? nullptr : "No camera connected", cam))
    capture_camera([this, cp](const std::string& p) { open_annotator(p, [this, cp](const std::string& out) { add_attachments(*cp, {out}); }); });
  if (item(IC_CLIPBOARD, "Paste image", "Ctrl+V in the message box works too")) {
    std::string p = paste_clipboard_image();
    if (p.empty()) toast("No image on the clipboard.", warn);
    else add_attachments(c, {p});
  }
  ImGui::Separator();
  if (item(IC_SEARCH, "Research", "Parallel subagents dig into a topic, with sources")) open_research(c.text);
  if (item(IC_BOOKMARK, "Prompt library", nullptr)) {
    library_pick = s;
    view = View::Library;
  }
  if (item(IC_PLUG, "Plugins", nullptr)) view = View::Plugins;
  if (item(IC_TERMINAL, "Slash commands", "Everything you can run by typing /")) {
    c.text = "/";
    c.focus = true;
  }
  ImGui::EndPopup();
}

void App::copy_picture(const std::string& path, const std::string& svg_text) {
  std::string png = images::as_png(path, svg_text);
  if (png.empty()) {
    toast("Couldn't copy this picture.", warn);
    return;
  }
  if (!remote::copy_image(png)) plat::copy_image(png);
  toast("Picture copied", ok);
}

std::string App::paste_clipboard_image() {
  std::string path = stamp("paste", ".png");
  if (!remote::clipboard_image(path)) return "";
  return path;
}

void App::draw_image_viewer() {
  static std::string shown;
  bool just_opened = shown != view_img;  // the click that opened it must not close it
  shown = view_img;
  if (view_img.empty()) return;
  const Tex* t = images::file(view_img);
  ImGuiViewport* vp = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(vp->Pos);
  ImGui::SetNextWindowSize(vp->Size);
  ImGui::SetNextWindowFocus();
  ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(0, 0, 0, 200));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
  ImGui::Begin("##imgview", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                         ImGuiWindowFlags_NoScrollWithMouse);
  float ts = text_size();
  bool close = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
  ImVec2 im0, im1;
  if (t && !t->failed && t->w > 0) {
    float sc = std::min({(vp->Size.x - S(120)) / t->w, (vp->Size.y - S(140)) / t->h, std::max(2.0f, std::min(8.0f, vp->Size.x * 0.4f / t->w))});
    ImVec2 sz(t->w * sc, t->h * sc);
    im0 = ImVec2(vp->Pos.x + (vp->Size.x - sz.x) * 0.5f, vp->Pos.y + (vp->Size.y - sz.y) * 0.5f);
    im1 = ImVec2(im0.x + sz.x, im0.y + sz.y);
    ImGui::GetWindowDrawList()->AddImage((ImTextureID)t->imid(), im0, im1);
  }
  ImGui::SetCursorScreenPos(ImVec2(vp->Pos.x + vp->Size.x - S(186), vp->Pos.y + S(16)));
  if (ui::icon_button("cp", IC_COPY, "Copy picture", false, ts)) copy_picture(view_img);
  ImGui::SameLine(0, S(6));
  if (ui::icon_button("ed", IC_PENCIL, "Draw on it / crop", false, ts)) {
    std::string p = view_img;
    open_annotator(p, [](const std::string&) {});
    close = true;
  }
  ImGui::SameLine(0, S(6));
  if (ui::icon_button("ext", IC_EXPAND, "Open in image viewer", false, ts)) util::open_url(view_img);
  ImGui::SameLine(0, S(6));
  if (ui::icon_button("x", IC_TIMES, "Close (Esc)", false, ts)) close = true;
  ImGui::SetCursorScreenPos(ImVec2(vp->Pos.x + S(20), vp->Pos.y + S(24)));
  ui::text(util::tilde(view_img).c_str(), F.mono, ts * 0.8f, IM_COL32(220, 220, 220, 200));
  if (!just_opened && ImGui::IsMouseClicked(0) && !ImGui::IsAnyItemHovered() && !ImGui::IsMouseHoveringRect(im0, im1)) close = true;
  ImGui::End();
  ImGui::PopStyleVar();
  ImGui::PopStyleColor();
  if (close) view_img.clear(), shown.clear();
}
