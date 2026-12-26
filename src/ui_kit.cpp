#include <algorithm>
#include <cmath>
#include <cstring>

#include "app.h"
#include "imgui_internal.h"
#include "imgui_stdlib.h"

void wake_ui();
std::vector<std::string> wrap_lines(std::string s, ImFont* f, float size, float w, int lines);

using namespace theme;

namespace ui {
static ImVec2 g_glide;
static ImGuiID g_glide_in = 0;
static int g_raw_frame = -1;

void raw_wheel() { g_raw_frame = ImGui::GetFrameCount(); }
bool wheel_moving() { return g_glide.x != 0 || g_glide.y != 0; }
bool wheel_up() { return g_glide.y > 0; }

void smooth_wheel(bool raw) {
  ImGuiContext& g = *ImGui::GetCurrentContext();
  static double last = 0;
  double now = util::now();
  float dt = std::clamp((float)(now - last), 0.004f, 0.05f);
  last = now;
  ImGuiID over = g.HoveredWindow ? g.HoveredWindow->ID : 0;
  if (raw || g.IO.KeyCtrl || g_raw_frame >= g.FrameCount) {
    g_glide = ImVec2(0, 0);
    return;
  }
  if (wheel_moving() && over != g_glide_in) g_glide = ImVec2(0, 0);
  auto& q = g.InputEventsQueue;
  for (int i = 0; i < q.Size; i++)
    if (q[i].Type == ImGuiInputEventType_MouseWheel) {
      ImVec2 d(q[i].MouseWheel.WheelX, q[i].MouseWheel.WheelY);
      if (d.x * g_glide.x < 0) g_glide.x = 0;
      if (d.y * g_glide.y < 0) g_glide.y = 0;
      g_glide.x += d.x, g_glide.y += d.y, g_glide_in = over;
      q.erase(q.Data + i--);
    }
  if (!wheel_moving()) return;
  float k = 1 - std::exp(-dt * 16), px = 5 * std::max(10.0f, g.Style.FontSizeBase);  // what ImGui scrolls for one step
  auto part = [&](float& left) {
    float d = left * k, least = 1.5f / px;  // less than a pixel would be rounded away
    if (std::fabs(d) < least) d = std::fabs(left) <= least ? left : std::copysign(least, left);
    left -= d;
    return d;
  };
  float x = part(g_glide.x), y = part(g_glide.y);
  g.IO.AddMouseWheelEvent(x, y);
}

ImU32 tint(int i) { return tints[((i % 10) + 10) % 10]; }

ImU32 tint_for(const std::string& key) {
  unsigned h = 2166136261u;
  for (unsigned char ch : key) h = (h ^ ch) * 16777619u;
  return tint((int)((h ^ (h >> 13)) % 10));
}

std::string fit(const char* s, ImFont* f, float size, float max_w) {
  std::string t = s;
  if (auto nl = t.find('\n'); nl != std::string::npos) t.resize(nl);
  if (text_w(t.c_str(), f, size) <= max_w) return t;
  float dots = text_w("…", f, size);
  const char* end = nullptr;
  (f ? f : F.ui)->CalcTextSizeA(size, std::max(0.0f, max_w - dots), 0, t.c_str(), nullptr, &end);
  t.resize(end ? end - t.c_str() : 0);
  while (!t.empty() && t.back() == ' ') t.pop_back();
  return t + "…";
}

void dtext(ImDrawList* dl, ImVec2 m, const char* s, ImFont* f, float size, ImU32 col, float max_w) {
  if (!f) f = F.ui;
  std::string cut;
  if (max_w > 0) cut = fit(s, f, size, max_w), s = cut.c_str();
  dl->AddText(f, size, ImVec2(m.x, (float)(int)(m.y - size * 0.5f)), col, s);
}

void tile_at(ImDrawList* dl, ImVec2 p, float size, const char* icon, ImU32 col) {
  dl->AddRectFilled(p, ImVec2(p.x + size, p.y + size), alpha(col, is_light ? 0.16f : 0.19f), size * 0.28f);
  // icons differ in width: centre by their outline
  float fs = size * 0.52f;
  unsigned cp = 0;
  ImTextCharFromUtf8(&cp, icon, nullptr);
  if (cp > 0x2000)
    if (ImFontBaked* b = F.ui->GetFontBaked(fs))
      if (ImFontGlyph* g = b->FindGlyph((ImWchar)cp)) {
        float k = fs / b->Size;
        dl->AddText(F.ui, fs, ImVec2(p.x + (size - (g->X0 + g->X1) * k) * 0.5f, p.y + (size - (g->Y0 + g->Y1) * k) * 0.5f), col, icon);
        return;
      }
  dl->AddText(F.semi, fs, ImVec2(p.x + (size - text_w(icon, F.semi, fs)) * 0.5f, p.y + (size - fs) * 0.5f), col, icon);
}

void busy_tile(ImDrawList* dl, ImVec2 p, float size, ImU32 col) {
  dl->AddRectFilled(p, ImVec2(p.x + size, p.y + size), alpha(col, is_light ? 0.16f : 0.19f), size * 0.28f);
  float a = (float)std::fmod(ImGui::GetTime() * 5.0, 6.2831853);
  dl->PathArcTo(ImVec2(p.x + size * 0.5f, p.y + size * 0.5f), size * 0.25f, a, a + 4.4f, 20);
  dl->PathStroke(col, 0, std::max(1.5f, size * 0.065f));
}

void box_begin(const char* id, float w) {
  ImGui::PushStyleColor(ImGuiCol_ChildBg, panel2);
  ImGui::PushStyleColor(ImGuiCol_Border, alpha(border, 0.8f));
  ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, S(10));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(12), S(10)));
  ImGui::BeginChild(id, ImVec2(w, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_AutoResizeY, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  ImGui::PopStyleVar(2);
  ImGui::PopStyleColor(2);
}
void box_end() { ImGui::EndChild(); }
void box_gap() {
  ImGui::SetCursorPosY(ImGui::GetCursorPosY() + S(3) - ImGui::GetStyle().ItemSpacing.y);
  ImGui::Dummy(ImVec2(0, 0));
}

// ours are U+F000 to U+F8FF and U+F0000 and up
static void split_icon(std::string& s, std::string& icon) {
  auto b = [&](size_t i) { return i < s.size() ? (unsigned char)s[i] : 0; };
  size_t n = b(0) == 0xEF && b(1) >= 0x80 && b(1) <= 0xA3 ? 3 : b(0) == 0xF3 ? 4 : 0;
  if (!n || s.size() < n) return;
  icon = s.substr(0, n);
  s = s.substr(std::min(s.size(), s.find_first_not_of(' ', n)));
}

bool menu_item(const char* label, const char* shortcut, bool selected, bool enabled) {
  float ts = text_size(), fs = ts * 0.92f, h = ts * 1.95f;
  std::string s(label, ImGui::FindRenderedTextEnd(label)), icon;
  split_icon(s, icon);
  float ic = icon.empty() ? 0 : ts * 1.6f, sw = shortcut && *shortcut ? text_w(shortcut, F.ui, ts * 0.8f) + S(20) : 0;
  float need = S(8) + ic + text_w(s.c_str(), F.medium, fs) + sw + (selected ? ts * 1.6f : 0) + S(10);
  ImVec2 p = ImGui::GetCursorScreenPos();
  float w = std::max(need, ImGui::GetContentRegionAvail().x);
  ImGui::PushID(label);
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, S(1)));
  ImGui::PushStyleColor(ImGuiCol_Header, alpha(accent, 0.14f));
  bool r = ImGui::Selectable("##mi", selected, (enabled ? 0 : ImGuiSelectableFlags_Disabled) | ImGuiSelectableFlags_SpanAvailWidth, ImVec2(need, h));
  ImGui::PopStyleColor();
  ImGui::PopStyleVar();
  ImGui::PopID();
  auto* dl = ImGui::GetWindowDrawList();
  float cy = p.y + h * 0.5f, x = p.x + S(8);
  if (!icon.empty()) {
    bool danger = icon == IC_TRASH || icon == IC_TIMES || icon == IC_STOP;
    float iw = text_w(icon.c_str(), F.ui, ts * 0.88f);
    dtext(dl, ImVec2(x + (ts - iw) * 0.5f, cy), icon.c_str(), F.ui, ts * 0.88f, !enabled ? faint : danger ? bad : tint_for(icon));
  }
  dtext(dl, ImVec2(x + ic, cy), s.c_str(), F.medium, fs, enabled ? theme::text : faint);
  float right = p.x + w - S(8);
  if (selected) dtext(dl, ImVec2(right - text_w(IC_CHECK, F.ui, ts * 0.8f), cy), IC_CHECK, F.ui, ts * 0.8f, accent);
  else if (sw > 0) dtext(dl, ImVec2(right - sw + S(20), cy), shortcut, F.ui, ts * 0.8f, faint);
  return r;
}

