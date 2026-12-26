#include <algorithm>
#include <cmath>
#include <cstring>

#include "imgui_internal.h"
#include "imgui_stdlib.h"
#include "settings_ui.h"

using namespace theme;

namespace {
const char* const kKeys[kRoles] = {"bg", "panel", "panel2", "raised", "hover", "border", "text", "dim", "faint", "accent", "code", "bubble", "link", "ok", "warn", "bad"};
const char* const kNames[kRoles] = {"Background", "Side bars", "Boxes", "Buttons", "Under the mouse", "Lines", "Text", "Second text", "Faint text", "Main colour", "Code", "Your messages",
                                    "Links", "Good", "Warning", "Problem"};
const char* const kIcons[kIconModes] = {"Many", "Soft", "Two", "One", "Grey"};
constexpr int kOwn = 1000;

std::string hexs(unsigned v) {
  char b[8];
  snprintf(b, sizeof b, "#%06x", v & 0xffffff);
  return b;
}
unsigned unhex(const json& j, const char* k, unsigned def) {
  auto it = j.find(k);
  if (it == j.end() || !it->is_string()) return def;
  std::string s = it->get<std::string>();
  if (s.size() != 7 || s[0] != '#' || s.find_first_not_of("0123456789abcdefABCDEF", 1) != std::string::npos) return def;
  return (unsigned)std::stoul(s.substr(1), nullptr, 16);
}
int num(const json& j, const char* k, int def) {
  auto it = j.find(k);
  return it != j.end() && it->is_number_integer() ? it->get<int>() : def;
}
std::string str(const json& j, const char* k, const char* def) {
  auto it = j.find(k);
  return it != j.end() && it->is_string() ? it->get<std::string>() : def;
}

Scheme from_json(const json& t) {
  Scheme l = preset(num(t, "from", 0));
  l.pinned = 0;
  if (auto c = t.find("colors"); c != t.end() && c->is_object())
    for (int i = 0; i < kRoles; i++) l.c[i] = unhex(*c, kKeys[i], l.c[i]);
  l.second = unhex(t, "second", l.second);
  l.icons = std::clamp(num(t, "icons", l.icons), 0, kIconModes - 1);
  if (auto p = t.find("by_hand"); p != t.end() && p->is_array())
    for (auto& k : *p)
      for (int i = 0; i < kRoles; i++)
        if (k.is_string() && k.get<std::string>() == kKeys[i]) l.pinned |= 1u << i;
  if (l.icons >= IconsTwo) derive_status(l);
  return l;
}
void to_json(json& t, const Scheme& l) {
  json c = json::object(), p = json::array();
  for (int i = 0; i < kRoles; i++) {
    c[kKeys[i]] = hexs(l.c[i]);
    if (l.pinned >> i & 1) p.push_back(kKeys[i]);
  }
  t["colors"] = c, t["by_hand"] = p, t["second"] = hexs(l.second), t["icons"] = l.icons;
}

json& own(json& cfg) {
  json& t = cfg["themes"];
  if (!t.is_array()) t = json::array();
  return t;
}
json* own_find(json& cfg, int id) {
  if (auto it = cfg.find("themes"); it != cfg.end() && it->is_array())
    for (auto& t : *it)
      if (t.is_object() && num(t, "id", -1) == id) return &t;
  return nullptr;
}

json& own_new(json& cfg, const Scheme& l) {
  int id = 1, n = 1, pal = num(cfg, "palette", 0);
  for (auto& t : own(cfg))
    if (t.is_object()) id = std::max(id, num(t, "id", 0) + 1);
  std::string from = "Ember", name;
  json* cur = pal >= kOwn ? own_find(cfg, pal - kOwn) : nullptr;
  int base = cur ? num(*cur, "from", 0) : std::clamp(pal, 0, kThemes - 1);
  auto taken = [&](const std::string& s) {
    for (auto& t : own(cfg))
      if (t.is_object() && str(t, "name", "") == s) return true;
    return false;
  };
  do name = std::string("My ") + kThemeNames[base] + (n > 1 ? " " + std::to_string(n) : ""), n++;
  while (taken(name));
  json t = {{"id", id}, {"name", name}, {"from", base}};
  to_json(t, l);
  own(cfg).push_back(t);
  cfg["palette"] = kOwn + id;
  return own(cfg).back();
}

bool card(const char* name, const Scheme& l, bool sel, float w) {
  float ts = text_size(), h = w * 0.56f;
  ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + w, a.y + h);
  bool click = ImGui::InvisibleButton("card", ImVec2(w, h + ts * 1.5f)), hov = ImGui::IsItemHovered();
  auto* dl = ImGui::GetWindowDrawList();
  ImU32 t[10];
  tints_of(l, t);
  auto c = [&](int r) { return rgb(l.c[r]); };
  dl->AddRectFilled(a, b, c(cBg), S(8));
  dl->AddRectFilled(a, ImVec2(a.x + w * 0.27f, b.y), c(cPanel2), S(8), ImDrawFlags_RoundCornersLeft);
  float d = h * 0.15f;
  for (int i = 0; i < 4; i++) {
    ImVec2 q(a.x + w * 0.06f, a.y + h * 0.14f + i * h * 0.2f);
    dl->AddRectFilled(q, ImVec2(q.x + d, q.y + d), t[i], d * 0.3f);
    dl->AddRectFilled(ImVec2(q.x + d * 1.5f, q.y + d * 0.35f), ImVec2(a.x + w * 0.235f, q.y + d * 0.65f), c(cFaint), S(1));
  }
  float x = a.x + w * 0.35f;
  dl->AddRectFilled(ImVec2(x, a.y + h * 0.17f), ImVec2(a.x + w * 0.86f, a.y + h * 0.26f), c(cText), S(2));
  dl->AddRectFilled(ImVec2(x, a.y + h * 0.37f), ImVec2(a.x + w * 0.72f, a.y + h * 0.46f), c(cDim), S(2));
  dl->AddRectFilled(ImVec2(x, a.y + h * 0.63f), ImVec2(a.x + w * 0.6f, a.y + h * 0.84f), c(cAccent), S(3));
  for (int i = 0; i < 3; i++) dl->AddCircleFilled(ImVec2(a.x + w * (0.69f + 0.09f * i), a.y + h * 0.735f), h * 0.055f, t[4 + i], 16);
  dl->AddRect(a, b, sel ? accent : hov ? faint : border, S(8), 0, S(sel ? 2 : 1));
  ImFont* f = sel ? F.semi : F.ui;
  std::string n = ui::fit(name, f, ts * 0.82f, w);
  ui::dtext(dl, ImVec2(a.x + (w - ui::text_w(n.c_str(), f, ts * 0.82f)) * 0.5f, b.y + ts * 0.85f), n.c_str(), f, ts * 0.82f, sel ? text : dim);
  if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
  return click;
}

