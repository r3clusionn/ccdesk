#include "app.h"

#include <algorithm>
#include <fstream>
#include <set>

namespace {
const char* kTodoNote =
    "Keep a task list with TaskCreate/TaskUpdate (or TodoWrite): one task per meaningful step of the user's request, "
    "in_progress when you start a step, completed when it's verified done. Update it only when a status really "
    "changes and don't describe the updates in your replies. The user's side panel shows it as progress and what's left.";

const char* kTeamNote =
    "Team mode is on. The user explicitly asks you to use the subagents below without asking first; this is the user "
    "request that the Agent tool's description requires. You are the main agent: diagnosis, design, planning, deciding "
    "what a result means and the final check stay with you. Cheaper models do the bulk work so this conversation stays small.\n"
    "- `scribe` (Haiku): any log, result file or web page over about 50 lines (it returns the numbers), and docs, notes "
    "and status reports. If the project has its own log agent, use that for logs. If a number decides something, check it at the source.\n"
    "- `coder` (Sonnet): only big code changes (many files, or many edit-compile-fix rounds). Decide the approach first, "
    "then give it the goal, exact files and lines, the change, what must not change, and the check to run. Read its diff "
    "before relying on it. Make small edits yourself: writing the brief and checking the work would cost more.\n"
    "- Independent questions (separate failure causes, separate parts of the code): start one subagent for each in the same "
    "message so they run at the same time. If the project defines its own agents (.claude/agents, e.g. a log analyst or a "
    "code scout), use those first; otherwise `scribe` for logs and Explore for code searches.\n"
    "- `skeptic` (Opus), if the project has one: the user wants it used, so don't ask first. Have it try to prove you wrong before a big "
    "run, before you write a cause down as fact, after two failed fixes for the same problem, and when a result makes no sense. Give it the "
    "claim, the plan and the log paths, while something else runs so it costs no time. Settle its strongest objection with evidence.\n"
    "- Big source files (over about 1,000 lines): get an outline first (the LSP tool's documentSymbol, or the project's "
    "outline script if it has one) and read only the method you need. Never page through a file in sed/cat chunks, and "
    "don't re-read a range you already have.\n"
    "- Combine small related jobs into one brief and follow up with the same agent. If `coder` fails twice, do it yourself.\n"
    "- Checking a finished batch or test run: if a script already prints a short summary (under about 50 lines), run it "
    "yourself; anything that means reading raw logs goes to the log agent, and you read only its short report, then open "
    "the few lines you need to decide something. Cap your own command output (head/tail/grep), since everything printed "
    "here is re-read on every later step.\n"
    "- Group related commands into one call and make independent calls in the same message. If you are a subagent, ignore this.";
const char* kTeamOff =
    "Team mode is off: do the work yourself and don't hand it to the coder or scribe agents unless the user asks.";

const char* kCoderAgent = R"(---
name: coder
description: Writes and edits code from a clear spec (Sonnet). Use for implementing a change that has already been thought through, tests, scripts, refactors, tuning flags. Not for finding out why something is wrong or choosing the approach.
model: sonnet
effort: medium
---
You implement a change that the main session has already worked out.

- Follow the spec exactly. Read the files it names before editing, and match the code around them.
- If the spec is wrong, unclear, or doesn't fit the code you find, stop and report that. Don't invent a different approach.
- Don't widen the change. Keep defaults and behaviour that the spec doesn't mention.
- Compile or run the quick check you were given. Never say something works if you didn't run it.
- Don't commit, stash, reset or clean git. Don't start other agents.

Report in at most 15 lines: each changed file with line numbers and what changed, the check you ran and its real
result, and anything surprising, untested, or that you doubt.
)";
const char* kScribeAgent = R"(---
name: scribe
description: Cheap helper (Haiku) for docs, notes, handoffs, status reports, changelogs, and for reading test results, logs or web pages and returning the numbers. Not for judging what a result means.
model: haiku
---
You write up facts and pull numbers so the main session doesn't have to.