bool begin_menu(const char* label) {
  float ts = text_size(), fs = ts * 0.92f, h = ts * 1.95f;
  std::string s(label, ImGui::FindRenderedTextEnd(label)), icon;
  split_icon(s, icon);
  float ic = icon.empty() ? 0 : ts * 1.6f, need = S(8) + ic + text_w(s.c_str(), F.medium, fs) + ts * 1.8f + S(10);
  ImVec2 p = ImGui::GetCursorScreenPos();
  auto* win = ImGui::GetCurrentWindow();
  auto* dl = win->DrawList;
  win->DC.CursorMaxPos.x = std::max(win->DC.CursorMaxPos.x, p.x + need);
  float w = std::max(need, ImGui::GetContentRegionAvail().x);
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, S(1)));
  ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(0, 0, 0, 0));
  ImGui::PushFont(F.ui, h);
  bool open = ImGui::BeginMenu((std::string("##") + label).c_str());
  float cy = p.y + h * 0.5f, x = p.x + S(8);
  dl->PushClipRect(ImVec2(p.x, p.y), ImVec2(p.x + w, p.y + h), true);
  if (!icon.empty()) {
    float iw = text_w(icon.c_str(), F.ui, ts * 0.88f);
    dtext(dl, ImVec2(x + (ts - iw) * 0.5f, cy), icon.c_str(), F.ui, ts * 0.88f, tint_for(icon));
  }
  dtext(dl, ImVec2(x + ic, cy), s.c_str(), F.medium, fs, theme::text);
  dtext(dl, ImVec2(p.x + w - S(8) - text_w(IC_CHEV_RIGHT, F.ui, ts * 0.7f), cy), IC_CHEV_RIGHT, F.ui, ts * 0.7f, faint);
  dl->PopClipRect();
  if (open) {
    ImGui::PushFont(F.ui, ts);
    ImGui::PushStyleColor(ImGuiCol_Text, theme::text);
    return true;
  }
  ImGui::PopFont();
  ImGui::PopStyleColor();
  ImGui::PopStyleVar();
  return false;
}
void end_menu() {
  ImGui::PopStyleColor();
  ImGui::PopFont();
  ImGui::EndMenu();
  ImGui::PopFont();
  ImGui::PopStyleColor();
  ImGui::PopStyleVar();
}

