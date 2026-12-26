#include <algorithm>
#include <map>
#include <set>

#include "app.h"

using namespace theme;
std::string tool_line(const std::string& name, const json& in);
std::vector<std::string> wrap_lines(std::string s, ImFont* f, float size, float w, int lines);
std::string ago_text(double t);
void open_as_account(const Account& a, const std::string& url);

namespace {
std::string str(const json& c, const char* k) {
  if (!c.is_object()) return "";
  auto it = c.find(k);
  return it != c.end() && it->is_string() ? it->get<std::string>() : "";
}

std::string kilo(double n) { return std::to_string((int)std::lround(n / 1000)) + "k"; }
std::string count(size_t n, const char* one, const char* many) { return std::to_string(n) + " " + (n == 1 ? one : many); }

std::string last_answer(Session* s) {
  for (auto it = s->items.rbegin(); it != s->items.rend(); ++it) {
    if (it->kind == ItemKind::User) break;
    if (it->kind != ItemKind::Text || util::trim(it->text).empty()) continue;
    std::string t = it->text.substr(0, 700), out;
    for (char c : t)
      if (c != '*' && c != '`' && c != '#') out += c;
    return util::trim(out);
  }
  return "";
}

std::string when_text(double t) { return t - util::now() < 20 * 3600 ? util::fmt_clock(t) : util::fmt_date(t, "%a %H:%M"); }
}  // namespace

std::string chat_doing(Session* s) {
  for (auto t = s->tools.rbegin(); t != s->tools.rend() && t - s->tools.rbegin() < 60; ++t)
    if (!t->has_result && t->parent.empty() && t->t_end <= 0) {
      if (t->name == "Bash") {
        std::string d = str(t->input, "description");
        return d.empty() ? "Runs " + util::first_line(str(t->input, "command"), 90) : d;
      }
      return tool_line(t->name, t->input);
    }
  if (s->status.empty() || s->status == "requesting") return "Thinking";
  std::string st = s->status;
  st[0] = (char)toupper((unsigned char)st[0]);
  return st;
}