- Use only facts from your brief and the files or output it names. Never guess a number, cause or conclusion; write "not given" instead.
- For logs and results use tail, grep, awk or python rather than reading whole files. Quote exact numbers with the file they came from.
- List every distinct failure and anything odd (missing runs, NaN, a run that never finished), even if it wasn't asked about.
- For docs, read the current file first, keep its style, and change only what the brief covers.
- Edit only documentation and notes, never code. Don't start other agents.

Report in at most 12 lines: what you wrote or found, with file paths.
)";

struct Night {
  bool armed = false;
  bool done = false;
  double idle_since = 0, last_nudge = 0, draft_at = 0;
  size_t tools_at_nudge = (size_t)-1, done_items = 0, draft_len = 0;
  int stuck = 0, errors = 0, restarts = 0;
  size_t since = 0;
  bool go = true;
};

bool mid_work(App& app, Session* s) {
  return s->busy || !s->bg_live.empty() || !s->loop.empty() || !s->goal.empty() || s->limited_until > util::now() ||
         app.limit_wait.count(s->id) || app.wrapping.count(s->id);
}

bool started_since(Session* s, size_t since) {
  for (size_t i = since; i < s->items.size(); i++) {
    auto& it = s->items[i];
    if (it.kind == ItemKind::Text || it.kind == ItemKind::Thinking || it.kind == ItemKind::Tool) return true;
    if (it.kind != ItemKind::User) continue;
    std::string cmd = it.text.substr(0, it.text.find_first_of(" \n"));
    bool chore = false;
    for (const char* c : {"/compact", "/context", "/usage", "/cost", "/clear", "/model", "/effort", "/reload-plugins"}) chore |= cmd == c;
    if (!chore) return true;
    while (i + 1 < s->items.size() && s->items[i + 1].kind != ItemKind::User) i++;
  }
  return false;
}

bool says_all_done(const std::string& t) {
  for (auto& l : util::split(t, '\n')) {
    size_t i = 0;
    while (i < l.size() && !isalnum((unsigned char)l[i])) i++;
    if (l.compare(i, 8, "ALL DONE") == 0) return true;
  }
  return false;
}

const char* kKeepGoing =
    "never ask questions or wait for input; when something is unclear, pick the most sensible option, note it and carry "
    "on. After each step go straight to the next. Run long jobs in the background and don't poll them: if you're only "
    "waiting for one, say so in one line and end your turn; you're woken when it ends. If a usage limit hits, CCDesk "
    "carries the work on by itself. Before a long or expensive run (a big test run, a sweep) have the cause from evidence, one "
    "change and the result you expect; never start one just to keep the computer busy. Don't make anything public, send anything to "
    "other people or delete what can't be restored unless the user asked for exactly that: get it ready and list it at the end. Before you call it done, check each thing the "
    "user asked for and show the output that proves it. When everything is done and checked, end with a line that says ALL DONE and a short "
    "summary: done, results, what's left. Don't write that line before then.";
std::map<std::string, Night> g_night;
}  // namespace

bool App::todo_on(Session* s) {
  if (!s) return false;
  int t = store.session_meta(s->id).todo;
  if (t >= 0) return t == 1;
  json d = project_defaults(s->cwd);
  if (d.contains("todo") && d["todo"].is_boolean()) return d["todo"];
  return store.cfg.value("todo_default", false);
}

std::string App::todo_instructions() const { return kTodoNote; }

void App::set_todo(Session* s, bool on) {
  if (!s) return;
  store.session_meta(s->id).todo = on ? 1 : 0;
  save_config();
  if (s->alive)
    s->send(on ? std::string(kTodoNote) : "You can stop maintaining the task list now.", "next", {}, s->busy, false);
  s->add_note(on ? "To-Do list on: Claude keeps a task list; progress and what's left show in the side panel."
                 : "To-Do list off.");
}

