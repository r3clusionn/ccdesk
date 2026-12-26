#include <algorithm>
#include <cmath>

#include "app.h"
#include "imgui_stdlib.h"

using namespace theme;

namespace {
constexpr double kFull = 99.5;
const char* kResetPrompt =
    "Your usage limit has reset. Continue exactly where you left off; re-check the last step you were on before carrying on.";
const char* kHerePrompt = "[CCDesk] Carry on here, exactly where you left off.";

std::string held_text(Session* s) {
  std::string r;
  for (auto& m : s->after_reset) r += (r.empty() ? "" : "\n\n") + m;
  s->after_reset.clear();
  return r;
}
std::string chat_name(Session* s) { return s->title.empty() ? "Session" : s->title; }
std::string at_text(double t) { return util::fmt_clock(t) + " (" + util::fmt_until(t) + ")"; }
}  // namespace

bool App::auto_continue(Session* s) {
  auto& m = store.session_meta(s->id);
  if (m.auto_continue == "on") return true;
  if (m.auto_continue == "off") return false;
  if (unattended(s) || !s->goal.empty() || !s->loop.empty() || !s->carry_goal.empty() || !s->carry_loop.empty()) return true;
  json d = project_defaults(s->cwd);
  if (d.contains("auto_continue") && d["auto_continue"].is_boolean()) return d["auto_continue"];
  return store.cfg.value("auto_continue", false);
}

std::string App::limit_how(Session* s) {
  std::string h = store.session_meta(s->id).limit_how;
  bool away = unattended(s);
  if (h.empty() || (away && h == "ask"))
    h = away ? store.cfg.value("limit_how_away", std::string("here_fresh"))
        : store.cfg.value("auto_continue", false) ? store.cfg.value("limit_how", std::string("ask"))
                                                  : "ask";
  if (!multi() && h.starts_with("rotate")) h.replace(0, 6, "here");
  return h;
}

std::string App::limit_how_text(const std::string& how, int account) {
  if (!multi() && how == "ask") return "A popup asks you every time. If you don't answer, the chat waits and carries on right here at the reset.";
  if (!multi() && how != "off") return util::ends_with(how, "_fresh") ? "Waits for the reset every time, then carries on in a fresh chat from a handoff." : "Waits for the reset every time, then carries on in this same chat.";
  std::string me = account >= 0 && account < (int)acc.list.size() ? acc.list[account].name : "its account";
  if (how == "off") return "Nothing happens by itself. A card in the chat shows your choices.";
  if (how == "ask") return "A popup asks you every time. If you don't answer, the chat waits and carries on right here at the reset, on " + me + ".";
  if (how == "here") return "Waits for " + me + "'s reset every time, then carries on in this same chat. It never changes accounts.";
  if (how == "here_fresh") return "Waits for " + me + "'s reset every time, then carries on in a fresh chat from a handoff. It never changes accounts.";
  if (how == "rotate") return "Moves this same chat to whichever account has room first, again and again. If all are full, it waits for the first reset. "
                              "Every move reads the whole chat again.";
  return "Carries on in a fresh chat from a handoff, on whichever account has room first, again and again. If all are full, it waits for the first reset.";
}

bool App::limit_how_ui(const char* id, std::string& how, bool* on, int account, float w) {
  float ts = text_size();
  ImGui::PushID(id);
  bool changed = false;
  std::string cur = on && !*on ? "off" : how;
  bool fresh = util::ends_with(cur, "_fresh");
  int v = cur == "off" ? 0 : cur == "ask" ? 1 : cur.starts_with("here") || !multi() ? 2 : 3;
  const char* l[] = {"Off", "Ask me", multi() ? "This account only" : "Carry on at the reset", "All accounts"};
  int skip = on ? 0 : 2, count = (multi() ? 4 : 3) - skip;
  v = std::max(0, v - skip);
  auto set = [&] {
    int k = v + skip;
    if (on) *on = k != 0;
    if (k == 1) how = "ask";
    if (k >= 2) how = std::string(k == 2 ? "here" : "rotate") + (fresh ? "_fresh" : "");
    changed = true;
  };
  const float iw = S(7) + ts * 0.95f;
  ImVec2 p0 = ImGui::GetCursorScreenPos();
  float ih = ImGui::GetFrameHeight();
  w -= iw;
  if (count > 1) {
    if (ui::segmented("acct", &v, l + skip, count, w)) set();
    ih = ImGui::GetItemRectSize().y > 0 ? ImGui::GetItemRectMax().y - p0.y : ih;
  }
  if (v + skip >= 2) {
    const char* c[] = {"Same chat", "Fresh chat"};
    int f = fresh;
    if (ui::segmented("chat", &f, c, 2, w)) fresh = f, set();
  }
  ui::info_at(ImGui::GetWindowDrawList(), ImVec2(p0.x + w, p0.y + ih * 0.5f), limit_how_text(on && !*on ? "off" : how, account).c_str(), ts * 0.95f);
  ImGui::PopID();
  return changed;
}

