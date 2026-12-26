#include <algorithm>
#include <chrono>

#include "app.h"

using namespace theme;

namespace {
int day_no(const std::string& key) {  // "2026-12-23" -> days since 1970, -1 if it isn't a date
  int y = 0, m = 0, d = 0;
  if (sscanf(key.c_str(), "%d-%d-%d", &y, &m, &d) != 3) return -1;
  std::chrono::year_month_day v{std::chrono::year(y), std::chrono::month((unsigned)m), std::chrono::day((unsigned)d)};
  return v.ok() ? (int)std::chrono::sys_days(v).time_since_epoch().count() : -1;
}
std::string day_name(int n) {
  std::chrono::year_month_day v{std::chrono::sys_days(std::chrono::days(n))};
  char b[32];
  snprintf(b, sizeof b, "%04d-%02u-%02u", (int)v.year(), (unsigned)v.month(), (unsigned)v.day());
  return b;
}

std::set<int> g_days;
bool g_loaded = false;

void add(const json& list) {
  if (!list.is_array()) return;
  for (auto& r : list) {
    if (!r.is_array() || r.size() != 2 || !r[0].is_string() || !r[1].is_string()) continue;
    int a = day_no(r[0].get<std::string>()), b = day_no(r[1].get<std::string>());
    if (a < 0 || b < a || b - a > 40000) continue;
    for (int i = a; i <= b; i++) g_days.insert(i);
  }
}
void load(const json& cfg) {
  g_loaded = true;
  if (auto it = cfg.find("streak"); it != cfg.end()) add(*it);
}
json runs() {
  json out = json::array();
  for (auto it = g_days.begin(); it != g_days.end();) {
    int a = *it, b = a;
    while (++it != g_days.end() && *it == b + 1) b++;
    out.push_back({day_name(a), day_name(b)});
  }
  return out;
}
}  // namespace

bool streak_auto_text(std::string_view t) {
  for (std::string_view s : {"[CCDesk", "[Nonstop", "You're continuing work from a previous", "Keep a handoff document for this work", "Keep a task list with TaskCreate",
                             "Update the docs this project's CLAUDE.md", "Usage limit is near.", "Your usage limit has reset.", "Stop the loop now:", "This conversation is about to move"})
    if (t.starts_with(s)) return true;
  return false;
}

void App::streak_mark() {
  if (!g_loaded) load(store.cfg);
  if (g_days.insert(day_no(util::day_key(util::now()))).second) store.cfg["streak"] = runs(), save_config();
}

void App::streak_merge(const json& days) {
  if (!g_loaded) load(store.cfg);
  size_t had = g_days.size();
  add(days);
  if (g_days.size() != had) store.cfg["streak"] = runs(), save_config();
}

App::Streak App::streak() {
  if (!g_loaded) load(store.cfg);
  static double looked = 0;
  if (util::now() - looked > 2) {
    looked = util::now();
    size_t had = g_days.size();
    for (auto& k : store.tokens.typed_days())
      if (int n = day_no(k); n > 0) g_days.insert(n);
    if (g_days.size() != had) store.cfg["streak"] = runs(), save_config();
  }
  Streak r;
  int today = day_no(util::day_key(util::now())), run = 0, prev = -2;
  for (int d : g_days) run = d == prev + 1 ? run + 1 : 1, prev = d, r.best = std::max(r.best, run);
  r.today = g_days.count(today) > 0;
  for (int d = r.today ? today : today - 1; g_days.count(d); d--) r.days++;
  for (int i = 0; i < 7; i++) r.week[i] = g_days.count(today - 6 + i) > 0;
  return r;
}

std::string App::streak_tip(const Streak& k) {
  std::string t = k.days ? std::to_string(k.days) + (k.days == 1 ? " day" : " days in a row") : "No streak yet";
  if (k.best > k.days) t += "\nYour best: " + std::to_string(k.best);
  return t + "\n\n" + (k.today ? "Today counts already." : k.days ? "Write to Claude today to keep it." : "Write to Claude today to start one.");
}