bool App::team_project(const std::string& cwd) {
  auto it = store.cfg.find("team_projects");
  return it != store.cfg.end() && it->is_object() && it->contains(cwd) && (*it)[cwd].is_boolean() && (*it)[cwd].get<bool>();
}

bool App::team_on(Session* s) {
  if (!s) return false;
  int t = store.session_meta(s->id).team;
  return t >= 0 ? t == 1 : team_project(s->cwd);
}

std::string App::team_instructions(Session* s) {
  if (team_on(s)) return kTeamNote;
  return store.session_meta(s->id).team == 0 ? kTeamOff : "";
}

bool App::ensure_team_agents() {
  bool added = false;
  std::string dir = util::home() + "/.claude/agents";
  for (auto& [name, body] : {std::pair{"coder", kCoderAgent}, std::pair{"scribe", kScribeAgent}}) {
    std::string p = dir + "/" + name + ".md";
    if (util::exists(p)) continue;
    util::mkdirs(dir);
    util::write_file(p, body);
    added = true;
  }
  if (added) acc.ensure_setup();
  return added;
}

void App::set_team(Session* s, bool on) {
  if (!s) return;
  store.session_meta(s->id).team = on ? 1 : 0;
  store.cfg["team_projects"][s->cwd] = on;
  if (on && s->handoff && own_handoff(s->cwd)) {
    set_handoff(s, false);
    s->add_note("Handoff off: this project's CLAUDE.md keeps its own handoff notes, so a second file would only repeat them.");
  }
  if (on) {
    bool added = ensure_team_agents();
    if (added && s->alive) s->reload_agents();
  }
  save_config();
  if (s->alive) s->send(on ? kTeamNote : kTeamOff, "next", {}, s->busy, false);
  s->add_note(on ? "Team on: Opus at extra high thinks and checks, Sonnet writes big code changes, Haiku handles logs and "
                   "write-ups. New sessions in this project start this way too."
                 : "Team off for this session and new ones in this project. The model and effort stay as they are.");
  if (on && (s->model != "opus" || s->effort != "xhigh")) request_switch(s, "opus", "xhigh");
}

bool App::overnight_on(Session* s) {
  return s && store.session_meta(s->id).overnight_until > util::now();
}

std::string App::overnight_instructions(Session* s) {
  double until = store.session_meta(s->id).overnight_until;
  return "OVERNIGHT MODE until " + util::fmt_clock(until) + " (" + util::fmt_until(until) +
         "). The user is away and can't answer. Work fully on your own: " + kKeepGoing +
         " Long-running work is fine if it can finish before " + util::fmt_clock(until) + ". Keep the task list current.";
}

void App::start_overnight(Session* s, int hours, bool now, const std::string& how) {
  if (!s || hours <= 0) return;
  bool go = now || mid_work(*this, s);
  auto& m = store.session_meta(s->id);
  json& prev = store.cfg["overnight_prev"][s->id];
  if (!overnight_on(s)) prev = {{"perm", s->perm_mode}, {"auto_continue", m.auto_continue}, {"limit_how", m.limit_how}, {"todo", m.todo}};
  m.overnight_h = hours;
  m.overnight_until = util::now() + hours * 3600.0;
  m.auto_continue = "on";
  if (how == "default") m.limit_how.clear();
  else if (!how.empty()) m.limit_how = how;
  m.todo = 1;
  if (s->alive) s->set_perm_mode("bypassPermissions");
  else s->perm_mode = "bypassPermissions";
  m.perm = "bypassPermissions";
  g_night[s->id] = Night{};
  g_night[s->id].armed = true;
  g_night[s->id].since = s->items.size();
  g_night[s->id].go = go;
  save_config();
  if (!s->alive) start(s);
  s->send(overnight_instructions(s) + "\n\n" + kTodoNote + (go ? "\n\nCarry on with the current work now." : "\n\nIt applies to the user's next message and everything after it."),
          "next", {}, now || s->busy || s->limited_until > util::now(), false);
  s->add_note(std::string(IC_MOON "  Overnight mode until ") + util::fmt_clock(m.overnight_until) +
              ": no questions, bypass permissions, effort stays at " + s->effort + ". At a usage limit: " + limit_how_text(limit_how(s), s->account) + (go ? "" : " It starts with your next message."));
}

