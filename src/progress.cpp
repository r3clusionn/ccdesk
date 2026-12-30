#include <algorithm>
#include <regex>
#include <unordered_map>

#include "app.h"
#include "settings_ui.h"
#include "imgui_stdlib.h"
#include "markdown.h"

using namespace theme;

namespace {
struct ProgFile {
  std::string path;
  int edits = 0;
  bool created = false;
  int add = -2, del = 0;
};
struct ProgTest {
  std::string label, cmd, summary;
  bool ok = true, running = false;
  double t = 0;
  int runs = 0;
};
struct Progress {
  std::vector<std::tuple<std::string, std::string>> todos;
  std::vector<ProgFile> files;
  std::vector<ProgTest> tests;
  std::string activity;
  int turns = 0, tools = 0;
  double updated = 0;
};
std::map<std::string, Progress> g_snap;

const std::regex& test_rx() {
  static const std::regex rx(
      R"((^|[\s;&|/(])(pytest|ctest|unittest|jest|vitest|gradlew|gradle|ninja|make|cargo|go\s+(test|build|vet)|npm\s+(run\s+)?(test|build|check)|pnpm\s+(test|build)|meson\s+(test|compile)|tsc|mvn|javac|g\+\+|clang\+\+|ruff|mypy|selftest|CCDESK_SELFTEST|test\.sh|run_tests|\./test|python3?\s+-m\s+(pytest|unittest)|adb\s+install|installDebug|assembleDebug)\b)");
  return rx;
}
bool cad_check_tool(const std::string& n) {
  return n.find("build123d") != std::string::npos &&
         (n.find("validate") != std::string::npos || n.find("health_check") != std::string::npos ||
          n.find("analyze_printability") != std::string::npos || n.find("design_audit") != std::string::npos ||
          n.find("lint_drawing") != std::string::npos || n.find("measure") != std::string::npos ||
          n.find("compare") != std::string::npos);
}
std::string summary_line(const std::string& out) {
  static const std::regex counts(R"(\d+\s+(passed|failed|tests?|errors?|warnings?|ok)\b)", std::regex::icase);
  std::smatch m;
  std::string best;
  for (auto& l : util::split(out, '\n')) {
    std::string t = util::trim(l);
    if (t.empty() || t.rfind("Shell cwd was reset", 0) == 0 || t.size() > 2000) continue;  // std::regex would recurse too deep
    bool number = t.find_first_of("0123456789") != std::string::npos;
    if (number && std::regex_search(t, m, counts)) best = t;
    if (util::icontains(t, "BUILD SUCCESSFUL") || util::icontains(t, "BUILD FAILED")) best = t;
  }
  if (best.empty()) {
    auto lines = util::split(util::trim(out), '\n');
    while (!lines.empty() && (util::trim(lines.back()).empty() || lines.back().find("Shell cwd was reset") != std::string::npos))
      lines.pop_back();
    if (!lines.empty()) best = util::trim(lines.back());
  }
  return util::ellipsize(best, 120);
}
bool looks_failed(const std::string& out) {
  auto word = [&](size_t i) { return i < out.size() && (isalnum((unsigned char)out[i]) || out[i] == '_'); };
  auto has = [&](const char* w, bool front, bool back) {
    size_t n = strlen(w);
    for (size_t p = 0; (p = out.find(w, p)) != std::string::npos; p++)
      if ((!front || !p || !word(p - 1)) && (!back || !word(p + n))) return true;
    return false;
  };
  if (has("FAILED", true, true) || has("FAIL", true, true) || has("error:", true, false) || has("Error:", true, false) ||
      has("Traceback (most recent", false, false) || has("BUILD FAILED", false, false) || has("ninja: build stopped", false, false))
    return true;
  for (size_t p = 0; (p = out.find(" failed", p)) != std::string::npos; p++)
    if (p && isdigit((unsigned char)out[p - 1])) return true;
  for (size_t p = 0; (p = out.find("exit code ", p)) != std::string::npos; p++)
    if (p + 10 < out.size() && out[p + 10] >= '1' && out[p + 10] <= '9') return true;
  return false;
}
}  // namespace

// the regexes are slow, so results are kept
struct Seen {
  bool labelled = false, judged = false, last = false, failed = false;
  std::string key, summary;
};
template <class T>
static Seen& seen_of(const T& t) {
  static std::unordered_map<std::string, Seen> m;
  if (m.size() > 50000) m.clear();
  Seen& s = m[t.id];
  if (t.id.empty()) s = {};
  return s;
}
template <class T>
static void judge(Seen& s, const T& t) {
  if (!s.judged) s.judged = true, s.failed = looks_failed(t.result), s.summary = summary_line(t.result);
}

static void build_label(const std::string& cmd, std::string& key, bool& last) {
  static const std::regex lead(R"(^((\w+=\S*|timeout\s+\S+|time|nice|sudo|env)\s+)*)");
  for (auto& line0 : util::split(cmd, '\n')) {
    std::string line = line0;
    for (const char* r : {"2>&1", ">&2", "&>/dev/null"})
      for (size_t q; (q = line.find(r)) != std::string::npos;) line.erase(q, strlen(r));
    size_t st = 0;
    while (st <= line.size() && key.empty()) {
      size_t e = line.find_first_of(";|&", st);
      std::string seg = util::trim(line.substr(st, e == std::string::npos ? std::string::npos : e - st));
      std::string body = std::regex_replace(seg, lead, "");
      std::smatch m;
      if (!body.empty() && body.size() < 400 && std::regex_search(body, m, test_rx()) && m.position(0) <= 2 &&
          body.find("<<") == std::string::npos) {
        key = seg;
        last = e == std::string::npos;
      }
      if (e == std::string::npos) break;
      st = e + 1;
    }
    if (!key.empty() || line.find("<<") != std::string::npos) break;  // heredoc body follows: not commands
  }
  if (key.empty()) return;
  if (!last) {
    auto pos = cmd.find(key);
    last = pos != std::string::npos && util::trim(cmd.substr(pos + key.size())).find_first_not_of(" \t\n;") == std::string::npos;
  }
  for (const char* tail : {" 2>", " 2", " >"})
    if (key.size() > 4 && key.ends_with(tail)) key = util::trim(key.substr(0, key.size() - strlen(tail)));
  if (key.size() > 80) key = key.substr(0, 77) + "…";
}