float App::draw_streak_pill(float right, float cy) {
  if (!store.cfg.value("streak_top", true)) return 0;
  Streak k = streak();
  float ts = text_size(), fs = ts * 0.92f, h = S(30);
  std::string n = std::to_string(k.days);
  float iw = ui::text_w(IC_FIRE, F.ui, fs), w = S(7) + iw + S(5) + ui::text_w(n.c_str(), F.semi, fs) + S(7);
  if (right <= 0) return w;
  auto* dl = ImGui::GetWindowDrawList();
  ImVec2 p(right - w, cy - h * 0.5f);
  ImGui::SetCursorScreenPos(p);
  bool click = ImGui::InvisibleButton("##streak", ImVec2(w, h)), hov = ImGui::IsItemHovered();
  if (hov) {
    dl->AddRectFilled(p, ImVec2(right, p.y + h), hover, S(8));
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    ui::tooltip(streak_tip(k).c_str());
  }
  ui::dtext(dl, ImVec2(p.x + S(7), cy), IC_FIRE, F.ui, fs, k.today ? ui::tint(1) : faint);
  ui::dtext(dl, ImVec2(p.x + S(12) + iw, cy), n.c_str(), F.semi, fs, k.today ? text : dim);
  if (click) view = View::Today;
  return w;
}

float App::draw_streak_week(ImVec2 p, float h) {
  Streak k = streak();
  float ts = text_size(), big = ts * 1.55f, d = ts * 0.92f, step = d + S(7);
  std::string n = std::to_string(k.days);
  const char* unit = "day streak";
  float iw = ui::text_w(IC_FIRE, F.ui, big * 0.86f), nw = ui::text_w(n.c_str(), F.bold, big);
  float left = std::max(iw + S(8) + nw, ui::text_w(unit, F.ui, ts * 0.8f)), w = left + S(18) + step * 7 - S(7);
  if (h <= 0) return w;
  auto* dl = ImGui::GetWindowDrawList();
  ImVec2 back = ImGui::GetCursorScreenPos();
  ImGui::SetCursorScreenPos(p);
  ImGui::Dummy(ImVec2(w, h));
  if (ImGui::IsItemHovered()) ui::tooltip(streak_tip(k).c_str());
  ImGui::SetCursorScreenPos(back);
  float y1 = p.y + ts * 0.85f, y2 = p.y + ts * 2.2f, x = p.x + left + S(18);
  ImU32 fire = ui::tint(1);
  ui::dtext(dl, ImVec2(p.x, y1), IC_FIRE, F.ui, big * 0.86f, k.today ? fire : faint);
  ui::dtext(dl, ImVec2(p.x + iw + S(8), y1), n.c_str(), F.bold, big, text);
  ui::dtext(dl, ImVec2(p.x, y2), unit, F.ui, ts * 0.8f, dim);
  for (int i = 0; i < 7; i++) {
    ImVec2 c(x + i * step + d * 0.5f, y1);
    std::string l = util::fmt_date(util::now() - (6 - i) * 86400.0, "%a").substr(0, 1);
    if (k.week[i]) {
      dl->AddCircleFilled(c, d * 0.5f, alpha(fire, 0.24f), 24);
      ui::dtext(dl, ImVec2(c.x - ui::text_w(IC_CHECK, F.ui, d * 0.58f) * 0.5f, c.y), IC_CHECK, F.ui, d * 0.58f, fire);
    } else dl->AddCircle(c, d * 0.5f - S(0.5f), i == 6 ? dim : border, 24, S(1.2f));
    ui::dtext(dl, ImVec2(c.x - ui::text_w(l.c_str(), F.ui, ts * 0.74f) * 0.5f, y2), l.c_str(), F.ui, ts * 0.74f, i == 6 ? text : faint);
  }
  return w;
}