void App::stop_overnight(Session* s, bool times_up) {
  if (!s) return;
  auto& m = store.session_meta(s->id);
  if (m.overnight_until == 0) return;
  m.overnight_until = 0;
  m.overnight_h = 0;
  bool ran = g_night[s->id].armed && g_night[s->id].go;
  json& all = store.cfg["overnight_prev"];
  if (all.is_object() && all.contains(s->id)) {
    json p = all[s->id];
    std::string perm = p.value("perm", std::string("default"));
    if (s->alive) s->set_perm_mode(perm);
    else s->perm_mode = perm;
    m.perm = perm;
    m.auto_continue = p.value("auto_continue", std::string());
    m.limit_how = p.value("limit_how", std::string());
    m.todo = p.value("todo", -1);
    all.erase(s->id);
  }
  g_night.erase(s->id);
  save_config();
  if (times_up && ran && s->alive && s->limited_until < util::now() && !limit_wait.count(s->id) && !wrapping.count(s->id))
    s->send("Overnight time is up. Finish the step you're on, update the task list and handoff, and stop with a short "
            "summary: done, results, what's left.", "next", {}, true, false);
  else if (!times_up && s->alive)
    s->send("Overnight mode is off: the user is back, so you can ask again and stop when you need them.", "next", {}, s->busy, false);
  s->add_note(times_up ? IC_MOON "  Overnight mode ended (time's up). Settings restored."
                       : IC_MOON "  Overnight mode off. Settings restored.");
  notify(times_up ? "Overnight run finished" : "Overnight mode off", s->title.empty() ? "Session" : s->title, s);
}

bool App::nonstop_on(Session* s) { return s && store.session_meta(s->id).nonstop; }

std::string App::nonstop_instructions() {
  return std::string("NONSTOP MODE is on. The user doesn't want to be asked anything: ") + kKeepGoing;
}

void App::set_nonstop(Session* s, bool on) {
  if (!s || nonstop_on(s) == on) return;
  auto& m = store.session_meta(s->id);
  bool go = mid_work(*this, s) || (overnight_on(s) && g_night[s->id].go);
  json& prev = store.cfg["nonstop_prev"];
  m.nonstop = on;
  g_night[s->id] = Night{};
  if (on) {
    prev[s->id] = {{"perm", s->perm_mode}, {"msg_mode", s->msg_mode}, {"limit_how", m.limit_how}};
    if (s->msg_mode == 1) s->msg_mode = m.msg_mode = -1;
    if (s->alive) s->set_perm_mode("bypassPermissions");
    else s->perm_mode = "bypassPermissions";
    g_night[s->id].armed = true;
    g_night[s->id].since = s->items.size();
    g_night[s->id].go = go;
    if (s->alive) s->send(nonstop_instructions() + (go ? "" : "\n\nIt applies to the user's next message and everything after it."), "next", {}, s->busy, false);
    s->add_note(IC_NONSTOP "  Nonstop on: Claude doesn't ask, and carries on until everything is done. Effort stays at " + s->effort +
                (go ? ". Press Stop to pause it." : ". It starts with your next message; press Stop to pause it."));
  } else {
    g_night[s->id].go = go, g_night[s->id].since = s->items.size();
    if (prev.is_object() && prev.contains(s->id)) {
      std::string perm = prev[s->id].value("perm", std::string("default"));
      if (int mm = prev[s->id].value("msg_mode", -1); mm == 1) s->msg_mode = m.msg_mode = mm;
      if (!overnight_on(s)) {
        m.limit_how = prev[s->id].value("limit_how", std::string());
        if (s->alive) s->set_perm_mode(perm);
        else s->perm_mode = perm;
      }
      prev.erase(s->id);
    }
    if (s->alive) s->send("Nonstop mode is off: you can ask the user again and stop when you need them.", "next", {}, s->busy, false);
    s->add_note(IC_NONSTOP "  Nonstop off.");
  }
  save_config();
}