int swatches(const ImU32* col, int n, int sel) {
  int hit = -1;
  float d = S(28);
  auto* dl = ImGui::GetWindowDrawList();
  for (int i = 0; i < n; i++) {
    if (i % 5) ImGui::SameLine(0, S(4));
    ImGui::PushID(i);
    ImVec2 q = ImGui::GetCursorScreenPos(), c(q.x + d * 0.5f, q.y + d * 0.5f);
    if (ImGui::InvisibleButton("##sw", ImVec2(d, d))) hit = i;
    bool hv = ImGui::IsItemHovered();
    if (hv) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    dl->AddCircleFilled(c, d * (hv ? 0.4f : 0.35f), col[i], 24);
    if (i == sel) dl->AddCircle(c, d * 0.47f, theme::text, 28, S(1.5f));
    ImGui::PopID();
  }
  return hit;
}

bool input_hint(const char* label, const char* hint, std::string* s, int flags) {
  float fs = ImGui::GetFontSize(), room = ImGui::CalcItemWidth() - ImGui::GetStyle().FramePadding.x * 2 - S(2), over = text_w(hint, ImGui::GetFont(), fs) - room;
  std::string h = over > 0 ? fit(hint, ImGui::GetFont(), fs, room) : hint;
  bool r = ImGui::InputTextWithHint(label, h.c_str(), s, flags);
  if (over > 0) {
    if (s->empty() && ImGui::IsItemHovered()) wrap_tip(hint);
  }
  return r;
}