bool well(const char* id, unsigned* v) {
  ImVec4 c = v4(rgb(*v));
  float f[3] = {c.x, c.y, c.z};
  ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, S(1));
  bool ch = ImGui::ColorEdit3(id, f, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel | ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoOptions | ImGuiColorEditFlags_DisplayHex);
  ImGui::PopStyleVar();
  if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
  if (ch) *v = hex(ImGui::ColorConvertFloat4ToU32(ImVec4(f[0], f[1], f[2], 1)));
  return ch;
}

bool color_row(const char* label, const char* tip, unsigned* v, std::initializer_list<unsigned> quick, const char* words) {
  float d = S(26), fh = ImGui::GetFrameHeight(), w = quick.size() * (d + S(3)) + S(9) + fh;
  if (!sui::row(label, tip, w, words)) return false;
  bool ch = false;
  ImVec2 p = ImGui::GetCursorScreenPos();
  auto* dl = ImGui::GetWindowDrawList();
  int i = 0;
  for (unsigned q : quick) {
    ImVec2 a(p.x + i * (d + S(3)), p.y + (fh - d) * 0.5f), c(a.x + d * 0.5f, a.y + d * 0.5f);
    ImGui::SetCursorScreenPos(a);
    ImGui::PushID(i++);
    if (ImGui::InvisibleButton("##q", ImVec2(d, d))) *v = q, ch = true;
    bool hv = ImGui::IsItemHovered();
    ImGui::PopID();
    if (hv) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    dl->AddCircleFilled(c, d * (hv ? 0.4f : 0.35f), rgb(q), 24);
    dl->AddCircle(c, d * (hv ? 0.4f : 0.35f), alpha(text, 0.25f), 24, S(1));
    if (q == *v) dl->AddCircle(c, d * 0.48f, text, 28, S(1.5f));
  }
  ImGui::SetCursorScreenPos(ImVec2(p.x + w - fh, p.y));
  if (well("##well", v)) ch = true;
  sui::row_end();
  return ch;
}

bool g_every = false;
double g_del = 0;
}  // namespace

void theme_load(const json& cfg) {
  int pal = num(cfg, "palette", 0);
  if (pal >= kOwn) {
    json* t = own_find(const_cast<json&>(cfg), pal - kOwn);
    set_scheme(t ? from_json(*t) : preset(0));
  } else set_scheme(preset(pal));
}

void theme_pick(App& app, int pal) {
  app.store.cfg["palette"] = pal;
  theme_load(app.store.cfg);
  app.save_config();
}