void App::note_limit(Session* s, double resets_at, const std::string& kind) {
  if (!s || resets_at <= util::now()) return;
  if (s->limited_until == resets_at) return;
  s->limited_until = resets_at;
  s->limit_kind = kind;
  s->limit_dismissed = false;
  if (auto w = limit_wait.find(s->id); w != limit_wait.end() && w->second.account == s->account && w->second.at < resets_at - 60)
    w->second.at = resets_at, save_plan(s);
  notify("Usage limit reached", chat_name(s) + ": resets " + util::fmt_until(resets_at), s);
}

double App::account_free_at(int a) {
  if (a < 0 || a >= (int)acc.list.size()) return 1e18;
  auto& u = acc.list[a].usage;
  if (u.known && !u.logged_in) return 1e18;
  if (u.five < 0) return util::now() + 1;
  double t = util::now();
  double p5 = store.cfg.value("wrap_up_pct", 90.0), pw = store.cfg.value("wrap_up_week_pct", 98.0);
  bool five_full = u.five >= p5 && u.five_reset > util::now(), week_full = u.week >= pw && u.week_reset > util::now();
  if (week_full) t = std::max(t, u.week_reset);
  if (five_full) t = std::max(t, u.five_reset);
  return t;
}

int App::soonest_account(double* when, Session* s) {
  int best = -1, own = s ? s->account : acc.active;
  double bt = 1e18, bw = 1e18;
  for (int i = 0; i < (int)acc.list.size(); i++) {
    double at = account_free_at(i);
    if (s && i == own) at = std::max(at, s->limited_until);  // the limit itself knows best
    double t = at - (i == own ? 30 : 0);
    if (t < bt) bt = t, bw = at, best = i;
  }
  if (when) *when = bw;
  return bw >= 1e17 ? -1 : best;
}

double App::full_until(int a, Session* s) {
  double now = util::now(), t = 0;
  if (s && a == s->account && s->limited_until > now) return s->limited_until;
  if (a < 0 || a >= (int)acc.list.size()) return 0;
  auto& u = acc.list[a].usage;
  if (u.week >= kFull && u.week_reset > now) t = u.week_reset;
  if (u.five >= kFull && u.five_reset > now) t = std::max(t, u.five_reset);
  return t;
}

double App::next_reset(int a, Session* s) {
  double now = util::now();
  if (double t = full_until(a, s)) return t;
  if (double t = account_free_at(a); t > now + 5 && t < 1e17) return t;
  return a >= 0 && a < (int)acc.list.size() && acc.list[a].usage.five_reset > now ? acc.list[a].usage.five_reset : 0;
}

bool App::warned(Session* s, double reset) {
  return std::any_of(s->warned_for.begin(), s->warned_for.end(), [&](double r) { return std::fabs(r - reset) < 120; });  // two sources round differently
}

void App::mark_warned(Session* s, double reset) {
  if (reset <= util::now() || warned(s, reset)) return;
  std::erase_if(s->warned_for, [](double r) { return r < util::now(); });
  s->warned_for.push_back(reset);
  store.session_meta(s->id).warned_for = s->warned_for;
}

void App::skip_old_warning(Session* s) {
  static std::set<std::string> looked;
  if (s->account < 0 || s->account >= (int)acc.list.size()) return;
  auto& u = acc.list[s->account].usage;
  if (u.five < 0 || !looked.insert(s->id + ":" + std::to_string(s->account)).second) return;
  if (u.five >= store.cfg.value("wrap_up_pct", 90.0)) mark_warned(s, u.five_reset);
  if (u.week >= store.cfg.value("wrap_up_week_pct", 98.0)) mark_warned(s, u.week_reset);
}

std::string App::plan_text(Session* s, const LimitWait& w) {
  bool later = w.at > util::now() + 5;
  int n = (int)acc.list.size();
  std::string on = multi() ? ", on " + acc.list[std::clamp(w.account, 0, n - 1)].name : "", to = acc.list[std::clamp(w.account, 0, n - 1)].name;
  bool same = w.account == s->account;
  bool waits_turn = !later && (s->busy || wrapping.count(s->id));
  std::string when = later ? "At " + at_text(w.at) : waits_turn ? "Once Claude finishes this turn" : "Now";
  std::string then = w.go_on ? " and carries on by itself" : " and waits for your message", r;
  if (w.fresh) r = when + ", a fresh chat starts" + (multi() ? " on " + to : "") + " from a handoff" + then + ". This chat closes" + (later ? " then." : ".");
  else if (!same) r = when + ", this chat moves to " + to + then + ".";
  else if (later) r = w.go_on ? "This chat waits here and carries on by itself at " + at_text(w.at) + on + "."
                              : "This chat waits here. You get a notification at " + at_text(w.at) + ".";
  else r = when + (w.go_on ? ", this chat carries on right here" : ", nothing changes") + on + ".";
  if (w.any && later) r += " If another account gets room sooner, it goes there instead.";
  return r;
}

