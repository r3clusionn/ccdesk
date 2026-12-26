#include <algorithm>
#include <cmath>
#include <numeric>

#include "app.h"
#include "settings_ui.h"

using namespace theme;

namespace {
constexpr double kWindow = 5 * 3600;
struct Spot {
  double next_try = 0;
  bool seen = true;
  bool sending = false;
  std::string err;
};
std::map<int, Spot> g_spot;
double last_sent(App& app, int i) {
  auto it = app.store.cfg.find("space_sent");
  return it != app.store.cfg.end() && it->is_object() ? it->value(app.acc.list[i].key(), 0.0) : 0;
}
}  // namespace

// when each window should start so the resets are evenly spaced, with the least waiting
std::vector<double> spaced_starts(const std::vector<double>& free_at) {
  size_t n = free_at.size();
  if (n < 2 || n > 6) return free_at;
  std::vector<double> best;
  double low = 1e18, gap = kWindow / n;
  std::vector<int> slot(n);
  std::iota(slot.begin(), slot.end(), 0);
  do {
    for (double base : free_at) {
      std::vector<double> t(n);
      double wait = 0;
      for (size_t i = 0; i < n; i++) {
        t[i] = base + slot[i] * gap;
        t[i] += std::ceil((free_at[i] - 1 - t[i]) / kWindow) * kWindow;
        wait += std::max(0.0, t[i] - free_at[i]);
      }
      if (wait < low - 1) low = wait, best = t;
    }
  } while (std::next_permutation(slot.begin(), slot.end()));
  return best;
}

void App::forget_spacing() { g_spot.clear(), space_plan.clear(); }

void App::pump_spacing() {
  static double last = 0;
  double now = util::now();
  if (now - last < 15) return;
  last = now;
  space_plan.clear();
  if (!store.cfg.value("space_resets", false) || claude.empty()) return;
  std::vector<int> who;
  std::vector<double> free_at;
  for (int i = 0; i < (int)acc.list.size(); i++) {
    auto& u = acc.list[i].usage;
    auto& g = g_spot[i];
    double sent = last_sent(*this, i);
    if (u.five_reset > now) {
      g.err.clear();
      if (u.fetched > sent) g.seen = true;
    }
    if (!u.known || !u.logged_in || (u.five < 0 && u.week < 0) || (u.week >= 99.5 && u.week_reset > now)) continue;
    who.push_back(i);
    // Claude rounds a window's start down to 10 minutes
    free_at.push_back(u.five_reset > now ? u.five_reset : !g.seen && now < sent + kWindow ? sent + kWindow : now);
  }
  if (who.size() < 2) return;
  auto start = spaced_starts(free_at);
  for (size_t k = 0; k < who.size(); k++) space_plan[who[k]] = start[k];
  for (size_t k = 0; k < who.size(); k++) {
    int i = who[k];
    auto& u = acc.list[i].usage;
    auto& g = g_spot[i];
    if (free_at[k] > now || start[k] > now || now < g.next_try || g.sending || u.fetching) continue;
    if (u.fetched < now - 60 || !u.error.empty()) {  // a window may have been started elsewhere
      if (!u.error.empty()) g.next_try = now + 120;
      acc.poll(i);
      continue;
    }
    g.next_try = now + 600;
    g.sending = true;
    run_job("spacing", {claude, "-p", "--model", "haiku", "--effort", "low", "--system-prompt", "Answer with: ok", "--tools", "", "--strict-mcp-config",
                        "--setting-sources", "", "--no-session-persistence", "ok"},
            i, util::home(), [this, i](bool good, const std::string& out) {
              auto& g = g_spot[i];
              g.sending = false;
              g.err = good ? "" : util::ellipsize(util::trim(out), 100);
              if (good && i < (int)acc.list.size()) {
                g.seen = false;
                store.cfg["space_sent"][acc.list[i].key()] = util::now();
                save_config();
              }
              after(4, [this, i] { acc.poll(i); });
            });
    return;
  }
}

void App::draw_spacing() {
  float ts = text_size();
  double now = util::now();
  bool on = store.cfg.value("space_resets", false);
  int n = (int)acc.list.size(), use = on && space_plan.size() > 1 ? (int)space_plan.size() : n, gap = (int)std::lround(300.0 / use);
  std::string tip = "With " + std::to_string(use) + " accounts, one resets about every " + std::to_string(gap / 60) + " h " + std::to_string(gap % 60) +
            " min, instead of all at once. An account's 5-hour window starts with its first message, so when an account is free and its turn has come, "
            "CCDesk sends it a tiny Haiku message (about 600 tokens, in an empty chat that isn't saved).\n\n"
            "An account that hasn't reset yet never gets one: CCDesk looks at its real usage first and waits. If you use a free account before its "
            "turn, that starts its window and the plan moves around it. Nothing ever stops you from using an account.\n\n"
            "CCDesk must be open. It takes a few hours to line up. It may be on on two computers.";
  sui::flag("Space out the 5-hour resets", "space_resets", false, tip.c_str(), "accounts window");
  if (!on || !sui::block("", nullptr, "space out 5-hour resets accounts")) return;
  if (space_plan.empty()) {
    bool wait = std::any_of(acc.list.begin(), acc.list.end(), [](auto& a) { return !a.usage.known; });
    ui::text(wait ? "Checking the accounts…" : "Paused: it needs two accounts that are logged in and have weekly usage left.", F.ui, ts * 0.8f, dim);
  }
  float x0 = ImGui::GetCursorPosX();
  for (int i = 0; i < n; i++) {
    auto& u = acc.list[i].usage;
    auto& g = g_spot[i];
    double t = space_plan.count(i) ? space_plan[i] : 0, sent = last_sent(*this, i);
    std::string st;
    if (!u.known) st = "checking…";
    else if (!u.logged_in) st = "not logged in";
    else if (u.week >= 99.5 && u.week_reset > now) st = "left out: no weekly usage left, resets " + util::fmt_until(u.week_reset);
    else if (g.sending) st = "sending its message now";
    else if (u.five_reset > now) st = "in its window until " + util::fmt_clock(u.five_reset) + (t <= 0 ? "" : t < u.five_reset + 90 ? ", next message right after" : ", next message at " + util::fmt_clock(t));
    else if (t > now + 30) st = "free, message at " + util::fmt_clock(t);
    else if (t > 0) st = g.err.empty() ? "free, its message goes out now" : "free";
    else st = "free";
    ui::text(util::ellipsize(acc.list[i].name, 18).c_str(), F.medium, ts * 0.8f, dim);
    ImGui::SameLine(x0 + S(110));
    ui::text(st.c_str(), F.ui, ts * 0.8f, dim);
    if (sent > now - 86400) {
      ImGui::SameLine(0, S(12));
      ui::text(("last message " + util::fmt_clock(sent)).c_str(), F.ui, ts * 0.8f, faint);
    }
    if (!g.err.empty()) ui::text(("The message failed (" + g.err + "). Next try at " + util::fmt_clock(g.next_try) + ".").c_str(), F.ui, ts * 0.78f, warn);
  }
  sui::block_end();
}
