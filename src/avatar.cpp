#include <algorithm>
#include <cmath>
#include <filesystem>

#include "app.h"
#include "images.h"
#include "stb_image.h"
#include "stb_image_write.h"

using namespace theme;

// EXIF orientation 1..8
static int jpeg_orientation(const std::string& f) {
  auto u8 = [&](size_t i) { return i < f.size() ? (unsigned)(unsigned char)f[i] : 0u; };
  if (u8(0) != 0xFF || u8(1) != 0xD8) return 1;
  for (size_t p = 2; p + 4 < f.size() && u8(p) == 0xFF && u8(p + 1) != 0xDA;) {
    size_t len = u8(p + 2) << 8 | u8(p + 3);
    if (len < 2) return 1;
    if (u8(p + 1) == 0xE1 && f.compare(p + 4, 4, "Exif") == 0) {
      size_t t = p + 10;
      bool le = u8(t) == 'I';
      auto n = [&](size_t i, int bytes) {
        unsigned v = 0;
        for (int k = 0; k < bytes; k++) v |= u8(i + k) << 8 * (le ? k : bytes - 1 - k);
        return v;
      };
      size_t d = t + n(t + 4, 4);
      for (unsigned k = 0, c = n(d, 2); k < c && k < 200; k++)
        if (n(d + 2 + k * 12, 2) == 0x112) {
          unsigned o = n(d + 2 + k * 12 + 8, 2);
          return o >= 1 && o <= 8 ? (int)o : 1;
        }
      return 1;
    }
    p += 2 + len;
  }
  return 1;
}

static bool square_copy(const std::string& from, const std::string& to, int size) {
  auto data = util::read_file(from);
  int w = 0, h = 0, n = 0;
  if (!data || data->size() > 200u << 20) return false;
  auto* raw = (const unsigned char*)data->data();
  if (!stbi_info_from_memory(raw, (int)data->size(), &w, &h, &n) || (long long)w * h > 150'000'000) return false;
  unsigned char* px = stbi_load_from_memory(raw, (int)data->size(), &w, &h, &n, 4);
  if (!px) return false;
  int side = std::min(w, h), x0 = (w - side) / 2, y0 = (h - side) / 2, o = jpeg_orientation(*data);
  std::vector<unsigned char> out((size_t)size * size * 4);
  for (int y = 0; y < size; y++)
    for (int x = 0; x < size; x++) {
      int u = x, v = y, m = size - 1;
      switch (o) {
        case 2: u = m - x; break;
        case 3: u = m - x, v = m - y; break;
        case 4: v = m - y; break;
        case 5: u = y, v = x; break;
        case 6: u = y, v = m - x; break;
        case 7: u = m - y, v = m - x; break;
        case 8: u = m - y, v = x; break;
      }
      int ax = x0 + (int)((long long)u * side / size), bx = std::max(ax + 1, x0 + (int)((long long)(u + 1) * side / size));
      int ay = y0 + (int)((long long)v * side / size), by = std::max(ay + 1, y0 + (int)((long long)(v + 1) * side / size));
      double s[3] = {}, a = 0, cnt = 0;
      for (int j = ay; j < by; j++)
        for (int i = ax; i < bx; i++) {
          const unsigned char* q = px + ((size_t)j * w + i) * 4;
          for (int c = 0; c < 3; c++) s[c] += q[c] * (double)q[3];
          a += q[3], cnt++;
        }
      unsigned char* d = &out[((size_t)y * size + x) * 4];
      for (int c = 0; c < 3; c++) d[c] = a > 0 ? (unsigned char)std::lround(s[c] / a) : 0;
      d[3] = (unsigned char)std::lround(a / cnt);
    }
  stbi_image_free(px);
  return stbi_write_png(to.c_str(), size, size, 4, out.data(), size * 4) != 0;
}

static std::string avatar_dir() { return util::home() + "/.config/ccdesk/avatars"; }

void App::set_account_picture(int i, const std::string& from) {
  if (i < 0 || i >= (int)acc.list.size()) return;
  auto& a = acc.list[i];
  std::string to;
  if (!from.empty()) {
    util::mkdirs(avatar_dir());
    to = avatar_dir() + "/" + a.key() + "-" + std::to_string((long long)(util::now() * 1000)) + ".png";
    if (!square_copy(from, to, 96)) return toast("Couldn't read that picture. Use a PNG or JPG.", warn);
  }
  std::string old = a.picture;
  a.picture = to;
  save_config();
  if (old.starts_with(avatar_dir() + "/")) {
    std::error_code ec;
    std::filesystem::remove(old, ec);
  }
}

namespace ui {
void account_tile(ImDrawList* dl, ImVec2 p, float size, const Account& a) {
  const Tex* t = a.picture.empty() ? nullptr : images::file(a.picture);
  if (!t || t->failed || !t->id) return tile_at(dl, p, size, account_initial(a.name).c_str(), account_color(a.color));
  p = ImVec2(std::round(p.x), std::round(p.y));
  dl->AddImageRounded((ImTextureID)(intptr_t)t->id, p, ImVec2(p.x + size, p.y + size), ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, size * 0.28f);
}
}  // namespace ui

void App::account_tile_button(int i, ImVec2 p, float size) {
  auto& a = acc.list[i];
  auto* dl = ImGui::GetWindowDrawList();
  ui::account_tile(dl, p, size, a);
  ImGui::PushID("##avatar");
  ImGui::SetCursorScreenPos(p);
  bool hit = ImGui::InvisibleButton("b", ImVec2(size, size));
  if (ImGui::IsItemHovered()) {
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    dl->AddRectFilled(p, ImVec2(p.x + size, p.y + size), alpha(IM_COL32(0, 0, 0, 255), 0.55f), size * 0.28f);
    float fs = size * 0.44f;
    ui::dtext(dl, ImVec2(p.x + (size - ui::text_w(IC_PENCIL, F.ui, fs)) * 0.5f, p.y + size * 0.5f), IC_PENCIL, F.ui, fs, IM_COL32_WHITE);
    ui::tooltip(a.picture.empty() ? "Choose a picture for this account" : "Change or remove the picture");
  }
  auto pick = [this, dir = a.dir] {
    open_picker(true, [this, dir](const std::vector<std::string>& v) {
      for (int k = 0; k < (int)acc.list.size(); k++)
        if (acc.list[k].dir == dir && !v.empty()) set_account_picture(k, v[0]);
    });
  };
  if (hit && a.picture.empty()) pick();
  else if (hit) ImGui::OpenPopup("menu");
  if (ImGui::BeginPopup("menu")) {
    if (ui::menu_item(IC_IMAGE "  Choose another picture…")) pick();
    if (ui::menu_item(IC_TIMES "  Remove the picture")) set_account_picture(i, "");
    ImGui::EndPopup();
  }
  ImGui::PopID();
}