std::string App::limit_plan_text(Session* s) {
  auto it = limit_wait.find(s->id);
  return it == limit_wait.end() ? "" : plan_text(s, it->second);
}

void App::save_plan(Session* s) {
  auto it = limit_wait.find(s->id);
  json p;
  if (it != limit_wait.end() && it->second.at > 0) {
    auto& w = it->second;
    p = {{"account", w.account}, {"at", w.at}, {"ready", w.ready}, {"fresh", w.fresh}, {"go_on", w.go_on}, {"any", w.any}, {"chosen", w.chosen},
         {"limited", s->limited_until}, {"kind", s->limit_kind}, {"cwd", s->cwd}};
  }
  json& m = store.session_meta(s->id).plan;
  if (m == p) return;
  m = p;
  save_config();
}

void App::set_plan(Session* s, const LimitWait& w) {
  limit_wait[s->id] = w;
  s->limit_dismissed = false;
  if (w.chosen) limit_ask.erase(s->id);
  save_plan(s);
}

void App::drop_plan(Session* s) {
  limit_wait.erase(s->id);
  save_plan(s);
}

void App::restore_plan(Session* s) {
  auto& m = store.session_meta(s->id);
  s->warned_for = m.warned_for;
  if (!m.plan.is_object() || limit_wait.count(s->id)) return;
  json p = m.plan;
  double at = p.value("at", 0.0);
  if (at < util::now() - 900) {
    m.plan = json();
    s->add_note(IC_CLOCK "  CCDesk was closed at " + util::fmt_clock(at) + ", so the planned continue didn't happen.");
    return;
  }
  LimitWait w;
  w.account = std::clamp(p.value("account", 0), 0, (int)acc.list.size() - 1), w.at = at, w.ready = p.value("ready", std::string());
  w.fresh = p.value("fresh", false), w.go_on = p.value("go_on", true), w.any = p.value("any", false), w.chosen = p.value("chosen", false);
  limit_wait[s->id] = w;
  if (double t = p.value("limited", 0.0); t > util::now()) s->limited_until = t, s->limit_kind = p.value("kind", std::string());
  s->add_note(IC_CLOCK "  Still planned: " + plan_text(s, w));
}

void App::reopen_planned() {
  std::vector<std::pair<std::string, std::string>> open;
  for (auto& [id, m] : store.meta)
    if (m.plan.is_object() && m.plan.value("at", 0.0) > util::now() - 900 && !find(id)) open.push_back({id, m.plan.value("cwd", std::string())});
  Session* was = cur();
  for (auto& [id, cwd] : open)
    for (auto& si : store.sessions_for(cwd))
      if (si.id == id) {
        open_session(si);
        break;
      }
  if (was) select(was);
}

void App::choose_next(Session* s, LimitWait w) {
  if (!s) return;
  take_back(s);
  w.chosen = true;
  if (w.any) {
    double t = 0;
    int a = soonest_account(&t, s);
    if (a >= 0) w.account = a, w.at = t <= util::now() + 5 ? 0 : t;
  }
  if (w.ready.empty())
    if (auto wf = wrap_file.find(s->id); wf != wrap_file.end()) {
      bool asked = false;
      for (size_t i = wf->second.second; i < s->items.size(); i++) asked |= s->items[i].kind == ItemKind::User;
      if (!asked) w.ready = wf->second.first;
    }
  set_plan(s, w);
  bool wrapping_up = wrapping.count(s->id);
  if (w.at > 0 || wrapping_up || (s->busy && !w.fresh)) {
    s->add_note(std::string(IC_CLOCK "  ") + plan_text(s, w));
    return;
  }
  limit_go(s);
}

void App::limit_next(Session* s, const std::string& ready) {
  std::string how = limit_how(s);
  bool ac = auto_continue(s);
  double now = util::now(), own = next_reset(s->account, s);
  LimitWait w;
  w.account = s->account, w.ready = ready;
  if (!ac || how == "ask") {
    limit_ask[s->id] = {own > 0 ? own : now + 5 * 3600, s->items.size()};
    s->limit_dismissed = false;
    if (ac && own > 0) w.at = own, set_plan(s, w);
    notify("Usage limit: what should happen next?", chat_name(s) + ": " + (ac && own > 0 ? "if you don't choose, it carries on here at " + util::fmt_clock(own) : "waiting for your choice"), s);
    pop_next(s);
    return;
  }
  bool all = how.starts_with("rotate");
  w.fresh = util::ends_with(how, "_fresh");
  w.at = own;
  if (all) {
    double t = 0;
    if (int a = soonest_account(&t, s); a >= 0) w.account = a, w.at = t <= now + 5 ? 0 : t, w.any = true;
  }
  if ((w.account == s->account || w.at > 0) && use_rest(s, ready, w.fresh)) return;
  set_plan(s, w);
  if (w.at == 0) {
    limit_go(s);
    return;
  }
  s->add_note(std::string(IC_CLOCK "  ") + plan_text(s, w));
  notify("Waiting for a usage limit", plan_text(s, w), s);
}