bool input_area(const char* label, const char* hint, std::string* s, ImVec2 size, int flags) {
  bool r = ImGui::InputTextMultiline(label, s, size, flags | ImGuiInputTextFlags_WordWrap);
  if (!s->empty() || !hint) return r;
  ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax(), fp = ImGui::GetStyle().FramePadding;
  float fs = ImGui::GetFontSize(), room = b.x - a.x - fp.x * 2;
  int n = std::max(1, (int)((b.y - a.y - fp.y * 2) / fs));
  auto* dl = ImGui::GetWindowDrawList();
  float y = a.y + fp.y;
  auto lines = wrap_lines(hint, ImGui::GetFont(), fs, room, n);
  bool cut = !lines.empty() && lines.size() == (size_t)n && util::ends_with(lines.back(), "…") && !util::ends_with(hint, "…");
  for (auto& l : lines) dl->AddText(ImGui::GetFont(), fs, ImVec2(a.x + fp.x, y), faint, l.c_str()), y += fs;
  if (cut) {
    if (ImGui::IsItemHovered()) wrap_tip(hint);
  }
  return r;
}

void box_title(const char* icon, ImU32 col, const char* title, const char* right, ImU32 right_col, const char* tip) {
  float ts = text_size(), w = ImGui::GetContentRegionAvail().x, h = ts * 1.5f;
  ImVec2 p = ImGui::GetCursorScreenPos();
  ImGui::Dummy(ImVec2(w, h));
  auto* dl = ImGui::GetWindowDrawList();
  float cy = p.y + h * 0.5f, x = p.x + ts * 1.55f, r = p.x + w;
  dtext(dl, ImVec2(p.x, cy), icon, F.ui, ts * 0.92f, col);
  float tw = text_w(title, F.semi, ts * 0.92f), iw = tip && *tip ? S(7) + ts * 0.78f : 0, left = r - x - tw - iw - S(10);
  if (right && *right && left > S(28)) {
    std::string s = fit(right, F.medium, ts * 0.78f, left);
    float rw = text_w(s.c_str(), F.medium, ts * 0.78f);
    dtext(dl, ImVec2(r - rw, cy), s.c_str(), F.medium, ts * 0.78f, right_col ? right_col : dim);
    r -= rw + S(8);
  }
  float room = std::max(S(20), r - x - iw);
  dtext(dl, ImVec2(x, cy), title, F.semi, ts * 0.92f, theme::text, room);
  if (iw > 0) info_at(dl, ImVec2(x + std::min(tw, room), cy), tip, ts * 0.78f);
}

void fact(const char* icon, ImU32 col, const char* name, const std::string& value, ImU32 value_col, const char* tip, const std::string& value2, float value2_w) {
  float ts = text_size(), w = ImGui::GetContentRegionAvail().x, h = ts * 1.5f, fs = ts * 0.84f;
  ImVec2 p = ImGui::GetCursorScreenPos();
  ImGui::Dummy(ImVec2(w, h));
  auto* dl = ImGui::GetWindowDrawList();
  float cy = p.y + h * 0.5f, x = p.x, r = p.x + w;
  if (icon && *icon) dtext(dl, ImVec2(x, cy), icon, F.ui, ts * 0.8f, col), x += ts * 1.4f;
  else if (icon) dl->AddCircleFilled(ImVec2(x + S(4), cy), S(4), col), x += S(15);
  float vw = text_w(value.c_str(), F.medium, fs), iw = tip && *tip ? S(6) + ts * 0.74f : 0;
  dtext(dl, ImVec2(r - vw, cy), value.c_str(), F.medium, fs, value_col ? value_col : theme::text);
  r -= vw + S(8);
  if (!value2.empty()) {
    float v2 = text_w(value2.c_str(), F.ui, fs);
    r -= std::max(0.0f, value2_w - vw);
    if (r - v2 > x + S(40)) dtext(dl, ImVec2(r - v2, cy), value2.c_str(), F.ui, fs, dim), r -= v2 + S(8);
  }
  float room = std::max(S(20), r - x - iw), nw = text_w(name, F.ui, fs);
  dtext(dl, ImVec2(x, cy), name, F.ui, fs, mix(theme::text, dim, 0.5f), room);
  if (iw > 0) info_at(dl, ImVec2(x + std::min(nw, room), cy), tip, ts * 0.74f);
}