static Progress compute_progress(App& app, Session* s) {
  Progress P;
  P.updated = util::now();
  std::map<std::string, size_t> task_idx;
  for (auto& x : app.store.session_meta(s->id).tasks)
    if (x.is_array() && x.size() == 3) task_idx[x[0]] = P.todos.size(), P.todos.push_back({x[1], x[2]});
  for (auto& t : s->tools) {
    if (!t.parent.empty() || (t.is_error && t.name.starts_with("Task"))) continue;
    if (t.name == "TodoWrite" && t.input.is_object() && t.input.contains("todos") && t.input["todos"].is_array()) {
      P.todos.clear();
      for (auto& td : t.input["todos"])
        if (td.is_object()) P.todos.push_back({td.value("content", std::string()), td.value("status", std::string("pending"))});
    } else if (t.name == "TaskCreate") {
      std::string id = std::to_string(P.todos.size() + 1);
      if (auto h = t.result.find('#'); h != std::string::npos) {
        size_t e = h + 1;
        while (e < t.result.size() && isdigit((unsigned char)t.result[e])) e++;
        if (e > h + 1) id = t.result.substr(h + 1, e - h - 1);
      }
      task_idx[id] = P.todos.size();
      P.todos.push_back({t.input.value("subject", t.input.value("description", std::string())), "pending"});
    } else if (t.name == "TaskUpdate") {
      std::string id = t.input.contains("taskId") ? (t.input["taskId"].is_string() ? t.input["taskId"].get<std::string>() : t.input["taskId"].dump()) : "";
      auto f = task_idx.find(id);
      if (f == task_idx.end()) continue;
      auto& td = P.todos[f->second];
      if (t.input.contains("status") && t.input["status"].is_string()) std::get<1>(td) = t.input["status"].get<std::string>();
      if (t.input.contains("subject") && t.input["subject"].is_string()) std::get<0>(td) = t.input["subject"].get<std::string>();
    }
  }
  std::erase_if(P.todos, [](auto& td) { return std::get<1>(td) == "deleted"; });
  std::map<std::string, size_t> fi;
  std::map<std::string, size_t> ti;
  for (auto& t : s->tools) {
    P.tools++;
    std::string fp;
    if (t.input.contains("file_path") && t.input["file_path"].is_string()) fp = t.input["file_path"];
    else if (t.input.contains("notebook_path") && t.input["notebook_path"].is_string()) fp = t.input["notebook_path"];
    if (!fp.empty() && (t.name == "Edit" || t.name == "Write" || t.name == "MultiEdit" || t.name == "NotebookEdit") && !t.is_error) {
      std::string rel = fp.rfind(s->cwd + "/", 0) == 0 ? fp.substr(s->cwd.size() + 1) : util::tilde(fp);
      if (!fi.count(rel)) {
        fi[rel] = P.files.size();
        P.files.push_back({rel});
      }
      auto& f = P.files[fi[rel]];
      f.edits++;
      if (t.name == "Write" && f.edits == 1) f.created = true;
    }
    if (t.name == "Bash" && t.input.contains("command")) {
      std::string cmd = t.input.value("command", std::string());
      Seen& sn = seen_of(t);
      if (!sn.labelled) sn.labelled = true, build_label(cmd, sn.key, sn.last);
      const std::string& key = sn.key;
      bool last = sn.last;
      if (key.empty()) continue;
      if (!ti.count(key)) {
        ti[key] = P.tests.size();
        P.tests.push_back({key, cmd});
      }
      auto& r = P.tests[ti[key]];
      r.runs++;
      r.running = !t.has_result;
      r.t = t.t_end > 0 ? t.t_end : t.t_start;
      if (t.has_result) {
        judge(sn, t);
        bool failed = sn.failed || (last && t.is_error);
        r.ok = !failed;
        r.summary = last || failed ? sn.summary : "";
      }
    } else if (cad_check_tool(t.name)) {
      std::string label = "CAD: " + t.name.substr(t.name.rfind("__") == std::string::npos ? 0 : t.name.rfind("__") + 2);
      if (!ti.count(label)) {
        ti[label] = P.tests.size();
        P.tests.push_back({label, ""});
      }
      auto& r = P.tests[ti[label]];
      r.runs++;
      r.running = !t.has_result;
      r.t = t.t_end > 0 ? t.t_end : t.t_start;
      if (t.has_result) {
        r.ok = !t.is_error && !util::icontains(t.result, "invalid") && !util::icontains(t.result, "\"ok\": false");
        Seen& sn = seen_of(t);
        judge(sn, t);
        r.summary = sn.summary;
      }
    }
  }
  auto d = app.diffs.find(s);
  if (d != app.diffs.end())
    for (auto& fd : d->second) {
      if (!fi.count(fd.path)) {
        fi[fd.path] = P.files.size();
        P.files.push_back({fd.path});
      }
      P.files[fi[fd.path]].add = fd.add;
      P.files[fi[fd.path]].del = fd.del;
    }
  for (auto& it : s->items) P.turns += it.kind == ItemKind::User;
  if (s->busy) {
    for (int i = (int)s->tools.size() - 1; i >= 0; i--)
      if (!s->tools[i].has_result) {
        auto& t = s->tools[i];
        std::string arg;
        for (auto k : {"description", "command", "file_path", "pattern", "url"})
          if (t.input.contains(k) && t.input[k].is_string()) {
            arg = t.input[k];
            break;
          }
        P.activity = t.name + (arg.empty() ? "" : ": " + util::first_line(arg, 70));
        break;
      }
    if (P.activity.empty()) P.activity = s->status.empty() ? "Thinking…" : s->status;
  }
  return P;
}