void App::go_here(Session* s, const std::string& prompt, const std::string& note) {
  if (!s->alive) start(s);
  if (!prompt.empty()) s->send(prompt, "later");
  for (auto& m : s->after_reset) s->send(m, "later");
  s->after_reset.clear();
  s->resume_auto();
  s->add_note(std::string(IC_PLAY "  ") + note);
}

void App::limit_go(Session* s) {
  auto it = limit_wait.find(s->id);
  if (it == limit_wait.end()) return;
  LimitWait w = it->second;
  drop_plan(s);
  limit_ask.erase(s->id);
  if (w.account < 0 || w.account >= (int)acc.list.size()) w.account = s->account;
  bool waited = w.at > 0;
  if (waited) s->limited_until = 0;
  std::string name = acc.list[w.account].name;
  if (w.fresh) {
    HandoffSrc src{s->id, s->cwd, s->title, w.account, s->model, s->effort, s->handoff, s->handoff_path, s};
    src.ready = w.ready;
    src.wait = !w.go_on;
    src.extra = held_text(s);
    s->limit_dismissed = true;
    if (waited || !w.chosen) {
      src.by_limit = true;
      limit_moved[s->id] = s->items.size() + 1;
      s->add_note(std::string(IC_FORWARD "  Continuing in a fresh chat on ") + name + (w.ready.empty() ? " (a handoff is written first)." : " from the wrap-up handoff."));
      notify("Continuing in a fresh chat", name, s);
    }
    continue_from(src);
  } else if (w.account != s->account) {
    go_on_there[s->id] = w.go_on;
    carry_then_switch(s, w.account);
    if (waited || !w.chosen) notify(w.go_on ? "Continuing on another account" : "Moved to another account", name, s);
  } else {
    std::string p = !w.go_on ? "" : waited ? store.cfg.value("auto_continue_prompt", std::string(kResetPrompt)) : std::string(kHerePrompt);
    go_here(s, p, waited ? (w.go_on ? "Limit reset: carrying on here, on " + name + "." : "Limit reset: " + name + " has room again.") : "Carrying on here, on " + name + ".");
    if (waited) notify(w.go_on ? "Limit reset: carrying on" : "Usage limit has reset", chat_name(s), s);
  }
}

bool App::use_rest(Session* s, const std::string& ready, bool fresh) {
  if (!s || (fresh && ready.empty()) || !store.cfg.value("use_rest", true) || s->limited_until > util::now()) return false;
  auto& u = acc.list[std::clamp(s->account, 0, (int)acc.list.size() - 1)].usage;
  double stop = store.cfg.value("use_rest_until", 97.0);
  if (u.five < 0 || u.five >= stop || u.five_reset <= util::now() || u.week >= store.cfg.value("wrap_up_week_pct", 98.0)) return false;
  std::string left = std::to_string((int)std::max(1.0, 100 - u.five)) + "%", name = acc.list[s->account].name;
  if (!fresh) {
    go_here(s, "[CCDesk] Thanks, that's saved. Carry on here with the work. " + low_note(s->account),
            "Wrapped up. Carrying on here with what's left of " + name + "'s 5-hour window (about " + left + ").");
    return true;
  }
  HandoffSrc src{s->id, s->cwd, s->title, s->account, s->model, s->effort, s->handoff, s->handoff_path, s};
  src.ready = ready;
  src.by_limit = true;
  src.extra = held_text(s);
  s->limit_dismissed = true;
  limit_moved[s->id] = s->items.size() + 1;
  s->add_note(std::string(IC_FORWARD "  Using the rest of ") + name + "'s 5-hour window (about " + left + " left) in a fresh chat from the wrap-up handoff.");
  continue_from(src);
  return true;
}

std::string App::low_note(int a) {
  if (a < 0 || a >= (int)acc.list.size()) return "";
  auto& u = acc.list[a].usage;
  if (u.five < store.cfg.value("wrap_up_pct", 90.0) || u.five_reset <= util::now()) return "";
  return "Note: this account has only about " + std::to_string((int)std::max(1.0, 100 - u.five)) + "% of its 5-hour limit left (it resets at " +
         util::fmt_clock(u.five_reset) + "). Work in small steps and add each result to the docs as soon as you have it, so nothing is lost when the "
         "limit hits. Don't start anything long that would be left half-done.";
}