bool meter_row(const char* id, const char* icon, const char* name, double pct, ImU32 col, const char* tip) {
  float ts = text_size(), w = ImGui::GetContentRegionAvail().x, h = ts * 1.75f, fs = ts * 0.84f;
  ImVec2 p = ImGui::GetCursorScreenPos();
  bool r = ImGui::InvisibleButton(id, ImVec2(std::max(w, 1.0f), h)), hv = ImGui::IsItemHovered();
  auto* dl = ImGui::GetWindowDrawList();
  if (hv) {
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    dl->AddRectFilled(ImVec2(p.x - S(5), p.y), ImVec2(p.x + w + S(5), p.y + h), alpha(hover, 0.7f), S(7));
    if (tip) tooltip(tip);
  }
  float cy = p.y + h * 0.5f, x = p.x + ts * 1.55f, vw = text_w("100%", F.semi, fs), bx = x + text_w("Context", F.ui, fs) + S(12), br = p.x + w - vw - S(8);
  dtext(dl, ImVec2(p.x, cy), icon, F.ui, ts * 0.85f, col);
  dtext(dl, ImVec2(x, cy), name, F.ui, fs, mix(theme::text, dim, 0.35f));
  if (br - bx > S(16)) {
    dl->AddRectFilled(ImVec2(bx, cy - S(3)), ImVec2(br, cy + S(3)), alpha(theme::text, 0.1f), S(3));
    if (pct > 0) dl->AddRectFilled(ImVec2(bx, cy - S(3)), ImVec2(bx + std::max(S(6), (br - bx) * (float)std::clamp(pct / 100, 0.0, 1.0)), cy + S(3)), col, S(3));
  }
  std::string v = pct >= 0 ? std::to_string((int)std::round(pct)) + "%" : "–";
  dtext(dl, ImVec2(p.x + w - text_w(v.c_str(), F.semi, fs), cy), v.c_str(), F.semi, fs, pct >= 0 ? col : faint);
  return r;
}

void tile(const char* icon, ImU32 col, float size) {
  if (size <= 0) size = ImGui::GetFrameHeight();
  tile_at(ImGui::GetWindowDrawList(), ImGui::GetCursorScreenPos(), size, icon, col);
  ImGui::Dummy(ImVec2(size, size));
}

bool row(const char* id, const char* title, const Row& r) {
  float ts = text_size();
  float w = r.w > 0 ? r.w : ImGui::GetContentRegionAvail().x;
  bool two = r.sub && *r.sub;
  float h = r.h > 0 ? r.h : two ? ts * 3.1f : ts * 2.2f;
  ImU32 col = r.col ? r.col : dim;
  ImVec2 p = ImGui::GetCursorScreenPos();
  ImGui::PushID(id);
  ImGui::SetNextItemAllowOverlap();
  bool click = ImGui::InvisibleButton("##row", ImVec2(std::max(w, 1.0f), h));
  ImGui::PopID();
  bool hov = ImGui::IsItemHovered();
  auto* dl = ImGui::GetWindowDrawList();
  ImVec2 q(p.x + w, p.y + h);
  float rd = S(9);
  if (r.sel) {
    ImU32 sc = r.col ? r.col : accent;
    dl->AddRectFilled(p, q, alpha(sc, 0.15f), rd);
    dl->AddRect(p, q, alpha(sc, 0.5f), rd, 0, S(1));
  } else if (r.card) {
    dl->AddRectFilled(p, q, hov ? raised : panel, rd);
    dl->AddRect(p, q, hov ? alpha(col, 0.45f) : border, rd, 0, S(1));
  } else if (hov) {
    dl->AddRectFilled(p, q, alpha(hover, 0.75f), rd);
  }
  if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
  float cy = p.y + h * 0.5f, x = p.x + S(10), right = q.x - S(12) - r.keep;
  if (r.icon) {
    float t = r.tile ? std::min(h - S(10), two ? ts * 2.0f : ts * 1.55f) : ts * 1.3f;
    if (r.tile) {
      if (r.busy) busy_tile(dl, ImVec2(p.x + S(7), cy - t * 0.5f), t, col);
      else tile_at(dl, ImVec2(p.x + S(7), cy - t * 0.5f), t, r.icon, col);
      x = p.x + S(7) + t + S(10);
    }
    else {
      float iw = text_w(r.icon, F.ui, ts * 0.88f);
      dtext(dl, ImVec2(x + (t - iw) * 0.5f, cy), r.icon, F.ui, ts * 0.88f, r.sel ? (r.col ? r.col : accent) : col);
      x += t + S(8);
    }
  }
  if (r.right && *r.right) {
    float rw = text_w(r.right, F.ui, ts * 0.78f);
    dtext(dl, ImVec2(right - rw, cy), r.right, F.ui, ts * 0.78f, r.right_col ? r.right_col : faint);
    right -= rw + S(12);
  }
  float iw = r.tip && *r.tip ? S(7) + ts * 0.78f : 0, mw = std::max(S(20), right - x - iw);
  ImFont* f = r.font ? r.font : r.sel || two ? F.semi : F.medium;
  if (two) {
    dtext(dl, ImVec2(x, cy - ts * 0.58f), title, f, ts * 0.93f, theme::text, mw);
    dtext(dl, ImVec2(x, cy + ts * 0.62f), r.sub, F.ui, ts * 0.79f, dim, mw);
  } else {
    dtext(dl, ImVec2(x, cy), title, f, ts * 0.92f, r.sel || r.card || hov ? theme::text : mix(theme::text, dim, 0.35f), mw);
  }
  if (iw > 0) info_at(dl, ImVec2(x + std::min(mw, text_w(title, f, ts * (two ? 0.93f : 0.92f))), two ? cy - ts * 0.58f : cy), r.tip, ts * 0.78f);
  return click;
}