static const Progress& cached_progress(App& app, Session* s) {
  struct C {
    size_t tools = (size_t)-1, results = 0, items = 0;
    bool busy = false;
    double at = 0;
    Progress p;
  };
  static std::map<std::string, C> cache;
  size_t results = 0;
  for (auto& t : s->tools) results += t.has_result;
  auto& c = cache[s->id];
  bool same_state = c.tools != (size_t)-1 && c.busy == s->busy && c.tools <= s->tools.size() && c.items <= s->items.size();
  if (same_state && (s->busy || s->loading()) && util::now() - c.at < 0.3) return c.p;
  if (c.tools != s->tools.size() || c.results != results || c.items != s->items.size() || c.busy != s->busy) {
    c.at = util::now();
    try {
      c.p = compute_progress(app, s);
    } catch (const std::exception&) {  // odd tool input (wrong JSON types) must not take the app down
    }
    c.tools = s->tools.size(), c.results = results, c.items = s->items.size(), c.busy = s->busy;
  }
  return c.p;
}

std::vector<std::pair<std::string, std::string>> App::todos(Session* s) {
  std::vector<std::pair<std::string, std::string>> r;
  try {
    for (auto& [text, st] : cached_progress(*this, s).todos) r.push_back({text, st});
  } catch (const std::exception&) {
  }
  return r;
}

void App::snapshot_progress(Session* s) { g_snap[s->id] = compute_progress(*this, s); }

std::string App::progress_text(Session* s) {
  Progress P = cached_progress(*this, s);
  std::string r;
  auto list = [](const std::vector<std::string>& v, size_t max) {
    std::string o;
    for (size_t i = 0; i < v.size() && i < max; i++) o += (i ? "; " : "") + v[i];
    if (v.size() > max) o += "; and " + std::to_string(v.size() - max) + " more";
    return o;
  };
  if (s->limited_until > util::now()) r += "Waiting for the usage limit to reset (" + util::fmt_until(s->limited_until) + ").\n";
  else if (s->busy) r += "Working for " + util::fmt_duration(util::now() - s->busy_since) + (P.activity.empty() ? "" : ": " + P.activity) + ".\n";
  else r += s->alive ? "Idle.\n" : "Not running.\n";
  if (!s->goal.empty())
    r += "Goal: " + s->goal + (s->goal_iter ? " (round " + std::to_string(s->goal_iter) + ")" : "") +
         (s->goal_reason.empty() ? "" : ". Not met yet: " + s->goal_reason) + "\n";
  std::vector<std::string> done, doing, todo;
  for (auto& [t, st] : P.todos) (st == "completed" ? done : st == "in_progress" ? doing : todo).push_back(t);
  if (P.todos.empty()) r += "No task list yet.\n";
  else {
    r += "Done " + std::to_string(done.size()) + " of " + std::to_string(P.todos.size()) + " tasks" +
         (done.empty() ? "." : ": " + list(done, 6) + ".") + "\n";
    if (!doing.empty()) r += "In progress: " + list(doing, 3) + ".\n";
    r += todo.empty() ? "Nothing left on the list.\n" : "Still to do (" + std::to_string(todo.size()) + "): " + list(todo, 8) + ".\n";
  }
  if (P.files.empty()) r += "No files changed yet.\n";
  else {
    std::vector<std::string> made, edited;
    for (auto& f : P.files) {
      std::string n = util::basename(f.path);
      if (f.add >= 0) n += " (+" + std::to_string(f.add) + "/-" + std::to_string(f.del) + ")";
      else if (f.edits > 1) n += " (" + std::to_string(f.edits) + " edits)";
      (f.created ? made : edited).push_back(n);
    }
    r += "Changed " + std::to_string(P.files.size()) + " files";
    if (!made.empty()) r += "; new: " + list(made, 6);
    if (!edited.empty()) r += "; edited: " + list(edited, 8);
    r += ".\n";
  }
  if (P.tests.empty()) r += "No builds or tests run yet.\n";
  else {
    int bad_n = 0;
    for (auto& t : P.tests) bad_n += !t.ok && !t.running;
    auto& last = P.tests.back();
    std::string what = last.label;
    std::smatch mm;
    if (std::regex_search(last.cmd.empty() ? last.label : last.cmd, mm, test_rx())) {
      std::string from = (last.cmd.empty() ? last.label : last.cmd).substr(mm.position(2));
      what = util::ellipsize(util::first_line(from, 60), 48);
    }
    r += "Builds & tests: " + std::to_string(P.tests.size()) + " run" + (P.tests.size() == 1 ? "" : "s") +
         (bad_n ? ", " + std::to_string(bad_n) + " failing" : ", all passing") + ". Latest: " + what +
         (last.running ? " (running)" : last.ok ? " passed" : " FAILED") + (last.summary.empty() || last.summary.rfind("Shell cwd", 0) == 0 ? "" : ": " + last.summary) + ".\n";
  }
  return r;
}