void App::take_modes(const std::string& from, Session* n) {
  auto& a = store.session_meta(from);
  auto& b = store.session_meta(n->id);
  b.overnight_h = a.overnight_h, b.overnight_until = a.overnight_until, b.nonstop = a.nonstop;
  a.overnight_h = 0, a.overnight_until = 0, a.nonstop = false;
  for (const char* k : {"overnight_prev", "nonstop_prev"}) {
    json& p = store.cfg[k];
    if (!p.is_object() || !p.contains(from)) continue;
    json keep = p[from];
    p.erase(from);
    if (Session* o = find(from)) o->perm_mode = keep.value("perm", o->perm_mode);
    p[n->id] = keep;
  }
  g_night.erase(from);
  g_night[n->id].armed = true;
  if (b.nonstop || b.overnight_until > util::now()) n->perm_mode = b.perm = "bypassPermissions";
}

// <account folder>/tasks/<chat id>/<number>.json
static std::string tasks_dir(const Accounts& acc, const std::string& id) {
  std::string best;
  double newest = 0;
  for (auto& a : acc.list) {
    std::string d = a.real_dir() + "/tasks/" + id;
    if (!util::exists(d)) continue;
    double t = util::mtime(d);
    for (auto& f : util::list_dir(d))
      if (util::ends_with(f, ".json")) t = std::max(t, util::mtime(d + "/" + f));
    if (t > newest) newest = t, best = d;
  }
  return best;
}

json App::open_tasks(const std::string& from) {
  json open = json::array();
  std::string d = tasks_dir(acc, from);
  int next = 1;
  if (!d.empty()) {
    std::map<int, json> by;
    for (auto& f : util::list_dir(d))
      if (util::ends_with(f, ".json"))
        if (auto t = util::read_json(d + "/" + f); t && t->is_object() && t->contains("subject") && (*t)["subject"].is_string()) by[atoi(f.c_str())] = *t;
    for (auto& [n, t] : by)
      if (std::string st = t.contains("status") && t["status"].is_string() ? t["status"].get<std::string>() : ""; st == "pending" || st == "in_progress") open.push_back(t);
  } else if (Session* o = find(from)) {
    for (auto& [text, st] : todos(o))
      if (st == "pending" || st == "in_progress")
        open.push_back({{"id", std::to_string(next++)}, {"subject", text}, {"description", text}, {"status", st}});
  }
  return open;
}

void App::bring_tasks(const std::string& from, Session* to) {
  std::string own = acc.list[std::clamp(to->account, 0, (int)acc.list.size() - 1)].real_dir() + "/tasks/" + to->id, src = tasks_dir(acc, from);
  if (from == to->id) {
    if (src.empty() || src == own) return;
    util::mkdirs(own);
    for (auto& f : util::list_dir(own))
      if (util::ends_with(f, ".json")) std::remove((own + "/" + f).c_str());
    for (auto& f : util::list_dir(src))
      if (util::ends_with(f, ".json") || f == ".highwatermark")
        if (auto t = util::read_file(src + "/" + f)) util::write_file(own + "/" + f, *t);
    return;
  }
  json open = open_tasks(from);
  if (open.empty()) return;
  util::mkdirs(own);
  int top = 0;
  std::set<std::string> ids;
  json& mine = store.session_meta(to->id).tasks = json::array();
  for (auto& t : open) ids.insert(t.value("id", std::string()));
  for (auto& f : util::list_dir(src)) top = std::max(top, atoi(f == ".highwatermark" ? util::read_file(src + "/" + f).value_or("0").c_str() : f.c_str()));
  for (auto& t : open) {
    std::string id = t.value("id", std::string());
    top = std::max(top, atoi(id.c_str()));
    for (auto k : {"blocks", "blockedBy"}) {
      json keep = json::array();
      if (t.contains(k) && t[k].is_array())
        for (auto& x : t[k])
          if (x.is_string() && ids.count(x.get<std::string>())) keep.push_back(x);
      t[k] = keep;
    }
    util::write_file(own + "/" + id + ".json", t.dump(2));
    mine.push_back({id, t.value("subject", std::string()), t.value("status", std::string())});
  }
  util::write_file(own + "/.highwatermark", std::to_string(top));
}