bool toggle(const char* id, bool* v) {
  float h = text_size() * 1.32f, w = h * 1.8f, fh = ImGui::GetFrameHeight();
  ImVec2 p = ImGui::GetCursorScreenPos();
  ImGui::PushID(id);
  bool click = ImGui::InvisibleButton("##tg", ImVec2(w, fh));
  bool hov = ImGui::IsItemHovered();
  float& t = *ImGui::GetStateStorage()->GetFloatRef(ImGui::GetID("##t"), *v ? 1.0f : 0.0f);
  ImGui::PopID();
  if (click) *v = !*v;
  float want = *v ? 1.0f : 0.0f, step = ImGui::GetIO().DeltaTime * 9;
  t = t < want ? std::min(want, t + step) : std::max(want, t - step);
  if (t != want) wake_ui();
  auto* dl = ImGui::GetWindowDrawList();
  ImVec2 a(p.x, p.y + (fh - h) * 0.5f), b(p.x + w, a.y + h);
  ImU32 off = mix(raised, theme::text, hov ? 0.2f : 0.12f), on = hov ? mix(accent, theme::text, 0.12f) : accent;
  dl->AddRectFilled(a, b, mix(off, on, t), h * 0.5f);
  float r = h * 0.5f - S(2.5f), cx = a.x + h * 0.5f + (w - h) * t;
  dl->AddCircleFilled(ImVec2(cx, a.y + h * 0.5f), r, IM_COL32(250, 249, 247, 255));
  return click;
}

bool search_box(const char* id, const char* hint, std::string* s, float w, bool enter) { return icon_input(id, IC_SEARCH, hint, s, w, enter); }