void App::pump_limits() {
  static double last = 0, quick = 0;
  double now = util::now();
  if (now - quick < 0.5) return;
  quick = now;
  for (auto& sp : sessions) {
    Session* s = sp.get();
    auto w = limit_wait.find(s->id);
    if (w == limit_wait.end() || s->retired || s->busy || wrapping.count(s->id) || docs_first.count(s->id)) continue;
    if (w->second.at > 0 && now < w->second.at + 60) continue;
    limit_go(s);
    return;  // may open a session: the list changes
  }
  if (now - last < 10) return;
  last = now;
  static std::map<std::string, double> planned;
  for (size_t i = 0; i < sessions.size(); i++) {
    Session* s = sessions[i].get();
    if (s->retired) continue;
    if (auto a = limit_ask.find(s->id); a != limit_ask.end()) {
      bool wrote = false;
      for (size_t k = a->second.items; k < s->items.size(); k++)
        wrote |= s->items[k].kind == ItemKind::User && s->items[k].parent.empty() && !s->items[k].text.starts_with("[CCDesk]");
      if (now > a->second.until || wrote) {
        limit_ask.erase(a);
        if (auto w = limit_wait.find(s->id); wrote && w != limit_wait.end() && !w->second.chosen && s->limited_until < now) drop_plan(s);
      }
    }
    if (auto w = limit_wait.find(s->id); w != limit_wait.end() && w->second.any && w->second.at > 0) {
      double t = 0;
      int a = soonest_account(&t, s);
      if (a >= 0 && t < w->second.at - 60) w->second.account = a, w->second.at = t <= now + 5 ? 0 : t, save_plan(s);
    }
    if (auto mv = limit_moved.find(s->id); mv != limit_moved.end()) {
      bool asked = false;
      for (size_t k = mv->second; k < s->items.size(); k++) asked |= s->items[k].kind == ItemKind::User;
      if (!asked) {
        s->limit_dismissed = true;
        continue;
      }
      limit_moved.erase(mv);
    }
    if (s->limited_until > now && !s->limit_dismissed && !limit_wait.count(s->id) && !wrapping.count(s->id) && planned[s->id] != s->limited_until) {
      planned[s->id] = s->limited_until;
      auto wf = wrap_file.find(s->id);
      limit_next(s, wf != wrap_file.end() && wf->second.second == s->items.size() ? wf->second.first : "");
      return;
    }
    if (limit_wait.count(s->id)) continue;
    // no rate event told us when it resets
    if (s->limited_until == 0 && !s->busy && !s->items.empty()) {
      auto& it = s->items.back();
      if (it.kind == ItemKind::Error && it.text.size() < 600 &&
          (util::icontains(it.text, "usage limit") || util::icontains(it.text, "limit reached") || util::icontains(it.text, "hit your limit"))) {
        auto& u = acc.list[std::clamp(s->account, 0, (int)acc.list.size() - 1)].usage;
        double r = u.week >= 99 ? u.week_reset : u.five_reset;
        if (r > now) note_limit(s, r, u.week >= 99 ? "seven_day" : "five_hour");
      }
    }
    if (s->limited_until == 0 || now < s->limited_until + 75) continue;
    s->limited_until = 0;
    if (!s->after_reset.empty()) {
      size_t n = s->after_reset.size();
      go_here(s, "", "Limit reset: sent " + std::to_string(n) + " held message" + (n == 1 ? "." : "s."));
      notify("Limit reset: held messages sent", chat_name(s), s);
    } else {
      notify("Usage limit has reset", chat_name(s), s);
    }
  }
}

namespace {
struct NextAsk {
  std::string sid;
  bool closed = false;
  SessionInfo si;
  int fresh = 0, account = 0, later = 0, wait = 0;
  bool limit = false, always = false, open = false;
} g_ask;

bool pick(const char* id, bool on, const char* title, const std::string& sub, const std::string& right, ImU32 rcol, float w, bool enabled = true) {
  float ts = text_size(), h = ts * 2.75f;
  ImVec2 p = ImGui::GetCursorScreenPos();
  bool r = ImGui::InvisibleButton(id, ImVec2(w, h)) && enabled;
  bool hv = ImGui::IsItemHovered() && enabled;
  auto* dl = ImGui::GetWindowDrawList();
  ImVec2 e(p.x + w, p.y + h);
  float a = enabled ? 1.0f : 0.4f;
  dl->AddRectFilled(p, e, on ? accent_soft : hv ? hover : raised, S(9));
  if (on) dl->AddRect(p, e, alpha(accent, 0.7f), S(9));
  ImVec2 c(p.x + S(18), p.y + h * 0.5f);
  dl->AddCircle(c, S(7), alpha(on ? accent : dim, a), 0, S(1.5f));
  if (on) dl->AddCircleFilled(c, S(3.5f), accent);
  float rw = right.empty() ? 0 : ui::text_w(right.c_str(), F.medium, ts * 0.8f) + S(20), x = p.x + S(36);
  dl->PushClipRect(p, ImVec2(e.x - rw - S(6), e.y), true);
  dl->AddText(F.semi, ts * 0.92f, ImVec2(x, p.y + h * 0.5f - ts * 1.08f), alpha(text, a), title);
  dl->AddText(F.ui, ts * 0.78f, ImVec2(x, p.y + h * 0.5f + ts * 0.12f), alpha(dim, a), sub.c_str());
  dl->PopClipRect();
  if (rw > 0) dl->AddText(F.medium, ts * 0.8f, ImVec2(e.x - rw + S(6), p.y + (h - ts * 0.8f) * 0.5f), alpha(rcol, a), right.c_str());
  return r;
}
}  // namespace