void App::draw_progress_tab(Session* s, float w, bool expanded) {
  float ts = text_size();
  if (!store.cfg.value("progress_enabled", true)) {
    ui::text("Progress report is off", F.ui, ts * 0.85f, faint);
    if (ui::button("Turn it on", ImVec2(w, 0))) store.cfg["progress_enabled"] = true;
    return;
  }
  bool live = store.cfg.value("progress_live", true);
  Progress P;
  if (live || !g_snap.count(s->id)) P = cached_progress(*this, s);
  else P = g_snap[s->id];
  if (!s->snap_base.empty() && (diff_dirty || !diffs.count(s)) && !s->busy) refresh_diff(s);

  const float W = w;
  auto gap = [] { ui::box_gap(); };
  ui::box_begin("status", W);
  {
    bool ask = !s->perms.empty(), wait = s->limited_until > util::now();
    ImU32 c = ask || wait ? warn : s->busy ? accent : s->alive ? ok : faint;
    float t = S(34), iw = ImGui::GetContentRegionAvail().x;
    ImVec2 p = ImGui::GetCursorScreenPos();
    auto* dl = ImGui::GetWindowDrawList();
    if (s->busy && !ask && !wait) ui::busy_tile(dl, p, t, c);
    else ui::tile_at(dl, p, t, ask ? IC_BELL : wait ? IC_CLOCK : s->alive ? IC_CHECK : IC_PAUSE, c);
    std::string st = ask ? (s->perms.front().tool == "AskUserQuestion" ? "Asks you something" : "Needs your OK")
                     : wait ? "Waits for the limit" : s->busy ? "Working, " + util::fmt_duration(util::now() - s->busy_since) : s->alive ? "Ready" : "Not running";
    std::string sub = ask ? "Answer it in the chat" : wait ? "Resets " + util::fmt_until(s->limited_until) : s->busy ? chat_doing(s) : s->alive ? "Waits for your message" : "A message starts it again";
    float x = p.x + t + S(10), room = iw - t - S(10) - (expanded ? 0 : S(26)), cy = p.y + t * 0.5f;
    ui::dtext(dl, ImVec2(x, cy - ts * 0.58f), st.c_str(), F.semi, ts * 0.95f, text, room);
    ui::dtext(dl, ImVec2(x, cy + ts * 0.62f), sub.c_str(), F.ui, ts * 0.8f, dim, room);
    ImGui::Dummy(ImVec2(iw - S(30), t));
    std::string meta = std::to_string(P.turns) + (P.turns == 1 ? " message" : " messages") + ", " + std::to_string(P.tools) + (P.tools == 1 ? " tool call" : " tool calls") + (live ? "" : ", as of " + util::fmt_clock(P.updated));
    if (ImGui::IsItemHovered()) ui::tooltip((sub + "\n\n" + meta).c_str());
    if (!expanded) {
      ImVec2 back = ImGui::GetCursorScreenPos();
      ImGui::SetCursorScreenPos(ImVec2(p.x + iw - ts * 1.5f, cy - ts * 0.75f));
      if (ui::icon_button("big", IC_EXPAND, "Open in a big window", false, ts * 0.75f)) show_progress_big = true;
      ImGui::SetCursorScreenPos(ImVec2(back.x, back.y - ImGui::GetStyle().ItemSpacing.y));
      ImGui::Dummy(ImVec2(0, 0));
    }
  }
  ui::box_end();
  gap();

  ui::box_begin("full", W);
  {
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, S(1)));
    double cp = s->context.is_object() && s->context.value("maxTokens", 0.0) > 0 ? s->context.value("percentage", 0.0) : -1, used = s->context.is_object() ? s->context.value("totalTokens", 0.0) : 0, maxt = s->context.is_object() ? s->context.value("maxTokens", 0.0) : 0;
    auto& A = acc.list[std::clamp(s->account, 0, (int)acc.list.size() - 1)];
    auto when = [](double r) { return r > util::now() ? "\nResets " + util::fmt_clock(r) + ", " + util::fmt_until(r) : std::string(); };
    if (ui::meter_row("ctx", IC_BRAIN, "Context", cp, cp > 80 ? warn : cp > 60 ? ui::tint(6) : ui::tint(0),
                      ((maxt > 0 ? util::fmt_tokens(used) + " of " + util::fmt_tokens(maxt) + " tokens. " : std::string()) + "What Claude can hold at once.\n\nClick to see what fills it").c_str())) right_tab = 0;
    if (ui::meter_row("h5", IC_CLOCK, "5 hours", A.usage.five, usage_color(A.usage.five), (A.name + ": the 5-hour limit" + when(A.usage.five_reset) + "\n\nClick for Usage & limits").c_str())) view = View::Usage;
    if (ui::meter_row("wk", IC_CALENDAR, "Week", A.usage.week, usage_color(A.usage.week), (A.name + ": the weekly limit" + when(A.usage.week_reset) + "\n\nClick for Usage & limits").c_str())) view = View::Usage;
    ImGui::PopStyleVar();
  }
  ui::box_end();
  gap();

  auto header = [&](const char* label, int count, bool def_open, ImU32 col = 0) {
    return ui::fold(label, label, count, def_open, col, ImGui::GetContentRegionAvail().x);
  };

  int done = 0, active = 0;
  for (auto& [t, st] : P.todos) {
    done += st == "completed";
    active += st == "in_progress";
  }
  int left = (int)P.todos.size() - done;
  ui::box_begin("tasks", W);
  w = ImGui::GetContentRegionAvail().x;
  ui::box_title(IC_TASKS, ui::tint(3), "Tasks", P.todos.empty() ? (todo_on(s) ? "none yet" : "off") : left ? (std::to_string(done) + " of " + std::to_string(P.todos.size()) + " done").c_str() : "All done", left || P.todos.empty() ? dim : ok,
                "What's done and what's left. Claude makes this list itself when the work has several steps.");
  if (P.todos.empty()) {
    if (!todo_on(s)) {
      if (ui::button("Turn on the to-do list", ImVec2(w, 0))) set_todo(s, true);
    } else if (s->alive && ui::button("Ask for one now", ImVec2(w, 0)))
      s->send("Lay out the remaining work as a task list (use your task tool) so I can follow along.", s->busy ? "next" : "");
  } else {
    float frac = (float)done / P.todos.size();
    ImVec2 p = ImGui::GetCursorScreenPos();
    auto* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + S(6)), alpha(text, 0.1f), S(3));
    if (done) dl->AddRectFilled(p, ImVec2(p.x + w * frac, p.y + S(6)), ok, S(3));
    ImGui::Dummy(ImVec2(w, S(9)));
    auto row = [&](const std::string& t, const std::string& st) {
      bool now = st == "in_progress", fin = st == "completed";
      float x0 = ImGui::GetCursorPosX();
      ui::text(now ? IC_PLAY : fin ? IC_CHECK_CIRCLE : IC_CIRCLE, F.ui, ts * 0.8f, now ? accent : fin ? ok : alpha(text, 0.18f));
      ImGui::SameLine(0, 0);
      ImGui::SetCursorPosX(x0 + ts * 1.35f);
      ImGui::PushTextWrapPos(0);
      ui::text(t.c_str(), now ? F.medium : F.ui, ts * 0.82f, now ? text : fin ? faint : mix(text, dim, 0.5f));
      ImGui::PopTextWrapPos();
    };
    for (auto& [t, st] : P.todos)
      if (st == "in_progress") row(t, st);
    int shown = 0;
    static std::set<std::string> all_left;
    bool many = all_left.count(s->id) || expanded;
    for (auto& [t, st] : P.todos) {
      if (st != "pending") continue;
      if (++shown > 6 && !many) {
        if (ui::ghost_button((std::to_string(left - active - 6) + " more").c_str())) all_left.insert(s->id);
        break;
      }
      row(t, st);
    }
    if (done) {
      ImGui::PushID("donelist");
      if (header("Done", done, expanded))
        for (auto& [t, st] : P.todos)
          if (st == "completed") row(t, st);
      ImGui::PopID();
    }
  }
  ui::box_end();
  gap();

  if (!P.files.empty()) {
    ui::box_begin("files", W);
    w = ImGui::GetContentRegionAvail().x;
    int add = 0, del = 0;
    for (auto& f : P.files) add += std::max(0, f.add), del += std::max(0, f.del);
    ui::box_title(IC_PENCIL, ui::tint(1), "Files changed", ("+" + std::to_string(add) + " −" + std::to_string(del)).c_str());
    int shown = 0;
    for (auto& f : P.files) {
      if (!expanded && ++shown > 6) break;
      ImGui::PushID(f.path.c_str());
      std::string st = f.add == -2 ? std::to_string(f.edits) + (f.edits == 1 ? " edit" : " edits")
                       : f.add < 0  ? "binary"
                                    : "+" + std::to_string(f.add) + " −" + std::to_string(f.del);
      if (ui::row("f", util::basename(f.path).c_str(), {.icon = f.created ? IC_PLUS : IC_FILE_CODE, .col = f.created ? ok : ui::tint(1), .tile = false, .right = st.c_str(), .w = w, .h = ts * 1.9f}))
        open_in_editor(f.path.starts_with("~") || plat::is_abs(f.path) ? util::expand(f.path) : s->cwd + "/" + f.path, 0);
      if (ImGui::IsItemHovered()) ui::tooltip((f.path + "  (" + st + ")\nClick to open in your editor").c_str());
      ImGui::PopID();
    }
    std::string more = !expanded && P.files.size() > 6 ? "See all " + std::to_string(P.files.size()) + " and their changes" : "See the changes";
    if (ui::button(more.c_str(), ImVec2(w, 0))) right_tab = 4, right_panel = true, show_progress_big = false;
    ui::box_end();
    gap();
  }

  int fails = 0;
  for (auto& t : P.tests) fails += !t.ok && !t.running;
  if (!P.tests.empty()) {
    ui::box_begin("tests", W);
    w = ImGui::GetContentRegionAvail().x;
    ui::box_title(IC_FLASK, fails ? bad : ui::tint(5), "Tests and builds", fails ? (std::to_string(fails) + " failed").c_str() : (std::to_string(P.tests.size()) + " passed").c_str(), fails ? bad : ok);
    int shown = 0;
    for (int i = (int)P.tests.size() - 1; i >= 0; i--) {
      auto& t = P.tests[i];
      if (!expanded && ++shown > 4) break;
      ImGui::PushID(i);
      ui::text(t.running ? IC_PLAY : t.ok ? IC_CHECK_CIRCLE : IC_TIMES_CIRCLE, F.ui, ts * 0.8f, t.running ? accent : t.ok ? ok : bad);
      ImGui::SameLine(0, S(8));
      ImGui::BeginGroup();
      ImGui::PushTextWrapPos(0);
      ui::text(t.label.c_str(), F.mono, ts * 0.76f, mix(text, dim, 0.3f));
      if (!t.summary.empty()) ui::text(t.summary.c_str(), F.ui, ts * 0.76f, t.ok ? faint : bad);
      ImGui::PopTextWrapPos();
      ImGui::EndGroup();
      ImGui::PopID();
    }
    ui::box_end();
    gap();
  }

  float hw = (W - S(6)) / 2;
  draw_handoff_button(s, W);
  if (ui::button(IC_COMMENTS "  Report", ImVec2(hw, 0), false, s->alive)) progress_report(s);
  if (ImGui::IsItemHovered()) ui::tooltip("Status report: Claude says on the side what's done and what's left, without stopping (Ctrl+P)");
  ImGui::SameLine(0, S(6));
  if (ui::button(IC_FORWARD "  Fresh chat", ImVec2(hw, 0))) ask_fresh(s);
  if (ImGui::IsItemHovered()) ui::tooltip("Go on in a new chat with clean context. It starts from a handoff");
  gap();

  ui::box_begin("opts", W);
  w = ImGui::GetContentRegionAvail().x;
  if (header("Settings for this panel", -1, false)) {
    bool lv = live;
    ImVec2 p = ImGui::GetCursorScreenPos();
    float sw = ts * 2.1f;
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + w - sw - S(8));
    ui::text("Update while Claude works", F.ui, ts * 0.84f);
    ImGui::PopTextWrapPos();
    if (ImGui::IsItemHovered()) ui::tooltip("Off: refresh only when a turn finishes");
    ImVec2 back = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos(ImVec2(p.x + w - sw, p.y));
    if (ui::toggle("##live", &lv)) {
      store.cfg["progress_live"] = lv;
      if (!lv) snapshot_progress(s);
      save_config();
    }
    ImGui::SetCursorScreenPos(ImVec2(back.x, std::max(back.y, ImGui::GetItemRectMax().y + S(6))));
    auto& m = store.session_meta(s->id);
    const char* al[] = {"Default", "On", "Off"};
    int wu = m.wrap_up == "on" ? 1 : m.wrap_up == "off" ? 2 : 0;
    ImGui::PushTextWrapPos(0);
    ui::text(("Wrap up at " + std::to_string((int)store.cfg.value("wrap_up_pct", 90.0)) + "% of a limit, now " + (wrap_up(s) ? "on" : "off")).c_str(), F.ui, ts * 0.84f);
    if (!s->agents.empty() && wrap_up(s) && store.cfg.value("agent_room_pct", 2.5) > 0) {
      double at = std::max(50.0, store.cfg.value("wrap_up_pct", 90.0) - agents_room(s->account));
      int n = (int)s->agents.size();
      std::string line = s->agents_stop.empty() ? std::to_string(n) + (n == 1 ? " subagent reports at " : " subagents report at ") + std::to_string((int)at) + "% of the 5 hours"
                                                : "Subagents were told to report now";
      ui::text(line.c_str(), F.ui, ts * 0.78f, dim);
    }
    ImGui::PopTextWrapPos();
    if (ui::segmented("wu", &wu, al, 3, w)) {
      m.wrap_up = wu == 1 ? "on" : wu == 2 ? "off" : "";
      save_config();
    }
    if (ui::button("Turn this overview off", ImVec2(w, 0))) {
      store.cfg["progress_enabled"] = false;
      save_config();
    }
  }
  ui::box_end();
}