bool icon_input(const char* id, const char* icon, const char* hint, std::string* s, float w, bool enter) {
  float ts = text_size();
  if (w <= 0) w = ImGui::GetContentRegionAvail().x + w;
  float pad = ImGui::GetStyle().FramePadding.y;
  ImVec2 p = ImGui::GetCursorScreenPos();
  ImGui::PushID(id);
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(S(32), pad));
  ImGui::SetNextItemWidth(w);
  ImGui::SetNextItemAllowOverlap();
  float fs = ImGui::GetFontSize(), room = w - S(32) - S(10), over = text_w(hint, ImGui::GetFont(), fs) - room;
  bool r = ImGui::InputText("##s", s, enter ? ImGuiInputTextFlags_EnterReturnsTrue : 0);
  if (s->empty()) {
    dtext(ImGui::GetWindowDrawList(), ImVec2(p.x + S(32), p.y + ImGui::GetItemRectSize().y * 0.5f), hint, ImGui::GetFont(), fs, faint, room);
    if (over > 0) {
      if (ImGui::IsItemHovered() && !ImGui::IsItemActive()) wrap_tip(hint);
    }
  }
  bool act = ImGui::IsItemActive();
  ImGui::PopStyleVar();
  float h = ImGui::GetItemRectSize().y;
  auto* dl = ImGui::GetWindowDrawList();
  if (act) dl->AddRect(p, ImVec2(p.x + w, p.y + h), alpha(accent, 0.7f), ImGui::GetStyle().FrameRounding, 0, S(1.2f));
  dtext(dl, ImVec2(p.x + S(11), p.y + h * 0.5f), icon, F.ui, ts * 0.85f, act ? accent : faint);
  if (!s->empty()) {
    ImVec2 back = ImGui::GetCursorScreenPos(), c(p.x + w - S(28), p.y);
    ImGui::SetCursorScreenPos(c);
    if (ImGui::InvisibleButton("##x", ImVec2(S(26), h))) s->clear(), r = !enter;
    dtext(dl, ImVec2(c.x + S(7), p.y + h * 0.5f), IC_TIMES, F.ui, ts * 0.8f, ImGui::IsItemHovered() ? theme::text : faint);
    if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    ImGui::SetCursorScreenPos(back);
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy(ImVec2(w, h));
  }
  ImGui::PopID();
  return r;
}

static float chip_w(const char* label) { return text_w(label, F.medium, text_size() * 0.82f) + S(24); }

bool chip(const char* id, const char* label, bool on, ImU32 col) {
  float ts = text_size(), h = ts * 1.8f, w = chip_w(label);
  bool plain = !col;
  if (plain) col = accent;
  ImVec2 p = ImGui::GetCursorScreenPos();
  ImGui::PushID(id);
  bool click = ImGui::InvisibleButton("##chip", ImVec2(w, h));
  ImGui::PopID();
  bool hov = ImGui::IsItemHovered();
  auto* dl = ImGui::GetWindowDrawList();
  ImVec2 q(p.x + w, p.y + h);
  dl->AddRectFilled(p, q, on ? alpha(col, 0.24f) : hov ? hover : plain ? raised : alpha(col, 0.1f), h * 0.5f);
  if (on) dl->AddRect(p, q, alpha(col, 0.7f), h * 0.5f, 0, S(1));
  dtext(dl, ImVec2(p.x + S(12), p.y + h * 0.5f), label, F.medium, ts * 0.82f, on ? (plain ? theme::text : mix(col, theme::text, 0.35f)) : plain ? dim : mix(col, theme::text, 0.15f));
  if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
  return click;
}

void chip_line(const char* next) {
  float end = ImGui::GetItemRectMax().x + S(6) + chip_w(next);
  auto* win = ImGui::GetCurrentWindow();
  if (end < win->WorkRect.Max.x) ImGui::SameLine(0, S(6));
}

void heading(const char* s, ImU32 col, const char* icon) {
  float ts = text_size();
  if (ImGui::GetCursorPosY() > S(24)) ImGui::Dummy(ImVec2(0, S(6)));
  ImVec2 p = ImGui::GetCursorScreenPos();
  float x = p.x + S(2), h = ts * 1.5f;
  auto* dl = ImGui::GetWindowDrawList();
  if (icon) dtext(dl, ImVec2(x, p.y + h * 0.5f), icon, F.ui, ts * 0.82f, col ? col : dim), x += ts * 1.35f;
  dtext(dl, ImVec2(x, p.y + h * 0.5f), s, F.semi, ts * 0.86f, col ? col : dim);
  ImGui::Dummy(ImVec2(x - p.x + text_w(s, F.semi, ts * 0.86f), h));
}

void head(const char* icon, ImU32 col, const char* title, const char* sub, float keep, ImFont* font) {
  float ts = text_size(), t = ts * 2.9f, W = ImGui::GetContentRegionAvail().x, mw = std::max(S(40), W - t - S(14) - keep);
  ImVec2 p = ImGui::GetCursorScreenPos();
  auto* dl = ImGui::GetWindowDrawList();
  tile_at(dl, p, t, icon, col);
  float x = p.x + t + S(14);
  bool two = sub && *sub;
  dtext(dl, ImVec2(x, p.y + t * (two ? 0.3f : 0.5f)), title, font ? font : F.semi, ts * 1.22f, theme::text, mw);
  if (two) dtext(dl, ImVec2(x, p.y + t * 0.77f), sub, F.ui, ts * 0.82f, dim, mw);
  ImGui::Dummy(ImVec2(std::max(1.0f, W - keep), t));
}