void App::ask_next(Session* s, bool fresh, int account, bool later, bool limit, bool wait) {
  if (!s) return;
  g_ask = NextAsk{};
  g_ask.sid = s->id, g_ask.fresh = fresh, g_ask.account = account, g_ask.later = later, g_ask.wait = wait, g_ask.limit = limit;
  g_ask.open = true;
}

void App::ask_next_closed(const SessionInfo& si, int account) {
  g_ask = NextAsk{};
  g_ask.sid = si.id, g_ask.closed = true, g_ask.si = si, g_ask.fresh = 1, g_ask.account = account;
  g_ask.open = true;
}

void App::pop_next(Session* s) {
  auto c = composers.find(s);
  bool typing = c != composers.end() && !util::trim(c->second.text).empty();
  if (cur() != s || view != View::Chat || typing || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) return;
  ask_next(s, false, s->account, true, true, false);
}

void App::draw_next_modal() {
  if (g_ask.open) ImGui::OpenPopup("##next"), g_ask.open = false;
  ImGui::SetNextWindowSize(ImVec2(S(700), 0));
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(22), S(18)));
  bool open = ImGui::BeginPopupModal("##next", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove);
  ImGui::PopStyleVar();
  if (!open) return;
  auto& N = g_ask;
  float ts = text_size(), W = ImGui::GetContentRegionAvail().x, gap = S(8), half = (W - gap) / 2;
  double now = util::now();
  Session* s = find(N.sid);
  int n = (int)acc.list.size();
  bool moving = s && s->retired && s->retired_to.empty();
  if ((!s && !N.closed) || moving) {
    if (moving) toast("This chat is moving to a fresh one: its handoff is being written.");
    ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    return;
  }
  Session shown;
  if (!s) shown.id = N.sid, shown.cwd = N.si.cwd, shown.title = N.si.title.empty() ? N.si.first_prompt : N.si.title, shown.account = store.session_meta(N.sid).account >= 0 ? store.session_meta(N.sid).account : acc.active;
  Session* c = s ? s : &shown;
  int own = std::clamp(c->account, 0, n - 1);
  auto head = [&](const char* t) {
    ImGui::Dummy(ImVec2(0, S(4)));
    ui::text(t, F.semi, ts * 0.82f, dim);
  };
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, gap));
  bool limited = s && s->limited_until > now;
  std::string about = chat_name(c) + (multi() ? ", on " + acc.list[own].name : "") + (limited ? ", which has room again " + at_text(s->limited_until) : std::string()) + ".";
  ui::dialog_head(limited ? IC_CLOCK : IC_FORWARD, limited ? warn : ui::tint(1), limited ? "Usage limit reached. What should happen?" : "What should happen with this chat?", about.c_str());

  head("Chat");
  if (pick("same", !N.fresh, N.closed ? "Open this chat again" : "Stay in this chat", "Claude keeps everything said here", "", 0, half)) N.fresh = 0;
  ImGui::SameLine(0, gap);
  if (pick("new", N.fresh, "Fresh chat", "Starts from a short handoff; this one closes", "", 0, half)) N.fresh = 1;

  if (n > 1) head("Account");
  auto full = [&](int a) { return full_until(a, s); };
  for (int i = 0; n > 1 && i < n; i++) {
    auto& u = acc.list[i].usage;
    bool out = u.known && !u.logged_in;
    double f = full(i);
    std::string sub = u.five < 0 ? "usage not checked yet" : "5-hour " + std::to_string((int)u.five) + "%" + (u.five_reset > now ? ", resets " + util::fmt_clock(u.five_reset) : "") +
                                                                  "  ·  weekly " + std::to_string((int)std::max(0.0, u.week)) + "%";
    std::string right = out ? "not signed in" : f > 0 ? "full until " + util::fmt_clock(f) : u.five >= 90 ? std::to_string((int)std::max(1.0, 100 - u.five)) + "% left" : u.five >= 0 ? "has room" : "";
    ImGui::PushID(i);
    if (pick("acct", N.account == i, (acc.list[i].name + (i == own ? "  (this chat's account)" : "")).c_str(), out ? "" : sub, right,
             out ? faint : f > 0 ? bad : u.five >= 90 ? warn : ok, W, !out)) {
      N.account = i;
      N.later = full(i) > 0;
    }
    ImGui::PopID();
  }
  double soon = 0;
  int first = n > 1 ? soonest_account(&soon, c) : -1;
  if (n > 1 && first >= 0 &&
      pick("any", N.account < 0, "Whichever account has room first",
           "Right now that's " + acc.list[first].name + (soon > now + 5 ? ", at " + at_text(soon) : std::string()), "", 0, W))
    N.account = -1;
  if (N.account < 0 && first < 0) N.account = own;

  LimitWait w;
  w.fresh = N.fresh, w.go_on = !N.wait, w.any = N.account < 0;
  w.account = w.any ? first : N.account;
  if (w.any) {
    w.at = soon <= now + 5 ? 0 : soon;
  } else {
    head("When");
    double f = full(w.account), r = next_reset(w.account, s);
    if (f > 0) N.later = 1;
    if (r <= 0) N.later = 0;
    if (pick("now", !N.later, "Now", f > 0 ? acc.list[w.account].name + " is full" : c->busy ? "Claude finishes this turn first" : "Right away", "", 0, half, f <= 0)) N.later = 0;
    ImGui::SameLine(0, gap);
    if (pick("later", N.later, r > 0 ? ("At the reset, " + util::fmt_clock(r)).c_str() : "At the reset",
             r > 0 ? "When " + acc.list[w.account].name + " has room again, " + util::fmt_until(r) : "No reset time known", "", 0, half, r > 0)) N.later = 1;
    w.at = N.later ? r : 0;
  }
  head("Then");
  const char* tl[] = {"Claude carries on by itself", "It waits for my message"};
  ui::segmented("then", &N.wait, tl, 2, W);

  ImGui::Dummy(ImVec2(0, S(4)));
  bool same_acct = w.account == own, stay = !w.fresh && same_acct;
  std::string cost;
  auto add = [&](const std::string& t) { cost += (cost.empty() ? "" : " ") + t; };
  if (s && !w.fresh && s->last_ctx > 20000 && (!same_acct || (w.at > 0 ? w.at : now) - s->last_api > 55 * 60))
    add("The first message there reads all " + util::fmt_tokens(s->last_ctx) + " tokens of this chat again, at full price; a fresh chat reads only the handoff.");
  if (s && !w.fresh && !same_acct && account_tied(s))
    add(can_carry(s) ? "Another account can't read Claude's earlier reasoning, so it writes that down here first." : "Another account can't read Claude's earlier reasoning, only what's visible in the chat.");
  if (s && w.fresh && w.at == 0 && s->busy) add(s->perm_mode != "plan" && store.cfg.value("docs_on_fresh", true) && !acc_limited(s->account) ? "Claude finishes this turn and updates the docs first." : "Claude is working here: this turn gets stopped.");
  if (s && w.fresh && !s->bg_live.empty()) add(s->bg_live.size() == 1 ? "Its background job keeps running; the new chat is told when it ends." : std::to_string(s->bg_live.size()) + " background jobs keep running; the new chat is told when they end.");
  ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + W);
  ImGui::PushFont(F.medium, ts * 0.92f);
  ImGui::TextUnformatted(plan_text(c, w).c_str());
  ImGui::PopFont();
  if (!cost.empty()) {
    ImGui::PushFont(F.ui, ts * 0.82f);
    ImGui::PushStyleColor(ImGuiCol_Text, dim);
    ImGui::TextUnformatted(cost.c_str());
    ImGui::PopStyleColor();
    ImGui::PopFont();
  }
  ImGui::PopTextWrapPos();
  bool can_repeat = N.limit && s && !N.wait && (w.any || (same_acct && w.at > 0));
  if (can_repeat) ui::check("Do this at every usage limit in this chat, without asking", &N.always);

  ImGui::Dummy(ImVec2(0, S(4)));
  std::string on = acc.list[std::clamp(w.account, 0, n - 1)].name, at = w.at > 0 ? " at " + util::fmt_clock(w.at) : "";
  std::string go = w.fresh ? IC_FORWARD "  Start fresh" + (same_acct ? "" : " on " + on) + at
                   : !same_acct ? IC_SIGN_IN "  Move to " + on + at
                   : w.at > 0 ? (w.go_on ? IC_CLOCK "  Wait, then carry on here" + at : IC_CLOCK "  Wait here until " + util::fmt_clock(w.at))
                   : N.closed && !s ? std::string(IC_PLAY "  Open the chat") : std::string(IC_PLAY "  Carry on here now");
  bool nothing = s && stay && w.at == 0 && (N.wait || (s->busy && !wrapping.count(s->id)));
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(S(16), S(9)));
  bool yes = ui::button(go.c_str(), ImVec2(0, 0), true, !nothing);
  if (nothing && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ui::tooltip("That's what this chat does already.");
  ImGui::SameLine();
  bool no = ui::ghost_button("Cancel") || ui::esc();
  ImGui::SetItemDefaultFocus();
  ImGui::PopStyleVar(2);
  if (yes || no) ImGui::CloseCurrentPopup();
  ImGui::EndPopup();
  if (!yes) return;
  if (!s && w.fresh && w.at == 0) {
    auto& m = store.session_meta(N.sid);
    HandoffSrc src{N.sid, N.si.cwd, shown.title, w.account, m.model, m.effort, m.handoff, m.handoff_path, nullptr};
    src.wait = !w.go_on;
    continue_from(src);
    return;
  }
  if (!s) s = open_session(N.si);
  if (!s || (stay && w.at == 0 && !w.go_on)) return;
  if (can_repeat && N.always) {
    auto& m = store.session_meta(s->id);
    m.auto_continue = "on";
    m.limit_how = std::string(w.any ? "rotate" : "here") + (w.fresh ? "_fresh" : "");
    save_config();
  }
  choose_next(s, w);
}