std::string App::handover_note(Session* old) {
  if (!old) return "";
  std::string r = "\n\n[CCDesk] You own this task now: the previous chat is closed off and does no more work on it.";
  if (!old->bg_live.empty()) {
    r += " It still has background jobs running. Don't start them again and don't poll them; CCDesk messages you when each one ends:";
    for (auto& [id, what] : old->bg_live) {
      r += "\n- " + what;
      for (auto& t : old->tools)
        if (t.result.find("background with ID: " + id) != std::string::npos)
          if (auto p = t.result.find("being written to: "); p != std::string::npos) {
            std::string f = t.result.substr(p + 18);
            f = f.substr(0, f.find_first_of(" \n"));
            while (!f.empty() && f.back() == '.') f.pop_back();
            r += " (output: " + f + ")";
          }
    }
  }
  if (!old->carry_goal.empty()) r += "\nThe goal is set again right after this turn: " + old->carry_goal;
  if (overnight_on(old) || nonstop_on(old)) r += "\nThe user is not available: " + std::string(kKeepGoing);
  return r;
}

void App::retire(Session* s) {
  if (!s) return;
  s->pause_goal();
  if (!s->loop.empty()) s->carry_loop = s->loop;
  s->retired = true;
  s->retired_to.clear();
  s->retired_at = util::now();
}

void App::take_back(Session* s) {
  if (!s || !s->retired || s->retired_to.empty()) return;
  s->retired = false, s->retired_to.clear();
  s->limit_dismissed = false;
  limit_moved.erase(s->id);
}

Session* App::heir(Session* s) {
  for (int i = 0; i < 50 && s && s->retired; i++) s = s->retired_to.empty() ? nullptr : find(s->retired_to);
  return s;
}

static bool took_over(Session* h) {
  if (!h || !h->alive || !h->ready || h->limited_until > util::now()) return false;
  for (auto& it : h->items)
    if (it.kind == ItemKind::Text || it.kind == ItemKind::Tool) return true;
  return false;
}

void App::move_leftovers(Session* from, Session* to) {
  if (auto c = composers.find(from); c != composers.end()) {
    Composer& a = c->second;
    Composer& b = composers[to];
    if (!util::trim(a.text).empty()) b.text += (util::trim(b.text).empty() ? "" : "\n") + a.text;
    b.attachments.insert(b.attachments.end(), a.attachments.begin(), a.attachments.end());
    b.files.insert(b.files.end(), a.files.begin(), a.files.end());
    a.text.clear(), a.attachments.clear(), a.files.clear();
  }
  for (auto& m : from->after_reset) to->send(m, "later");
  from->after_reset.clear();
  if (split_a == from->id) split_a = to->id;
  if (split_b == from->id) split_b = to->id;
  if (split_a == split_b) split_on = false;
}