void App::draw_today(float W, float H) {
  float ts = text_size(), gap = S(12);
  double now = util::now();
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(20), S(14)));
  ImGui::BeginChild("##today", ImVec2(W, H), ImGuiChildFlags_AlwaysUseWindowPadding);
  ImGui::PopStyleVar();
  ui::vscroll_only();
  float full = std::min(ImGui::GetContentRegionAvail().x, S(1700)), bottom = ImGui::GetCursorPosY() + ImGui::GetContentRegionAvail().y - S(2);
  float left = std::max(ImGui::GetCursorPosX(), (W - full) * 0.5f);
  std::function<void()> act;
  auto open = [&](Session* s) { act = [this, id = s->id] { if (Session* x = find(id)) select(x); }; };

  std::vector<Session*> need, fin, work, rest;
  size_t jobs = 0;
  for (auto& up : sessions) {
    Session* s = up.get();
    if (!s->retired) jobs += s->bg_live.size();
    bool ask = false;
    if (auto a = limit_ask.find(s->id); a != limit_ask.end()) ask = a->second.until > now && !limit_wait.count(s->id);
    if (!s->perms.empty() || !s->fatal.empty() || (ask && !s->busy)) need.push_back(s);
    else if (s->busy) work.push_back(s);
    else if (s->unread > 0 && !s->retired) fin.push_back(s);
    else rest.push_back(s);
  }

  std::string head = !need.empty() ? count(need.size(), "chat needs you", "chats need you")
                     : !fin.empty() ? count(fin.size(), "chat has finished", "chats have finished")
                     : !work.empty() ? count(work.size(), "chat is working", "chats are working") : "Nothing is running";
  std::string sub = util::fmt_date(now, "%A, %B %d");
  if (!work.empty() && (!need.empty() || !fin.empty())) sub += "  ·  " + std::to_string(work.size()) + " working";
  if (need.empty() && (!work.empty() || !fin.empty())) sub += "  ·  nothing needs you";
  if (jobs) sub += "  ·  " + count(jobs, "background job", "background jobs");
  bool board_on = feat("ft_board");
  ImGui::SetCursorPosX(left);
  {
    ImVec2 p = ImGui::GetCursorScreenPos(), c = ImGui::GetCursorPos();
    float hh = ts * 2.9f, fh = ImGui::GetFrameHeight();
    float bw = ui::text_w(IC_PLUS "  New task", F.medium, ts) + S(28), bw2 = ui::text_w(IC_PLUS "  New chat", F.medium, ts) + S(28);
    bool room = full > S(560);
    float x = left + full - S(30) - (room ? bw2 + S(6) + (board_on ? bw + S(8) : 0) : 0);
    auto* dl = ImGui::GetWindowDrawList();
    float hw = std::max(ui::text_w(head.c_str(), F.bold, ts * 1.55f), ui::text_w(sub.c_str(), F.ui, ts * 0.86f)), sw = draw_streak_week(p, 0);
    if (x - left - sw - S(24) > hw + S(24)) {
      draw_streak_week(ImVec2(p.x + (x - left) - sw - S(24), p.y), hh);
      ImGui::SetCursorPos(c);
    } else if (Streak k = streak(); k.days > 0) sub += "  ·  " + std::to_string(k.days) + "-day streak";
    ui::dtext(dl, ImVec2(p.x, p.y + ts * 0.85f), head.c_str(), F.bold, ts * 1.55f, need.empty() ? text : accent, x - left - S(12));
    ui::dtext(dl, ImVec2(p.x, p.y + ts * 2.2f), sub.c_str(), F.ui, ts * 0.86f, dim, x - left - S(12));
    ImGui::SetCursorPos(ImVec2(x, c.y + (hh - fh) * 0.5f));
    if (room) {
      if (board_on) {
        if (ui::button(IC_PLUS "  New task", ImVec2(bw, 0))) act = [this] { view = View::Board, board_edit("", project); };
        ImGui::SameLine(0, S(8));
      }
      if (ui::button(IC_PLUS "  New chat", ImVec2(bw2, 0), true)) act = [this] { new_session(project); };
      if (ImGui::IsItemHovered()) ui::tooltip(("In " + project_label(project)).c_str());
      ImGui::SameLine(0, S(6));
    }
    if (ui::icon_button("tset", IC_GEAR, "Options", false, ts * 0.9f)) ImGui::OpenPopup("##topts");
    if (ImGui::BeginPopup("##topts")) {
      bool au = store.cfg.value("today_auto", true);
      if (ui::check("Open on the first launch of the day", &au)) store.cfg["today_auto"] = au, save_config();
      ImGui::EndPopup();
    }
    ImGui::SetCursorPos(ImVec2(left, c.y + hh + S(8)));
  }

  {
    int n = (int)acc.list.size(), cols = std::clamp((int)((full + gap) / (S(236) + gap)), 1, std::max(1, n));
    float cw = (full - gap * (cols - 1)) / cols, ch = S(20) + ts * 5.1f, fs = ts * 0.8f, y0 = ImGui::GetCursorPosY();
    for (int i = 0; i < n; i++) {
      auto& a = acc.list[i];
      auto& u = a.usage;
      ImGui::PushID(i);
      ImGui::SetCursorPos(ImVec2(left + (i % cols) * (cw + gap), y0 + (i / cols) * (ch + gap)));
      ImVec2 p = ImGui::GetCursorScreenPos(), e(p.x + cw, p.y + ch);
      auto* dl = ImGui::GetWindowDrawList();
      ImGui::SetNextItemAllowOverlap();
      if (ImGui::InvisibleButton("acc", ImVec2(cw, ch))) act = [this] { view = View::Usage; };
      bool hov = ImGui::IsItemHovered();
      if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
      dl->AddRectFilled(p, e, hov ? raised : panel, S(12));
      dl->AddRect(p, e, border, S(12), 0, S(1));
      float x = p.x + S(13), r = e.x - S(13), t = ts * 1.5f, cy = p.y + S(10) + t * 0.5f;
      ui::account_tile(dl, ImVec2(x, cy - t * 0.5f), t, a);
      float nx = x + t + S(9);
      size_t on = 0;
      for (auto* s : work) on += s->account == i;
      std::string st = on ? std::to_string(on) + " working" : i == acc.active && multi() ? "for new chats" : "";
      float nw = std::min(ui::text_w(a.name.c_str(), F.semi, ts * 0.96f), r - nx);
      ui::dtext(dl, ImVec2(nx, cy), a.name.c_str(), F.semi, ts * 0.96f, text, r - nx);
      if (!st.empty() && r - nx - nw > S(60)) ui::dtext(dl, ImVec2(nx + nw + S(9), cy), st.c_str(), F.ui, fs, on ? accent : faint, r - nx - nw - S(9));
      r = e.x - S(13);
      float y = p.y + S(12) + t;
      if (u.known && !u.logged_in) {
        ui::dtext(dl, ImVec2(x, y + ts * 1.5f), "Not logged in", F.ui, ts * 0.86f, warn);
        float w = S(86);
        ImGui::SetCursorScreenPos(ImVec2(r - w, y + ts * 1.5f - ImGui::GetFrameHeight() * 0.5f));
        if (ui::button("Log in", ImVec2(w, 0))) act = [this, i] { acc.login(i); };
      } else if (u.five < 0 && u.week < 0) {
        ui::dtext(dl, ImVec2(x, y + ts * 1.5f), u.fetching ? "Checking" : "Not checked yet", F.ui, ts * 0.86f, faint);
      } else {
        double eta = forecast_eta(i);
        float mg = S(18), mw = (r - x - mg) * 0.5f;
        auto meter = [&](float mx, const char* name, double used, double reset, double out) {
          if (reset > 0 && reset <= now) used = 0;
          used = std::clamp(used, 0.0, 100.0);
          ImU32 c = usage_color(used);
          std::string pc = std::to_string((int)std::round(used)) + "%", re = out > 0 ? "runs out at " + when_text(out) : reset > now ? "resets " + when_text(reset) : "";
          if (mw > S(74)) ui::dtext(dl, ImVec2(mx, y + ts * 0.75f), name, F.ui, fs, dim);
          ui::dtext(dl, ImVec2(mx + mw - ui::text_w(pc.c_str(), F.bold, ts * 0.95f), y + ts * 0.72f), pc.c_str(), F.bold, ts * 0.95f, c);
          float by = y + ts * 1.62f, bh = S(3);
          dl->AddRectFilled(ImVec2(mx, by - bh), ImVec2(mx + mw, by + bh), alpha(text, 0.08f), bh);
          if (used > 0) dl->AddRectFilled(ImVec2(mx, by - bh), ImVec2(mx + std::max(bh * 2, mw * (float)used / 100), by + bh), c, bh);
          ui::dtext(dl, ImVec2(mx, y + ts * 2.55f), re.c_str(), F.ui, ts * 0.76f, out > 0 ? warn : faint, mw);
        };
        meter(x, "5 hours", u.five, u.five_reset, eta);
        meter(x + mw + mg, "Week", u.week, u.week_reset, 0);
        if (hov && ImGui::IsMouseHoveringRect(p, e)) {
          if (auto sp = space_plan.find(i); store.cfg.value("space_resets", false) && sp != space_plan.end() && sp->second > now + 60)
            ui::tooltip(("CCDesk starts the next 5 hours at " + when_text(sp->second) + " by itself.").c_str());
        }
      }
      ImGui::PopID();
    }
    ImGui::SetCursorPos(ImVec2(left, y0 + ((n + cols - 1) / cols) * (ch + gap)));
    ImGui::Dummy(ImVec2(0, 0));
    ImGui::SetCursorPos(ImVec2(left, y0 + ((n + cols - 1) / cols) * (ch + gap)));
  }

  float top = ImGui::GetCursorPosY(), R = bottom - top;
  bool wide = full > S(700);
  float third = wide ? (full - gap * 2) / 3 : full, lw = wide ? third * 2 + gap : full;
  float head_h = ts * 1.4f + S(20), pad = S(8), sp = S(4), row1 = ts * 2.05f, row2 = ts * 3.0f;

  struct Line {
    std::string t;
    ImFont* f;
    float size;
    ImU32 col;
  };
  struct Item {
    Session* s;
    int kind;
    std::string title, right, go;
    ImU32 col;
    std::vector<Line> lines;
    float done = -1, h = 0;
    bool allow = false;
  };
  std::vector<Item> items;
  float tw = lw - pad * 2 - S(20) - ts * 1.9f - S(24);
  auto name_of = [](Session* s) { return s->title.empty() ? std::string("Untitled") : s->title; };
  auto lines = [&](Item& it, const std::string& t, ImFont* f, float size, ImU32 col, int n) {
    auto l = wrap_lines(t, f, size, tw, n);
    for (auto& x : l) it.lines.push_back({x, f, size, col});
    return !l.empty() && !util::ends_with(l.back(), "…");
  };
  for (Session* s : need) {
    Item it{s, 0, name_of(s), "", "Open", accent};
    std::string what;
    bool cmd = false;
    if (!s->perms.empty()) {
      auto& p = s->perms.front();
      if (p.tool == "AskUserQuestion") {
        it.right = "asks you something", it.go = "Answer";
        if (p.input.contains("questions") && p.input["questions"].is_array() && !p.input["questions"].empty()) what = str(p.input["questions"][0], "question");
      } else if (p.tool == "ExitPlanMode") it.right = "has a plan for you", what = util::first_line(str(p.input, "plan"), 200), it.go = "Read the plan";
      else if (p.tool == "Bash") it.right = "wants to run a command", what = str(p.input, "command"), cmd = true;
      else it.right = "wants to use " + p.tool, what = !str(p.input, "file_path").empty() ? util::tilde(str(p.input, "file_path")) : !p.title.empty() ? p.title : p.description, it.go = "Look";
    } else if (!s->fatal.empty()) it.right = "stopped", what = s->fatal;
    else it.right = "at a usage limit", what = multi() ? "Choose where this chat carries on: here after the reset, or on another account." : "Choose what this chat does after the reset.", it.go = "Choose";
    bool all = lines(it, what, cmd ? F.mono : F.ui, ts * 0.84f, dim, 3);
    it.allow = cmd && all && what.size() < 380 && what.find('\n') == std::string::npos;
    items.push_back(std::move(it));
  }
  for (Session* s : fin) {
    Item it{s, 1, name_of(s), "finished " + ago_text(s->last_busy_at > 0 ? s->last_busy_at : s->last_event), "", ok};
    lines(it, last_answer(s), F.ui, ts * 0.84f, dim, 2);
    items.push_back(std::move(it));
  }
  for (Session* s : work) {
    Item it{s, 2, name_of(s), util::fmt_duration(now - s->busy_since), "", project_color(s->cwd)};
    lines(it, chat_doing(s), F.ui, ts * 0.86f, mix(text, dim, 0.3f), 1);
    std::string meta;
    if (auto td = todos(s); !td.empty()) {
      size_t done = 0;
      for (auto& x : td) done += x.second == "completed";
      it.done = (float)done / td.size();
      meta = std::to_string(done) + " of " + std::to_string(td.size()) + " done  ·  ";
    }
    size_t helpers = 0;
    for (auto& [id, t] : s->tasks) helpers += t.running() && !t.agent.empty();
    meta += project_label(s->cwd) + (multi() ? "  ·  " + acc.list[std::clamp(s->account, 0, (int)acc.list.size() - 1)].name : "");
    if (s->last_ctx > 0) meta += "  ·  " + kilo(s->last_ctx) + " context";
    if (helpers) meta += "  ·  " + count(helpers, "helper", "helpers");
    if (!s->goal.empty()) meta += "  ·  goal: " + util::ellipsize(s->goal, 40);
    if (!s->loop.empty()) meta += "  ·  loop";
    if (auto& m = store.session_meta(s->id); m.overnight_until > now) meta += "  ·  overnight until " + util::fmt_clock(m.overnight_until);
    lines(it, meta, F.ui, ts * 0.78f, faint, 1);
    items.push_back(std::move(it));
  }
  for (auto& up : sessions)
    if (Session* s = up.get(); !s->retired)
      for (auto& [id, what] : s->bg_live) {
        auto t = s->tasks.find(id);
        Item it{s, 3, what, t != s->tasks.end() && t->second.t0 > 0 ? util::fmt_duration(now - t->second.t0) : "", "", dim};
        lines(it, "In the background of " + name_of(s), F.ui, ts * 0.78f, faint, 1);
        items.push_back(std::move(it));
      }
  float now_need = head_h + pad;
  for (auto& it : items) {
    it.h = S(16) + ts * 1.25f;
    for (auto& l : it.lines) it.h += l.size * 1.32f;
    if (it.done >= 0) it.h += S(10);
    if (it.kind == 0) it.h += ImGui::GetFrameHeight() + S(6);
    now_need += it.h + sp;
  }
  if (items.empty()) now_need += row2 + S(6);

  struct Proj {
    const ProjectInfo* p;
    int need = 0, work = 0, open = 0;
  };
  std::vector<Proj> ps;
  for (auto& p : store.projects) {
    if (!p.exists) continue;
    Proj x{&p};
    for (auto* s : need) x.need += s->cwd == p.path;
    for (auto* s : work) x.work += s->cwd == p.path;
    for (auto& s : sessions) x.open += s->cwd == p.path && !s->retired;
    if (x.open || now - p.last_used < 60 * 86400) ps.push_back(x);
  }
  std::stable_sort(ps.begin(), ps.end(), [](auto& a, auto& b) {
    auto k = [](const Proj& x) { return x.need ? 2 : x.work ? 1 : 0; };
    return k(a) != k(b) ? k(a) > k(b) : a.p->last_used > b.p->last_used;
  });
  static std::map<std::string, std::pair<double, std::vector<std::string>>> log;
  static int inflight = 0;
  for (size_t i = 0; i < ps.size() && i < 12; i++) {
    const std::string& path = ps[i].p->path;
    if (!util::is_dir(path + "/.git")) continue;
    if (auto& gi = git_info[path]; !gi.loading && now - gi.checked > 120 && inflight < 3) refresh_git(path);
    auto it = log.find(path);
    if ((it != log.end() && now - it->second.first < 300) || inflight >= 3) continue;
    log[path].first = now;
    inflight++;
    run_cmd({"git", "log", "--since=24.hours", "--format=%s", "-n", "30"}, path, [path](int code, const std::string& out, const std::string&) {
      inflight--;
      auto& v = log[path].second;
      v.clear();
      if (code == 0)
        for (auto& l : util::split(util::trim(out), '\n'))
          if (!util::trim(l).empty()) v.push_back(util::trim(l));
    });
  }
  float proj_need = head_h + pad + ps.size() * (row2 + sp) + (ps.empty() ? row1 : 0);

  std::vector<const json*> tasks[3];
  if (board_on)
    for (auto& c : board())
      if (int k = std::clamp(c.value("col", 0), 0, 2); k < 2 || now - c.value("at", 0.0) < 86400) tasks[k == 1 ? 0 : k == 0 ? 1 : 2].push_back(&c);
  size_t nt = tasks[0].size() + tasks[1].size() + tasks[2].size();
  float task_need = head_h + pad + std::max<size_t>(nt, 1) * (row1 + sp);

  // one project per frame, so reading many doesn't stall
  static std::vector<SessionInfo> past, found;
  static size_t at = 0;
  static double past_at = -1e9;
  if (ImGui::GetTime() - past_at > 20) {
    if (at < store.projects.size()) {
      auto& p = store.projects[at++];
      if (p.exists && now - p.last_used < 14 * 86400)
        for (auto& si : store.sessions_for(p.path))
          if (now - si.mtime < 14 * 86400) found.push_back(si);
    } else {
      std::sort(found.begin(), found.end(), [](auto& a, auto& b) { return a.mtime > b.mtime; });
      if (found.size() > 60) found.resize(60);
      past = std::move(found), found.clear(), at = 0, past_at = ImGui::GetTime();
    }
  }
  std::vector<const SessionInfo*> again;
  for (auto& si : past) {
    auto m = store.meta.find(si.id);
    if (find(si.id) || (m != store.meta.end() && m->second.archived) || (si.title.empty() && si.first_prompt.empty())) continue;
    again.push_back(&si);
    if (again.size() >= 40) break;
  }
  float rest_need = head_h + pad + std::max<size_t>(rest.size(), 1) * (row1 + sp), again_need = head_h + pad + std::max<size_t>(again.size(), 1) * (row1 + sp);

  auto share = [&](float a, float b, float all, float most) {
    all -= gap;
    float lo = std::min(b, all * (1 - most));
    return std::clamp(a, std::min(S(96), all * 0.5f), std::max(S(96), all - lo));
  };
  bool rests = !rest.empty(), pasts = !again.empty() || !rests;
  bool fits = wide && R >= S(330);
  float all = fits ? R : std::max(R, S(420));
  float h1 = share(now_need, std::max(rests ? rest_need : 0.0f, pasts ? again_need : 0.0f), all, 0.62f), h2 = all - gap - h1;
  float h3 = board_on ? share(proj_need, task_need, all, 0.62f) : all, h4 = all - gap - h3;
  if (board_on && task_need < h4) h3 = std::min(all - gap - task_need, std::max(h3, proj_need)), h4 = all - gap - h3;

  auto panel_begin = [&](const char* id, const char* icon, ImU32 col, const char* name, float x, float y, float w, float h) {
    ImGui::SetCursorPos(ImVec2(x, y));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, panel);
    ImGui::PushStyleColor(ImGuiCol_Border, border);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, S(12));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad, S(10)));
    ImGui::BeginChild(id, ImVec2(w, h), ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
    ImVec2 p = ImGui::GetCursorScreenPos();
    auto* dl = ImGui::GetWindowDrawList();
    ui::dtext(dl, ImVec2(p.x + S(8), p.y + ts * 0.7f), icon, F.ui, ts * 0.86f, col);
    ui::dtext(dl, ImVec2(p.x + S(8) + ts * 1.5f, p.y + ts * 0.7f), name, F.semi, ts * 0.96f, text);
    ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + ts * 1.4f + S(8)));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(S(8), sp));
    ImGui::BeginChild("##list");
    ui::vscroll_only();
  };
  auto panel_end = [&] {
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::EndChild();
  };
  auto none = [&](const char* s) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    ui::dtext(ImGui::GetWindowDrawList(), ImVec2(p.x + S(8), p.y + row1 * 0.5f), s, F.ui, ts * 0.86f, faint, ImGui::GetContentRegionAvail().x - S(10));
    ImGui::Dummy(ImVec2(0, row1));
  };
  auto over = [&](const char* id, const char* icon, const char* tip) {
    ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    float s = ImGui::GetFrameHeight();
    ImGui::SetCursorScreenPos(ImVec2(b.x - s - S(4), (a.y + b.y - s) * 0.5f));
    bool hit = ui::icon_button(id, icon, tip, false, ts * 0.78f);
    ImGui::SetCursorScreenPos(a);  // end on an item, else ImGui reports an error at some scales
    ImGui::Dummy(ImVec2(b.x - a.x, b.y - a.y));
    return hit;
  };
  float x3 = wide ? left + lw + gap : left;

  panel_begin("##now", IC_BOLT, accent, "Right now", left, top, lw, h1);
  float iw = ImGui::GetContentRegionAvail().x;
  if (items.empty()) {
    if (ui::row("none", "No chat is working", {.icon = IC_CHECK, .col = ok, .sub = "Start a new one, or pick one up below.", .w = iw, .h = row2})) act = [this] { new_session(project); };
  }
  int k = 0;
  for (auto& it : items) {
    Session* s = it.s;
    ImGui::PushID(k++);
    ImVec2 p = ImGui::GetCursorScreenPos(), e(p.x + iw, p.y + it.h);
    ImGui::SetNextItemAllowOverlap();
    if (ImGui::InvisibleButton("item", ImVec2(iw, it.h))) open(s);
    bool hov = ImGui::IsItemHovered();
    if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    auto* dl = ImGui::GetWindowDrawList();
    if (it.kind == 0) dl->AddRectFilled(p, e, alpha(accent, hov ? 0.16f : 0.1f), S(9)), dl->AddRect(p, e, alpha(accent, 0.4f), S(9), 0, S(1));
    else dl->AddRectFilled(p, e, hov ? alpha(hover, 0.75f) : alpha(text, 0.025f), S(9));
    float t = ts * 1.9f, x = p.x + S(9), tx = x + t + S(11), y = p.y + S(8);
    if (it.kind == 2) {
      ui::busy_tile(dl, ImVec2(x, y), t, it.col);
    } else ui::tile_at(dl, ImVec2(x, y), t, it.kind == 0 ? IC_BELL : it.kind == 1 ? IC_CHECK : IC_HOURGLASS, it.col);
    float r = e.x - S(12), cy = y + ts * 0.6f;
    if (it.kind == 1 || it.kind == 2) {
      float b = ImGui::GetFrameHeight();
      ImGui::SetCursorScreenPos(ImVec2(e.x - b - S(5), cy - b * 0.5f));
      if (it.kind == 1) {
        if (ui::icon_button("seen", IC_CHECK, "Mark as read", false, ts * 0.8f)) act = [this, id = s->id] { if (Session* z = find(id)) z->unread = 0; };
      } else if (ui::icon_button("stop", IC_STOP, "Stop", false, ts * 0.8f)) act = [this, id = s->id] { if (Session* z = find(id)) z->interrupt(); };
      r = e.x - b - S(10);
    }
    float rw = ui::text_w(it.right.c_str(), F.ui, ts * 0.8f);
    if (r - tx - rw > S(120)) ui::dtext(dl, ImVec2(r - rw, cy), it.right.c_str(), F.ui, ts * 0.8f, it.kind == 0 ? accent : it.kind == 1 ? ok : dim), r -= rw + S(12);
    ui::dtext(dl, ImVec2(tx, cy), it.title.c_str(), it.kind == 3 ? F.medium : F.semi, ts * 0.94f, text, r - tx);
    y += ts * 1.25f;
    for (size_t i = 0; i < it.lines.size(); i++) {
      auto& l = it.lines[i];
      if (it.done >= 0 && i + 1 == it.lines.size()) {
        float by = y + S(5), bx = e.x - S(14), bh = S(2.5f);
        dl->AddRectFilled(ImVec2(tx, by - bh), ImVec2(bx, by + bh), alpha(text, 0.08f), bh);
        if (it.done > 0) dl->AddRectFilled(ImVec2(tx, by - bh), ImVec2(tx + (bx - tx) * it.done, by + bh), ok, bh);
        y += S(10);
      }
      ui::dtext(dl, ImVec2(tx, y + l.size * 0.62f), l.t.c_str(), l.f, l.size, l.col, e.x - S(12) - tx);
      y += l.size * 1.32f;
    }
    if (it.kind == 0) {
      ImGui::SetCursorScreenPos(ImVec2(tx, y + S(4)));
      if (it.allow) {
        std::string rq = s->perms.front().req_id;
        auto answer = [this, id = s->id, rq](bool yes) { if (Session* z = find(id); z && !z->perms.empty() && z->perms.front().req_id == rq) z->answer_perm(0, yes); };
        if (ui::button(IC_CHECK "  Allow", ImVec2(0, 0), true)) act = [answer] { answer(true); };
        ImGui::SameLine();
        if (ui::button("Deny")) act = [answer] { answer(false); };
        ImGui::SameLine();
        if (ui::ghost_button("Open chat")) open(s);
      } else if (ui::button(it.go.c_str(), ImVec2(0, 0), true)) open(s);
    }
    ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + it.h));
    ImGui::Dummy(ImVec2(0, 0));
    ImGui::PopID();
  }
  panel_end();

  float y2 = wide ? top : top + h1 + gap;
  panel_begin("##projects", IC_FOLDER, ui::tint(0), "Projects", x3, y2, third, h3);
  iw = ImGui::GetContentRegionAvail().x;
  if (ps.empty()) none("No projects yet.");
  for (auto& x : ps) {
    const std::string& path = x.p->path;
    ImGui::PushID(path.c_str());
    auto& gi = git_info[path];
    auto lg = log.find(path);
    size_t nc = lg == log.end() ? 0 : lg->second.second.size();
    std::string last = gi.is_repo ? gi.last : "", when;
    if (auto sp1 = last.find(' '); sp1 != std::string::npos) last = last.substr(sp1 + 1);
    if (auto br = last.rfind(" ("); br != std::string::npos && last.back() == ')') when = last.substr(br + 2, last.size() - br - 3), last = last.substr(0, br);
    std::string state = x.need ? std::to_string(x.need) + (x.need == 1 ? " needs you" : " need you") : x.work ? std::to_string(x.work) + " working" : x.open ? std::to_string(x.open) + " open" : "";
    std::string low = nc ? (nc >= 30 ? "30+" : std::to_string(nc)) + (nc == 1 ? " new commit" : " new commits") : gi.files.empty() ? "" : count(gi.files.size(), "changed file", "changed files");
    std::string line = !last.empty() ? last : x.p->last_used > 0 ? "Used " + ago_text(x.p->last_used) : util::tilde(path);
    float fs = ts * 0.78f, b = ImGui::GetFrameHeight() + S(2), keep = std::max(ui::text_w(state.c_str(), F.medium, fs), ui::text_w(low.c_str(), F.ui, fs)) + b;
    std::string label = project_label(path);
    if (ui::row("p", label.c_str(), {.icon = IC_FOLDER, .col = project_color(path), .sub = line.c_str(), .w = iw, .h = row2, .keep = keep})) act = [this, path] { set_project(path), view = View::Projects; };
    if (ImGui::IsItemHovered()) {
      std::string tip = util::tilde(path);
      if (gi.is_repo) tip += "\nBranch " + gi.branch + (when.empty() ? "" : ", last commit " + when);
      if (!gi.files.empty()) tip += "\n" + count(gi.files.size(), "changed file", "changed files") + ", not committed yet";
      if (gi.ahead) tip += "\n" + count(gi.ahead, "commit", "commits") + " not pushed yet";
      for (size_t i = 0; i < nc && i < 10; i++) tip += (i ? "\n" : "\n\nLast 24 hours:\n") + util::ellipsize(lg->second.second[i], 90);
      ui::tooltip(tip.c_str());
    }
    ImVec2 a = ImGui::GetItemRectMin(), z = ImGui::GetItemRectMax();
    auto* dl = ImGui::GetWindowDrawList();
    float rx = z.x - b - S(4), cy = (a.y + z.y) * 0.5f;
    ui::dtext(dl, ImVec2(rx - ui::text_w(state.c_str(), F.medium, fs), cy - ts * 0.58f), state.c_str(), F.medium, fs, x.need || x.work ? accent : dim);
    ui::dtext(dl, ImVec2(rx - ui::text_w(low.c_str(), F.ui, fs), cy + ts * 0.62f), low.c_str(), F.ui, fs, nc ? ok : faint);
    if (over("new", IC_PLUS, "New chat in this project")) act = [this, path] { new_session(path); };
    ImGui::PopID();
  }
  panel_end();

  float y3 = wide ? top + h1 + gap : y2 + h3 + gap, half = wide && rests && pasts ? third : lw;
  if (rests) panel_begin("##rest", IC_COMMENTS, ui::tint(3), "Other open chats", left, y3, half, h2);
  iw = ImGui::GetContentRegionAvail().x;
  for (Session* s : rest) {
    std::string st = s->last_event > 0 ? ago_text(s->last_event) : "";
    ImU32 c = faint;
    auto w = limit_wait.find(s->id);
    if (s->retired) st = s->retired_to.empty() ? "writing its handoff" : "handed over";
    else if (w != limit_wait.end() && w->second.at > now) st = "carries on " + when_text(w->second.at), c = warn;
    else if (s->limited_until > now) st = "limit until " + when_text(s->limited_until), c = warn;
    else if (!s->bg_live.empty()) st = "background job";
    else if (!s->loop.empty()) st = "loop";
    else if (auto& m = store.session_meta(s->id); m.overnight_until > now) st = "overnight until " + util::fmt_clock(m.overnight_until), c = accent;
    std::string t = name_of(s);
    if (ui::row(s->id.c_str(), t.c_str(), {.icon = IC_COMMENT, .col = project_color(s->cwd), .tile = false, .right = st.c_str(), .right_col = c, .w = iw, .h = row1})) open(s);
    if (ImGui::IsItemHovered()) ui::tooltip((t + "\n" + project_label(s->cwd)).c_str());
  }
  if (rests) panel_end();

  float y5 = wide || !rests || !pasts ? y3 : y3 + h2 + gap;
  if (pasts) panel_begin("##past", IC_HISTORY, ui::tint(2), "Pick up again", wide && rests ? left + third + gap : left, y5, half, h2);
  iw = ImGui::GetContentRegionAvail().x;
  if (again.empty() && pasts) none(past_at < 0 ? "Looking" : "No closed chats from the last two weeks.");
  for (auto* si : again) {
    std::string t = si->title.empty() ? util::first_line(si->first_prompt, 120) : si->title, st = (rests ? "" : project_label(si->cwd) + "  ·  ") + ago_text(si->mtime);
    if (ui::row(si->id.c_str(), t.c_str(), {.icon = IC_COMMENT, .col = project_color(si->cwd), .tile = false, .right = st.c_str(), .w = iw, .h = row1})) act = [this, x = *si] { open_session(x); };
    if (ImGui::IsItemHovered()) ui::tooltip((t + "\n" + project_label(si->cwd)).c_str());
  }
  if (pasts) panel_end();

  float end = wide ? top + all : y5 + h2;
  if (board_on) {
    float y4 = wide ? top + h3 + gap : y5 + h2 + gap;
    panel_begin("##tasks", IC_COLUMNS, ui::tint(1), "Tasks", x3, y4, third, h4);
    iw = ImGui::GetContentRegionAvail().x;
    if (!nt) none("No tasks on the board.");
    for (int g = 0; g < 3; g++)
      for (auto* c : tasks[g]) {
        std::string id = str(*c, "id"), t = str(*c, "title"), right;
        ImU32 rc = faint, col = project_color(str(*c, "project"));
        if (g == 0) {
          auto [st, sc] = board_status(*c);
          right = st.empty() ? "in progress" : st, rc = sc ? sc : faint;
        } else if (g == 2) right = "done " + ago_text(c->value("at", 0.0)), col = ok;
        ImGui::PushID(id.c_str());
        if (ui::row("t", t.c_str(), {.icon = g == 0 ? IC_SPINNER : g == 1 ? IC_CIRCLE : IC_CHECK, .col = col, .tile = false, .right = right.c_str(), .right_col = rc, .w = iw, .h = row1, .keep = g == 1 ? ImGui::GetFrameHeight() : 0})) {
          if (g == 1) act = [this, id] { view = View::Board, board_edit(id, ""); };
          else act = [this, id, chat = g == 0 && !str(*c, "sid").empty()] { chat ? board_open(id) : void(view = View::Board); };
        }
        if (ImGui::IsItemHovered()) ui::tooltip((t + "\n" + project_label(str(*c, "project"))).c_str());
        if (g == 1 && over("go", IC_PLAY, "Start this task")) act = [this, id] { board_start(id); };
        ImGui::PopID();
      }
    ImGui::EndChild();
    float b = ImGui::GetFrameHeight();
    ImGui::SetCursorPos(ImVec2(third - pad - b, S(10) + ts * 0.7f - b * 0.5f));
    if (ui::icon_button("board", IC_EXTERNAL, "Open the task board", false, ts * 0.8f)) act = [this] { view = View::Board; };
    ImGui::PopStyleVar();
    ImGui::EndChild();
    if (!wide) end = y4 + h4;
  }
  ImGui::SetCursorPos(ImVec2(left, end));
  ImGui::Dummy(ImVec2(0, 0));
  ImGui::EndChild();
  if (act) act();
}