void App::draw_limit_card(Session* s, float w) {
  double now = util::now();
  bool limited = s->limited_until > now && !s->limit_dismissed, asked = limit_ask.count(s->id);
  auto it = limit_wait.find(s->id);
  bool planned = it != limit_wait.end();
  if (s->retired || (!limited && !asked && !planned)) return;
  float ts = text_size();
  auto& u = acc.list[std::clamp(s->account, 0, (int)acc.list.size() - 1)].usage;
  std::string me = acc.list[std::clamp(s->account, 0, (int)acc.list.size() - 1)].name;
  ImDrawList* dl = ImGui::GetWindowDrawList();
  ImGui::Dummy(ImVec2(0, S(10)));
  ImVec2 p0 = ImGui::GetCursorScreenPos();
  dl->ChannelsSplit(2);
  dl->ChannelsSetCurrent(1);
  ImGui::SetCursorScreenPos(ImVec2(p0.x + S(16), p0.y + S(14)));
  ImGui::BeginGroup();
  bool weekly = limited ? s->limit_kind == "seven_day" : u.week >= store.cfg.value("wrap_up_week_pct", 98.0);
  std::string kind = weekly ? "weekly" : "5-hour";
  double reset = limited ? s->limited_until : weekly ? u.week_reset : u.five_reset;
  bool wrap = wrapping.count(s->id);
  std::string title = limited ? me + "'s " + kind + " limit is reached"
                      : asked ? me + "'s " + kind + " limit is " + std::to_string((int)(weekly ? u.week : u.five)) + "% used" + (wrap ? ". Claude is wrapping up" : ". Claude has wrapped up")
                              : std::string("Planned");
  ui::text((IC_CLOCK "  " + title).c_str(), F.semi, ts * 0.95f, limited || asked ? warn : accent);
  if (limited || asked) ui::text(("Resets " + at_text(reset)).c_str(), F.ui, ts * 0.82f, dim);
  ImGui::Dummy(ImVec2(0, S(4)));
  ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + w - S(32));
  ImGui::PushFont(F.medium, ts * 0.86f);
  ImGui::PushStyleColor(ImGuiCol_Text, planned && (it->second.chosen || !asked) ? ok : text);
  std::string line = !planned ? std::string("Nothing happens by itself. Choose what should happen next.")
                     : it->second.chosen || !asked ? IC_CHECK "  " + plan_text(s, it->second) : "If you don't choose: " + plan_text(s, it->second);
  ImGui::TextUnformatted(line.c_str());
  ImGui::PopStyleColor();
  ImGui::PopFont();
  ImGui::PopTextWrapPos();
  ImGui::Dummy(ImVec2(0, S(4)));
  bool chosen = planned && (it->second.chosen || !asked);
  double own = next_reset(s->account, s);
  LimitWait here;
  here.account = s->account, here.at = own;
  bool is_here = chosen && !it->second.fresh && it->second.account == s->account && !it->second.any;
  bool open = ui::button(chosen ? IC_PENCIL "  Change…" : IC_LIST "  Choose what happens…", ImVec2(0, 0), !chosen);
  bool stay = false;
  if (!is_here && own > now) {
    ImGui::SameLine(0, S(8));
    stay = ui::button((IC_CLOCK "  Wait, carry on here at " + util::fmt_clock(own)).c_str());
  }
  ImGui::SameLine(0, S(8));
  bool none = ui::ghost_button(chosen ? "Cancel the plan" : "Do nothing");
  if (ImGui::IsItemHovered()) ui::tooltip("Nothing happens by itself. The chat stays as it is.");
  ImGui::EndGroup();
  ImVec2 e = ImGui::GetItemRectMax();
  ImU32 col = limited || asked ? warn : accent;
  dl->ChannelsSetCurrent(0);
  dl->AddRectFilled(p0, ImVec2(p0.x + w, e.y + S(14)), alpha(col, 0.08f), S(12));
  dl->AddRect(p0, ImVec2(p0.x + w, e.y + S(14)), alpha(col, 0.35f), S(12));
  dl->ChannelsMerge();
  ImGui::SetCursorScreenPos(ImVec2(p0.x, e.y + S(14)));
  ImGui::Dummy(ImVec2(w, 0));
  if (open) {
    if (chosen) ask_next(s, it->second.fresh, it->second.any ? -1 : it->second.account, it->second.at > 0, limited || asked, !it->second.go_on);
    else ask_next(s, false, s->account, own > now, true, false);
  }
  if (stay) choose_next(s, here);
  if (none) {
    drop_plan(s);
    limit_ask.erase(s->id);
    s->limit_dismissed = true;
  }
}