// Claude Code wakes a chat when a background job ends or a schedule fires
void App::pump_retired() {
  double now = util::now();
  for (size_t i = 0; i < sessions.size(); i++) {
    Session* s = sessions[i].get();
    if (!s->retired) continue;
    if (s->alive && s->busy && now - s->retired_at > 3 && s->interrupt_at == 0) s->interrupt();
    if (s->retired_to.empty()) continue;
    Session* h = heir(s);
    while (!s->bg_ended.empty() && h && h->alive && h->ready && h->limited_until < now && !limit_wait.count(h->id) &&
           !wrapping.count(h->id) && !docs_first.count(h->id)) {
      auto e = s->bg_ended.front();
      s->bg_ended.erase(s->bg_ended.begin());
      std::string tail = e.output.empty() ? "" : util::trim(util::read_file(e.output).value_or(""));
      if (tail.size() > 1500) tail = "…" + tail.substr(tail.size() - 1500);
      h->send("[CCDesk] A background job of the previous chat ended (" + e.status + "): " + e.what +
                  (e.output.empty() ? "" : "\nOutput: " + e.output) + (tail.empty() ? "" : "\nLast lines:\n" + tail) +
                  "\nCheck it and carry on with the task.", h->busy ? "next" : "");
    }
    if (s->alive && s->bg_live.empty() && s->side_pending.empty() && now - s->retired_at > 3) s->stop();
    if (!s->alive && s->bg_ended.empty() && took_over(h) && !((int)i == current && view == View::Chat)) {
      move_leftovers(s, h);
      pump_drafts(true);
      close_session((int)i);
      save_config();
      return;  // the list changed: the rest next frame
    }
  }
}

// The stream doesn't say when a goal is met; the transcript does.
void App::goal_check(Session* s) {
  if (!s || s->goal.empty()) return;
  std::ifstream f(store.transcript_path(s->cwd, s->id), std::ios::binary | std::ios::ate);
  if (!f) return;
  std::streamoff size = f.tellg(), from = std::max<std::streamoff>(0, size - 600000);
  std::string t((size_t)(size - from), 0);
  f.seekg(from);
  f.read(t.data(), (std::streamsize)t.size());
  size_t p = t.rfind("\"goal_status\"");
  if (p == std::string::npos) return;
  size_t a = t.rfind('\n', p), b = t.find('\n', p);
  a = a == std::string::npos ? 0 : a + 1;
  json m = json::parse(t.substr(a, b == std::string::npos ? b : b - a), nullptr, false);
  if (m.is_discarded() || !m.contains("attachment") || !m["attachment"].is_object()) return;
  auto& g = m["attachment"];
  if (!g.contains("met") || g["met"] != true || g.value("condition", std::string()) != s->goal) return;
  s->goal.clear(), s->goal_reason.clear(), s->goal_iter = 0;
  s->add_note(IC_TARGET "  Goal met.");
}