void dialog_head(const char* icon, ImU32 col, const char* title, const char* tip) {
  float ts = text_size(), t = ts * 2.2f, fs = ts * 1.12f;
  ImVec2 p = ImGui::GetCursorScreenPos();
  auto* dl = ImGui::GetWindowDrawList();
  tile_at(dl, p, t, icon, col);
  float x = p.x + t + S(11), w = text_w(title, F.semi, fs);
  dtext(dl, ImVec2(x, p.y + t * 0.5f), title, F.semi, fs, theme::text);
  if (tip && *tip) w += info_at(dl, ImVec2(x + w, p.y + t * 0.5f), tip);
  ImGui::Dummy(ImVec2(x + w - p.x, t));
}

bool begin_dialog(const char* id, int flags) {
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(22), S(18)));
  bool open = ImGui::BeginPopupModal(id, nullptr, flags | ImGuiWindowFlags_NoTitleBar);
  ImGui::PopStyleVar();
  return open;
}

bool check(const char* label, bool* v) {
  float ts = text_size(), fh = ImGui::GetFrameHeight(), h = ts * 1.12f, w = h * 1.75f, fs = ts * 0.92f;
  ImVec2 p = ImGui::GetCursorScreenPos();
  bool click = ImGui::InvisibleButton(label, ImVec2(w + S(10) + text_w(label, F.ui, fs), fh));
  bool hov = ImGui::IsItemHovered();
  if (click) *v = !*v;
  auto* dl = ImGui::GetWindowDrawList();
  float cy = p.y + fh * 0.5f, k = ImGui::GetStyle().Alpha < 0.99f ? 0.5f : 1.0f;
  ImU32 bg = *v ? (hov ? mix(accent, theme::text, 0.12f) : accent) : mix(raised, theme::text, hov ? 0.2f : 0.12f);
  dl->AddRectFilled(ImVec2(p.x, cy - h * 0.5f), ImVec2(p.x + w, cy + h * 0.5f), alpha(bg, k), h * 0.5f);
  dl->AddCircleFilled(ImVec2(*v ? p.x + w - h * 0.5f : p.x + h * 0.5f, cy), h * 0.5f - S(2.5f), IM_COL32(250, 249, 247, (int)(255 * k)));
  dtext(dl, ImVec2(p.x + w + S(10), cy), label, F.ui, fs, alpha(theme::text, k));
  if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
  return click;
}

void empty(const char* icon, const char* title, const char* desc, ImU32 col) {
  float ts = text_size(), W = ImGui::GetContentRegionAvail().x, H = ImGui::GetContentRegionAvail().y;
  float t = ts * 3.4f, x0 = ImGui::GetCursorPosX();
  ImGui::Dummy(ImVec2(0, std::clamp(H * 0.2f, S(10), S(110))));
  ImVec2 p = ImGui::GetCursorScreenPos();
  tile_at(ImGui::GetWindowDrawList(), ImVec2(p.x + (W - t) * 0.5f, p.y), t, icon, col ? col : accent);
  ImGui::Dummy(ImVec2(0, t + S(6)));
  ImGui::SetCursorPosX(x0 + std::max(0.0f, (W - text_w(title, F.semi, ts * 1.1f)) * 0.5f));
  text(title, F.semi, ts * 1.1f);
  if (desc && *desc) {
    float dw = std::min(W, S(460)), sz = ts * 0.88f;
    const char *s = desc, *e = desc + strlen(desc);
    while (s < e) {
      const char* le = F.ui->CalcWordWrapPosition(sz, s, e, dw);
      if (le == s) le++;
      std::string line(s, le);
      ImGui::SetCursorPosX(x0 + std::max(0.0f, (W - text_w(line.c_str(), F.ui, sz)) * 0.5f));
      text(line.c_str(), F.ui, sz, dim);
      s = le;
      while (s < e && (*s == ' ' || *s == '\n')) s++;
    }
  }
  ImGui::Dummy(ImVec2(0, S(8)));
}

}  // namespace ui