void App::draw_progress_window() {
  if (!show_progress_big) return;
  Session* s = cur();
  if (!s) {
    show_progress_big = false;
    return;
  }
  ImVec2 vs = ImGui::GetMainViewport()->Size;
  ImGui::SetNextWindowSize(ImVec2(vs.x * 0.55f, vs.y * 0.8f), ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
  ImGui::PushStyleColor(ImGuiCol_WindowBg, panel);
  if (ImGui::Begin((std::string(IC_TASKS "  Progress · ") + util::ellipsize(s->title, 50) + "###progress").c_str(), &show_progress_big,
                   ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
    draw_progress_tab(s, ImGui::GetContentRegionAvail().x, true);
  }
  ImGui::End();
  ImGui::PopStyleColor();
}

static json default_actions(const std::string& dir) {
  json a = json::array();
  auto add = [&](const char* n, const char* c) { a.push_back({{"name", n}, {"cmd", c}}); };
  if (util::exists(dir + "/gradlew")) {
    std::string jh;
    if (util::find_exe("java").empty())
      for (auto j : {"jdk-21", "jdk-17"})
        if (util::exists(util::home() + "/.local/share/" + j + "/bin/java")) {
          jh = "JAVA_HOME=$HOME/.local/share/" + std::string(j) + " ";
          break;
        }
    a.push_back({{"name", "Build"}, {"cmd", jh + "bash ./gradlew -q assembleDebug"}});
  }
  if (util::exists(dir + "/meson.build")) {
    add("Build", "ninja -C build");
    add("Test", "meson test -C build");
  } else if (util::exists(dir + "/CMakeLists.txt")) add("Build", "cmake --build build");
  if (util::exists(dir + "/Cargo.toml")) {
    add("Check", "cargo check");
    add("Test", "cargo test");
  }
  if (util::exists(dir + "/package.json")) {
    add("Build", "npm run build");
    add("Test", "npm test");
  }
  if (util::exists(dir + "/pyproject.toml") || util::exists(dir + "/pytest.ini")) add("Test", "python3 -m pytest -q");
  return a;
}

std::string App::default_check(const std::string& dir) {
  for (auto& a : default_actions(dir)) {
    std::string n = a.value("name", std::string());
    if (n == "Build" || n == "Check") return a.value("cmd", std::string());
  }
  return "";
}

void App::run_action(Session* s, const json& a) {
  std::string cmd = a.value("cmd", std::string());
  if (cmd.empty() || action_busy) return;
  action_busy = true;
  action_title = a.value("name", std::string("Run"));
  action_log = "$ " + cmd + "\n";
  show_action_log = true;
  std::string cwd = s ? s->cwd : project;
  action_proc = std::make_unique<Proc>();
  std::string err;
  if (!action_proc->start({"/bin/sh", "-c", cmd + " 2>&1"}, {}, cwd, &err)) {
    action_busy = false;
    action_log += "Couldn't start: " + err;
    action_proc.reset();
  }
}

void App::pump_action() {
  if (!action_proc) return;
  std::string line;
  int n = 0;
  while (n++ < 2000 && action_proc->next_line(line)) action_log += line + "\n";
  if (action_log.size() > 600000) action_log.erase(0, action_log.size() - 400000);
  if (n >= 2000) return;  // more waiting: read it next frame
  if (action_proc->exited() && !action_proc->next_line(line)) {
    int code = action_proc->exit_code();
    action_proc.reset();
    action_busy = false;
    action_log += "[exit " + std::to_string(code) + "]";
    toast(action_title + (code == 0 ? " finished" : " stopped/failed"), code == 0 ? ok : warn);
    if (code != 0 && code != 143 && code != 137) notify(action_title + " failed", "", nullptr);
  }
}

void App::draw_actions_menu(Session* s) {
  if (!ImGui::BeginPopup("##actions")) return;
  json d = project_defaults(s->cwd);
  json acts = d.contains("actions") && d["actions"].is_array() && !d["actions"].empty()
                  ? d["actions"]
                  : default_actions(s->cwd);
  if (acts.empty()) ImGui::TextDisabled("No actions for this project yet");
  for (auto& a : acts)
    if (ui::menu_item((std::string(IC_PLAY "  ") + a.value("name", std::string())).c_str(), nullptr, false, !action_busy))
      run_action(s, a);
  ImGui::Separator();
  if (ui::menu_item(IC_PENCIL "  Edit actions…")) {
    project = s->cwd;
    view = View::Projects;
    store.cfg["projects_tab"] = 4;
  }
  if (!action_log.empty() && ui::menu_item(IC_TERMINAL "  Last output")) show_action_log = true;
  ImGui::EndPopup();
}

void App::draw_action_log() {
  if (!show_action_log) return;
  ImVec2 vs = ImGui::GetMainViewport()->Size;
  ImGui::SetNextWindowSize(ImVec2(vs.x * 0.6f, vs.y * 0.6f), ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
  ImGui::PushStyleColor(ImGuiCol_WindowBg, panel);
  if (ImGui::Begin((std::string(IC_TERMINAL "  ") + action_title + (action_busy ? "  (running)" : "") + "###actlog").c_str(),
                   &show_action_log, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
    float ts = text_size();
    Session* s = cur();
    static std::string filter;
    std::string shown = action_log;
    if (!filter.empty()) {
      shown.clear();
      for (auto& l : util::split(action_log, '\n'))
        if (util::icontains(l, filter)) shown += l + "\n";
    }
    if (ui::button(IC_SEND "  Send to Claude", ImVec2(0, 0), true, s && s->alive)) {
      std::string tail = shown.size() > 20000 ? shown.substr(shown.size() - 20000) : shown;
      s->send("Output of `" + action_title + "`" + (action_busy ? " (still running, latest part)" : "") + ":\n```\n" + tail +
                  "\n```\nFind the cause of any errors and fix them.",
              s->busy ? "later" : "");
    }
    ImGui::SameLine();
    if (ui::button(IC_COPY "  Copy")) util::set_clipboard(shown);
    ImGui::SameLine();
    if (action_busy && action_proc) {
      if (ui::button(IC_STOP "  Stop")) action_proc->terminate();
    } else if (ui::button(IC_TIMES "  Clear")) action_log.clear();
    ImGui::SameLine();
    if (float room = ImGui::GetContentRegionAvail().x, fw = std::min(room, S(260)); fw > S(60)) {
      ImGui::SetCursorPosX(ImGui::GetCursorPosX() + room - fw);
      ui::search_box("flt", "Find in the output", &filter, fw);
    } else ImGui::NewLine();
    ImGui::Dummy(ImVec2(0, S(2)));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, bg);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(12), S(10)));
    ImGui::BeginChild("##log", ImVec2(0, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_HorizontalScrollbar);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    ImGui::PushFont(F.mono, ts * 0.8f);
    ImGui::TextUnformatted(shown.c_str());
    if (action_busy) ImGui::SetScrollHereY(1.0f);
    ImGui::PopFont();
    ImGui::EndChild();
  }
  ImGui::End();
  ImGui::PopStyleColor();
}

void App::draw_palette() {
  if (show_palette) {
    ImGui::OpenPopup("##palette");
    show_palette = false;
  }
  ImVec2 vs = ImGui::GetMainViewport()->Size;
  ImGui::SetNextWindowPos(ImVec2(ImGui::GetMainViewport()->Pos.x + vs.x * 0.5f, ImGui::GetMainViewport()->Pos.y + vs.y * 0.14f),
                          ImGuiCond_Always, ImVec2(0.5f, 0));
  ImGui::SetNextWindowSize(ImVec2(std::min(vs.x * 0.7f, S(760)), 0));
  if (!ImGui::BeginPopup("##palette")) return;
  float ts = text_size();
  static std::string q;
  static int sel = 0;
  if (ImGui::IsWindowAppearing()) {
    q.clear();
    sel = 0;
    ImGui::SetKeyboardFocusHere();
  }
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(S(10), S(9)));
  ui::search_box("pq", "What do you want to do? Type a few letters", &q);
  ImGui::PopStyleVar();
  struct Cmd {
    std::string icon, label, hint;
    std::function<void()> run;
    int group = 1;
    ImU32 col = 0;
  };
  std::vector<Cmd> all;
  Session* s = cur();
  auto v = [&](const char* ic, const char* l, View vv) { all.push_back({ic, l, "", [this, vv] { view = vv; }, 0, ui::tint(0)}); };
  all.push_back({IC_PLUS, "New chat", "Ctrl+N", [this] { new_session(project); }, 1});
  v(IC_COMMENTS, "Chat", View::Chat);
  v(IC_SUN, "Today", View::Today);
  if (feat("ft_board")) v(IC_COLUMNS, "Task board", View::Board);
  v(IC_FOLDER, "Projects", View::Projects);
  v(IC_CUBE, "3D models", View::Models);
  v(IC_SEARCH, "Search all chats", View::Search);
  v(IC_BOOKMARK, "Prompt library & schedules", View::Library);
  v(IC_GAUGE, "Usage & limits", View::Usage);
  v(IC_ROBOT, "Agents", View::Agents);
  v(IC_TERMINAL, "Slash commands", View::Commands);
  v(IC_PUZZLE, "Plugins & MCP", View::Plugins);
  v(IC_GEAR, "Settings", View::Settings);
  v(IC_QUESTION, "Help", View::Help);
  all.push_back({IC_PLUS, "New project (guided)", "", [this] { show_wizard = true; }});
  if (s) {
    all.push_back({IC_TERMINAL, term_open ? "Hide terminal" : "Show terminal", "Ctrl+`", [this] { term_open = !term_open; }});
    all.push_back({IC_TASKS, "Progress report (expanded)", "", [this] { show_progress_big = true; }});
    all.push_back({IC_SEARCH, "Research with subagents…", "", [this] { open_research(""); }});
    all.push_back({IC_KEYBOARD, "Keyboard shortcuts", "F1", [this] { open_help("keys"); }});
    all.push_back({IC_PLAY, "New background job…", "", [this] { open_overnight(); }});
    all.push_back({IC_CHECK, "Review & test…", "", [this] { open_review(); }});
    all.push_back({IC_BOLT, "Quick answer (cheap, no tools)", "", [s] { s->msg_mode = 3; }});
    all.push_back({IC_QUESTION, "Ask me questions first", "", [s] { s->msg_mode = 1; }});
    all.push_back({IC_CHECK, "Review last change", "", [this] { open_review(0, 0); }});
    all.push_back({IC_CHECK, "Test this session's changes", "", [this] { open_review(1, 1); }});
    all.push_back({IC_CHECK, "Review whole project", "", [this] { open_review(0, 3); }});
    all.push_back({IC_TARGET, "Goal: keep working until…", "", [this] { open_goal(0); }});
    all.push_back({IC_REFRESH, "Loop: repeat a prompt…", "", [this] { open_goal(1); }});
    all.push_back({IC_SAVE, "Wrap up now (save, handoff, stop)", "", [this] { if (cur()) wrap_up_now(cur(), "You asked to stop here."); }});
    all.push_back({IC_ROBOT, "Agent presets", "", [this] { view = View::Agents; }});
    all.push_back({IC_STETHOSCOPE, "Run project check", "", [this, s] { run_check(s); }});
    all.push_back({IC_INBOX, "Compact", "/compact", [this, s] { compact_session(s); }});
    all.push_back({IC_FORWARD, "Fresh session (handoff)", "", [this, s] { ask_fresh(s); }});
    all.push_back({IC_COMMENTS, "Ask for a status report", "Ctrl+P", [this, s] { progress_report(s); }});
    all.push_back({IC_UNDO, "Undo last file changes", "/undo", [this, s] { run_app_command(s, "/undo"); }});
    all.push_back({IC_BRANCH, "Branch this session", "/branch", [this, s] { run_app_command(s, "/branch"); }});
    all.push_back({IC_BOOK, "Update docs", "/docs", [this, s] { update_docs(s); }});
    all.push_back({IC_EXPORT, "Export as HTML", "", [this, s] { export_session(s, true); }});
    all.push_back({IC_GIT, "Changes & git", "", [this] {
                     right_panel = true;
                     right_tab = 4;
                   }});
    for (int i = 0; multi() && i < (int)acc.list.size(); i++)
      all.push_back({IC_SIGN_IN, "Switch this session to " + acc.list[i].name, "Ctrl+Alt+" + std::to_string(i + 1),
                     [this, s, i] { switch_account(s, i); }});
  }
  if (!q.empty())
    for (auto& [id, name] : theme_list(store.cfg)) all.push_back({IC_PALETTE, "Theme: " + name, "colours", [this, id] { theme_pick(*this, id); }, 1, ui::tint(4)});
  for (auto& sp : sessions) {
    Session* x = sp.get();
    all.push_back({IC_COMMENTS, x->title.empty() ? "New chat" : x->title, "open now", [this, x] { select(x); }, 2, project_color(x->cwd)});
  }
  for (auto& si : store.sessions_of(project)) {
    if (find(si.id)) continue;
    std::string t = !si.title.empty() ? si.title : si.first_prompt;
    all.push_back({IC_COMMENT, util::first_line(t, 120), util::fmt_date(si.mtime), [this, si] { open_session(si); }, 2, project_color(si.cwd)});
  }
  auto words = util::split(util::lower(util::trim(q)), ' ');
  std::erase(words, "");
  std::vector<std::pair<int, Cmd*>> by[3];
  for (auto& c : all) {
    std::string l = util::lower(c.label), h = util::lower(c.hint);
    int score = 0;
    bool ok_ = true;
    for (auto& w : words) {
      size_t at = l.find(w);
      if (at == std::string::npos && h.find(w) == std::string::npos) ok_ = false;
      score += at == 0 ? 0 : at != std::string::npos && l[at - 1] == ' ' ? 1 : at != std::string::npos ? 3 : 4;
    }
    if (ok_) by[c.group].push_back({score, &c});
  }
  int order[] = {1, 0, 2};
  if (!words.empty()) {
    auto best = [&](int g) {
      int b = 99;
      for (auto& x : by[g]) b = std::min(b, x.first);
      return b;
    };
    std::stable_sort(order, order + 3, [&](int x, int y) { return best(x) < best(y); });
  }
  std::vector<Cmd*> hits;
  for (int g : order) {
    std::stable_sort(by[g].begin(), by[g].end(), [](auto& x, auto& y) { return x.first < y.first; });
    size_t max = words.empty() ? (g == 2 ? 4 : g == 1 ? 5 : 4) : 6;
    for (size_t i = 0; i < by[g].size() && i < max; i++) hits.push_back(by[g][i].second);
  }
  static std::string last_q;
  if (q != last_q) sel = 0, last_q = q;
  sel = std::clamp(sel, 0, std::max(0, (int)hits.size() - 1));
  if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) sel = std::min(sel + 1, (int)hits.size() - 1);
  if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) sel = std::max(sel - 1, 0);
  bool enter = ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter);
  std::function<void()> todo;
  const char* names[] = {"Go to", "Do", "Chats"};
  static ImVec2 mouse;
  bool moved = ImGui::GetMousePos().x != mouse.x || ImGui::GetMousePos().y != mouse.y;
  mouse = ImGui::GetMousePos();
  int group = -1;
  for (int i = 0; i < (int)hits.size(); i++) {
    if (hits[i]->group != group) {
      group = hits[i]->group;
      ImVec2 p = ImGui::GetCursorScreenPos();
      ui::dtext(ImGui::GetWindowDrawList(), ImVec2(p.x + S(4), p.y + ts * 0.8f), names[group], F.semi, ts * 0.78f, faint);
      ImGui::Dummy(ImVec2(0, ts * 1.3f));
    }
    ImGui::PushID(i);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(S(8), S(1)));
    ImU32 col = hits[i]->col ? hits[i]->col : ui::tint(1);
    if (ui::row("r", hits[i]->label.c_str(), {.icon = hits[i]->icon.c_str(), .col = col, .sel = i == sel, .right = hits[i]->hint.c_str(), .h = ts * 2.1f}) || (enter && i == sel))
      todo = hits[i]->run;
    if (moved && ImGui::IsItemHovered()) sel = i;
    ImGui::PopStyleVar();
    ImGui::PopID();
  }
  if (hits.empty()) ui::text("Nothing with that name. Try a shorter word.", F.ui, ts * 0.9f, faint);
  ImGui::Dummy(ImVec2(0, S(4)));
  ui::text("Quick actions", F.semi, ts * 0.8f, dim);
  ui::info("Type a few letters of what you want to do or open. Arrows choose, Enter runs it, Esc closes. Opens anywhere with Ctrl+K.");
  if (todo) {
    ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    todo();
    return;
  }
  if (ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
  ImGui::EndPopup();
}