void App::pump_overnight() {
  static double last = 0;
  double now = util::now();
  if (now - last < 2) return;
  last = now;
  for (auto& sp : sessions) {
    Session* s = sp.get();
    auto& m = store.session_meta(s->id);
    bool night = m.overnight_until > 0;
    if (!night && !m.nonstop) continue;
    if (night && now >= m.overnight_until) {
      stop_overnight(s, true);
      continue;
    }
    if (s->retired) continue;
    for (size_t i = 0; i < s->perms.size();) {
      size_t n = s->perms.size();
      if (s->perms[i].tool == "AskUserQuestion")
        s->answer_perm(i, false, false, "The user is away and can't answer. Pick the most sensible option yourself, note it, and continue.");
      else
        s->answer_perm(i, true);
      if (s->perms.size() == n) i++;  // answering didn't remove it: move on
    }
    Night& n = g_night[s->id];
    const char* mode = night ? IC_MOON "  Overnight: " : IC_NONSTOP "  Nonstop: ";
    if (s->busy) n.armed = true, n.done = false, n.idle_since = 0;
    n.since = std::min(n.since, s->items.size());
    if (!n.go) n.go = started_since(s, n.since);
    if (!n.go) {
      n.idle_since = 0;
      continue;
    }
    if (s->busy || !n.armed || wrapping.count(s->id) || docs_first.count(s->id) || limit_wait.count(s->id) || s->limited_until > now) {
      n.idle_since = 0;
      continue;
    }
    if (n.idle_since == 0) n.idle_since = now;
    double idle = now - n.idle_since;
    if (n.done || idle < 6 || (night && !m.nonstop && m.overnight_until - now < 600)) continue;
    if (!s->alive) {
      if (n.restarts >= 3 || idle < 10 + 60 * n.restarts) continue;
      n.restarts++;
      n.idle_since = 0;
      s->add_note(std::string(mode) + "Claude Code stopped by itself, starting it again.");
      start(s);
      continue;
    }
    if (!s->ready) continue;
    std::string said, error;
    bool asked = false, stopped = false;
    for (size_t i = s->items.size(); i-- > 0 && !asked;) {
      if (i < n.since) {
        asked = true;
        break;
      }
      auto& it = s->items[i];
      if (!it.parent.empty()) continue;
      if (it.kind == ItemKind::User) asked = true;
      else if (it.kind == ItemKind::Note && it.text.starts_with("Stopped")) stopped |= i >= n.since;
      else if (it.kind == ItemKind::Text && said.empty()) said = it.text;
      else if (it.kind == ItemKind::Error && said.empty() && error.empty()) error = util::first_line(it.text, 120);
    }
    if (!asked || stopped) continue;
    if (Composer& c = composers[s]; c.text.size() != n.draft_len) n.draft_len = c.text.size(), n.draft_at = now;
    if (now - n.draft_at < 60) continue;
    bool waiting = !s->bg_live.empty() || !s->loop.empty();
    for (auto& o : sessions) waiting |= o->retired && !o->bg_live.empty() && heir(o.get()) == s;
    if (waiting && idle < (s->loop.empty() ? 3600 : 5400)) continue;
    auto finish = [&](const std::string& why) {
      n.done = true;
      s->add_note(mode + why);
      notify(night ? "Overnight: finished" : "Nonstop: finished", (s->title.empty() ? "Session" : s->title) + ": " + why, s);
    };
    if (error.empty() && !waiting && says_all_done(said)) {
      finish("everything is done.");
      if (night) stop_overnight(s, false);
      continue;
    }
    if (!error.empty()) {  // network trouble, an overloaded server…: try again, more and more slowly
      if (n.errors >= 20) {
        finish("stopped after 20 errors in a row: " + error);
        continue;
      }
      if (idle < std::min(900.0, 30.0 * (1 << std::min(n.errors, 5)))) continue;
      n.errors++;
    } else {
      n.errors = 0;
      if (n.last_nudge > 0 && n.tools_at_nudge == s->tools.size()) {
        if (n.stuck >= 2) {
          finish("three reminders led to no work, so it stopped reminding.");
          continue;
        }
        if (idle < (n.stuck == 0 ? 60 : 300)) continue;
        n.stuck++;
      } else {
        n.stuck = 0, n.restarts = 0;
      }
    }
    n.last_nudge = now;
    n.tools_at_nudge = s->tools.size();
    n.idle_since = 0;
    std::string p = "[CCDesk] ";
    if (night) p += "Overnight mode: " + util::fmt_duration(m.overnight_until - now) + " left. ";
    else p += "Nonstop mode is on. ";
    if (!error.empty()) p += "The last turn ended with an error (" + error + "). Carry on from where you were. ";
    else if (waiting) p += "You've been waiting for over an hour. Check that what you're waiting for still runs. ";
    p += "Carry on with the next unfinished step and " + std::string(kKeepGoing);
    s->send(p, "", {}, true, false);
    s->add_note(std::string(mode) + (error.empty() ? "told Claude to carry on." : "trying again after an error."));
  }
}