std::vector<std::pair<int, std::string>> theme_list(const json& cfg) {
  std::vector<std::pair<int, std::string>> r;
  if (auto it = cfg.find("themes"); it != cfg.end() && it->is_array())
    for (auto& t : *it)
      if (t.is_object()) r.push_back({kOwn + num(t, "id", 0), str(t, "name", "My theme")});
  for (int i = 0; i < kThemes; i++) r.push_back({i, kThemeNames[i]});
  return r;
}

void theme_rows(App& app) {
  float ts = text_size();
  json& cfg = app.store.cfg;
  int pal = num(cfg, "palette", 0);
  if (pal >= kOwn ? !own_find(cfg, pal - kOwn) : pal < 0 || pal >= kThemes) pal = 0;
  if (sui::block("Theme", nullptr,
                 "colour color palette dark light calm colourful own custom ember midnight forest nord mono rose sand clay ocean plum paper grey icons")) {
    float gap = S(10), W = sui::width();
    int n = std::max(3, std::min(6, (int)((W + gap) / (S(84) + gap))));
    float w = std::min(S(132), (W - gap * (n - 1)) / n);
    auto title = [&](const char* s) {
      ImVec2 p = ImGui::GetCursorScreenPos();
      ui::dtext(ImGui::GetWindowDrawList(), ImVec2(p.x, p.y + ts * 0.65f), s, F.medium, ts * 0.8f, faint);
      ImGui::Dummy(ImVec2(0, ts * 1.2f));
    };
    int pick = -1;
    static const int rows[2][6] = {{0, 1, 6, 3, 5, 7}, {8, 9, 10, 2, 4, 11}};
    for (int r = 0; r < 2; r++) {
      title(r ? "Calm" : "Colourful");
      for (int i = 0; i < 6; i++) {
        if (i % n) ImGui::SameLine(0, gap);
        int id = rows[r][i];
        ImGui::PushID(id);
        if (card(kThemeNames[id], preset(id), pal == id, w)) pick = id;
        ImGui::PopID();
      }
    }
    title("Yours");
    int i = 0;
    for (auto& t : own(cfg)) {
      if (!t.is_object()) continue;
      if (i % n) ImGui::SameLine(0, gap);
      int id = kOwn + num(t, "id", 0);
      ImGui::PushID(id);
      if (card(str(t, "name", "My theme").c_str(), from_json(t), pal == id, w)) pick = id;
      ImGui::PopID();
      i++;
    }
    if (i % n) ImGui::SameLine(0, gap);
    ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + w, a.y + w * 0.56f);
    bool add = ImGui::InvisibleButton("##new", ImVec2(w, w * 0.56f + ts * 1.5f)), hov = ImGui::IsItemHovered();
    auto* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(a, b, hov ? hover : raised, S(8));
    dl->AddRect(a, b, hov ? faint : border, S(8), 0, S(1));
    float iw = ui::text_w(IC_PLUS, F.ui, ts * 1.2f), nw = ui::text_w("New theme", F.ui, ts * 0.82f);
    ui::dtext(dl, ImVec2((a.x + b.x - iw) * 0.5f, (a.y + b.y) * 0.5f), IC_PLUS, F.ui, ts * 1.2f, hov ? text : dim);
    ui::dtext(dl, ImVec2((a.x + b.x - nw) * 0.5f, b.y + ts * 0.85f), "New theme", F.ui, ts * 0.82f, dim);
    if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (pick >= 0) cfg["palette"] = pal = pick, theme_load(cfg), g_del = 0, sui::touch();
    if (add) own_new(cfg, scheme()), theme_load(cfg), pal = num(cfg, "palette", 0), g_del = 0, sui::touch();
    sui::block_end();
  }

  sui::group("Change its colours", pal >= kOwn ? "Everything changes while you pick." : "The first change makes your own copy of this theme. The ready-made ones stay as they are.", IC_PALETTE, ui::tint(4));
  Scheme l = scheme();
  int icons_before = l.icons;
  int ch = 0;
  bool lt = is_light;
  if (lt ? color_row("Main colour", "Buttons, switches and what is selected.", &l.c[cAccent], {0xc2603e, 0xb8434e, 0xb0488a, 0x7a55b8, 0x3a66c8, 0x1f7f8c, 0x3a8350, 0x8f6c1a}, "accent theme")
         : color_row("Main colour", "Buttons, switches and what is selected.", &l.c[cAccent], {0xd97757, 0xe5737f, 0xe583b4, 0xb48be3, 0x7aa2f7, 0x4fb8c4, 0x6fc48d, 0xd9b44a}, "accent theme"))
    ch = 2;
  if (color_row("Background", "Side bars, boxes, buttons and lines follow it.", &l.c[cBg], {0x000000, 0x151518, 0x1a1613, 0x0f1320, 0x121713, 0x2e3440, 0xf6f5f2, 0xffffff}, "theme dark light")) ch = 3;
  if (color_row("Text", nullptr, &l.c[cText], {}, "theme font")) ch = 3;
  if (sui::row("Icons and headings", "Many: every icon has its own colour. Two and One use only the colours you pick here, also for usage bars and warnings. Grey has none.", S(330), "theme colours multicoloured one two grey soft")) {
    if (ui::segmented("icons", &l.icons, kIcons, kIconModes, S(330))) ch = 2;
    sui::row_end();
  }
  if (l.icons == IconsTwo && color_row("Second colour", nullptr, &l.second, {0x6fcdb0, 0x6ca6f5, 0xb48be3, 0xe583b4, 0xe89a5c, 0xdcba52}, "theme")) ch = 2;
  if (sui::block("", nullptr, "theme every colour side bars boxes buttons lines links code good warning problem")) {
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() - S(6));
    ImVec2 p = ImGui::GetCursorScreenPos();
    if (ImGui::InvisibleButton("##every", ImVec2(sui::width() + S(12), ts * 1.7f))) g_every = !g_every;
    bool hv = ImGui::IsItemHovered(), open = g_every || sui::searching();
    auto* dl = ImGui::GetWindowDrawList();
    if (hv) dl->AddRectFilled(p, ImVec2(p.x + sui::width() + S(12), p.y + ts * 1.7f), hover, S(7)), ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    ui::dtext(dl, ImVec2(p.x + S(7), p.y + ts * 0.85f), open ? IC_CHEV_DOWN : IC_CHEV_RIGHT, F.ui, ts * 0.7f, faint);
    ui::dtext(dl, ImVec2(p.x + S(26), p.y + ts * 0.85f), "Every single colour", F.medium, ts * 0.92f, text);
    if (open) {
      int cols = std::clamp((int)(sui::width() / S(170)), 2, 4), k = 0;
      float cw = sui::width() / cols, x0 = ImGui::GetCursorScreenPos().x, fh = ImGui::GetFrameHeight();
      ImGui::Dummy(ImVec2(0, S(2)));
      float y0 = ImGui::GetCursorScreenPos().y;
      for (int r = 0; r < kRoles; r++) {
        if (r == cBg || r == cText || r == cAccent) continue;
        ImVec2 q(x0 + (k % cols) * cw, y0 + (k / cols) * (fh + S(6)));
        ImGui::SetCursorScreenPos(q);
        ImGui::PushID(r);
        if (well("##c", &l.c[r])) l.pinned |= 1u << r, ch = std::max(ch, 1);
        ImGui::PopID();
        ui::dtext(dl, ImVec2(q.x + fh + S(9), q.y + fh * 0.5f), kNames[r], F.ui, ts * 0.86f, l.pinned >> r & 1 ? text : dim, cw - fh - S(14));
        k++;
      }
      ImGui::SetCursorScreenPos(ImVec2(x0, y0 + ((k + cols - 1) / cols) * (fh + S(6))));
      if (l.pinned) {
        if (ui::button(IC_UNDO "  Let them follow again", ImVec2(0, 0))) l.pinned = 0, ch = 3;
      } else ImGui::Dummy(ImVec2(0, 0));
    }
    sui::block_end();
  }
  if (ch) {
    if (ch >= 2) derive(l, ch == 3);
    if (icons_before >= IconsTwo && l.icons < IconsTwo) derive_status(l);
    json* t = pal >= kOwn ? own_find(cfg, pal - kOwn) : nullptr;
    if (!t) t = &own_new(cfg, l), pal = num(cfg, "palette", 0);
    else to_json(*t, l);
    set_scheme(l);
    sui::touch();
  }
  if (json* t = pal >= kOwn ? own_find(cfg, pal - kOwn) : nullptr) {
    std::string name = str(*t, "name", "");
    if (sui::row("Name", nullptr, S(250), "theme")) {
      if (ui::input_hint("##name", "Name of this theme", &name)) (*t)["name"] = name, sui::touch();
      sui::row_end();
    }
    bool sure = util::now() - g_del < 3;
    if (sui::action("Delete this theme", sure ? IC_TRASH "  Click again" : IC_TRASH "  Delete", nullptr, "theme remove")) {
      if (sure) {
        int id = pal - kOwn, base = std::clamp(num(*t, "from", 0), 0, kThemes - 1);
        json& all = own(cfg);
        for (size_t i = 0; i < all.size(); i++)
          if (all[i].is_object() && num(all[i], "id", -1) == id) {
            all.erase(i);
            break;
          }
        cfg["palette"] = base, theme_load(cfg), g_del = 0, sui::touch();
      } else g_del = util::now();
    }
  }
  sui::group();
}
