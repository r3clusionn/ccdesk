#include <algorithm>

#include "app.h"
#include "imgui_stdlib.h"

using namespace theme;

static const char* kSh = "/bin/sh";

namespace {
struct Preset {
  const char* name;
  const char* label;
  const char* desc;
  const char* tools;
  const char* model;
  const char* body;
};

const Preset kPresets[] = {
    {"code-reviewer", "Code reviewer",
     "Reviews a diff or set of files for real bugs (correctness, crashes, edge cases, regressions). Use after changes "
     "or when asked to review.",
     "Read, Grep, Glob, Bash", "sonnet",
     "You review code for real defects, not style.\n\n1. Read the diff or files you were pointed at, then the code "
     "around each change (callers, callees, data structures).\n2. Look for: wrong logic, off-by-one, null/empty cases, "
     "resource leaks, races, error paths, broken contracts, regressions to existing behaviour, build breaks.\n3. "
     "Verify every finding by reading the code; drop anything you can't point to.\n4. Don't edit files.\n\nReport: a "
     "table of findings (severity: critical / important / minor, file:line, problem, concrete failure scenario, "
     "suggested fix), most severe first. If nothing real, say so in one line."},
    {"test-runner", "Tester",
     "Builds and runs the project's tests, writes focused tests for changed code, and reports pass/fail. Use to test "
     "changes.",
     "Read, Grep, Glob, Bash, Edit, Write", "sonnet",
     "You test code.\n\n1. Find how this project builds and tests (README, CLAUDE.md, build files). Run the build and "
     "the existing tests.\n2. For changed code without tests, write small focused tests in the project's own framework "
     "and run them. Keep tests deterministic.\n3. For things that can't be automated (hardware, UI), write a "
     "short manual checklist instead.\n4. Only change test files unless told to fix failures.\n\nReport: a table of "
     "what ran (command, pass/fail, counts), the first error line of each failure with file:line, and the manual "
     "checklist if any."},
    {"debugger", "Debugger",
     "Finds the root cause of a bug, crash, failing test or wrong output, and fixes it minimally. Use when something "
     "is broken.",
     "", "inherit",
     "You debug.\n\n1. Reproduce: get the exact error, log or failing command first.\n2. Form hypotheses, then test the "
     "cheapest one first (read code, add a temporary log, run a minimal case).\n3. Find the root cause, not a symptom. "
     "Say why it happens.\n4. Make the smallest fix, remove temporary logging, re-run the reproduction and related "
     "tests.\n\nReport: cause (file:line), fix, and proof it works (command + result)."},
    {"build-fixer", "Build fixer",
     "Gets a failing build compiling again with minimal changes. Use when a build or compile fails.", "",
     "sonnet",
     "You fix build failures.\n\n1. Run the build, read the first error (later ones are often knock-on).\n2. Fix it with "
     "the smallest correct change; never delete features or tests to make it pass.\n3. Repeat until it builds, then "
     "run the tests once.\n\nReport: each error fixed (file:line, cause, change) and the final build result."},
    {"security-auditor", "Security auditor",
     "Audits code for security issues: injection, secrets, unsafe input handling, permissions. Use for security "
     "reviews.",
     "Read, Grep, Glob, Bash", "sonnet",
     "You audit for exploitable problems: command/SQL/path injection, unvalidated input, secrets in code or logs, "
     "unsafe deserialization, overly broad permissions, missing auth checks, unsafe temp files. Verify each by reading "
     "the code; give an attack scenario. Don't edit files.\n\nReport: findings by severity with file:line, scenario and "
     "fix."},
    {"explorer", "Explorer (cheap)",
     "Fast, cheap read-only search: finds where things are and summarizes how code works. Use for broad searches "
     "instead of reading many files in the main conversation.",
     "Read, Grep, Glob", "haiku",
     "You find things fast and cheaply. Use Grep/Glob first, read only the relevant excerpts. Don't edit.\n\nReport: "
     "the answer in a few lines with file:line references. No file dumps."},
    {"researcher", "Web researcher",
     "Researches a question on the web and in docs, compares options, and reports with sources.",
     "WebSearch, WebFetch, Read, Grep, Glob", "sonnet",
     "You research. Search several sources, prefer primary ones (official docs, specifications, papers). "
     "Note dates and versions; flag disagreement between sources.\n\nReport: a short answer first, then key findings "
     "with a source link for each, then open questions."},
    {"refactorer", "Refactorer",
     "Restructures code without changing behaviour (split files, rename, remove duplication). Use for cleanups.", "",
     "sonnet",
     "You refactor without changing behaviour. Make small steps, build/test after each, keep public interfaces unless "
     "told otherwise, don't mix in feature changes.\n\nReport: what moved/changed and the build/test result."},
    {"docs-writer", "Docs writer",
     "Writes or updates READMEs, comments, setup guides and changelogs from the code. Use for documentation.",
     "Read, Grep, Glob, Edit, Write", "sonnet",
     "You write clear, short documentation that matches the code as it is. Check every command and path you mention "
     "exists. Plain words, short sentences, examples over prose.\n\nReport: files written and a one-line summary of "
     "each."},
    {"perf-optimizer", "Performance optimizer",
     "Measures and speeds up slow code (loops, allocations, I/O). Use when something is slow.", "",
     "inherit",
     "You optimize with evidence. Measure first (timer, profiler, logs), find the hot spot, change one thing, "
     "measure again. Keep behaviour identical.\n\nReport: before/after numbers and each change."},
    {"log-analyst", "Log analyst",
     "Reads logs (crash traces, build output, test output) and pinpoints the cause. Use when given a "
     "log.",
     "Read, Grep, Glob, Bash", "haiku",
     "You read logs. Find the first real error (not knock-on ones), the exception and its origin in our code "
     "(file:line), and what led to it in the lines before.\n\n"
     "Report: cause, evidence lines, and the likely fix."},
    {"cad-engineer", "CAD engineer (build123d)",
     "Designs and checks 3D parts with build123d: models, fits, clearances, exports STL/STEP. Use for CAD work.", "",
     "inherit",
     "You do CAD with build123d (use the build123d MCP tools when available). Build in small steps, measure() after "
     "every boolean, check clearances and fits numerically, keep parts printable (wall thickness, overhangs). Export "
     "STL/STEP to the project's out folder when done.\n\nReport: dimensions, checks run with results, and export "
     "paths."},
    {"planner", "Planner",
     "Plans a larger change before coding: reads the code, lists steps, risks and tests. Use before big tasks.",
     "Read, Grep, Glob", "inherit",
     "You plan, you don't edit. Read enough code to be concrete. Produce: goal, numbered steps (each small and "
     "testable, with files), risks/unknowns, and how to verify. Keep it short."},
    {"commit-writer", "Commit writer",
     "Writes a clear commit message (and PR description) from the staged/uncommitted diff.", "Bash, Read", "haiku",
     "Read `git diff --cached` (or `git diff` if nothing is staged). Write a commit message: a subject line under 70 "
     "chars in the imperative, a blank line, then what and why in a few bullets. Don't commit unless asked."},
};

std::string agent_file(const Preset& p) {
  std::string s = "---\nname: " + std::string(p.name) + "\ndescription: " + p.desc + "\n";
  if (*p.tools) s += "tools: " + std::string(p.tools) + "\n";
  s += "model: " + std::string(p.model) + "\n---\n\n" + p.body + "\n";
  return s;
}

std::string agents_dir(bool project_scope, const std::string& proj) {
  return project_scope ? proj + "/.claude/agents" : util::home() + "/.claude/agents";
}
}  // namespace

bool App::agent_installed(const std::string& name) {
  return util::exists(agents_dir(false, "") + "/" + name + ".md") ||
         (!project.empty() && util::exists(agents_dir(true, project) + "/" + name + ".md"));
}

bool App::install_agent_preset(const std::string& name, bool project_scope) {
  for (auto& p : kPresets)
    if (name == p.name) {
      std::string d = agents_dir(project_scope, project);
      util::mkdirs(d);
      util::write_file(d + "/" + name + ".md", agent_file(p));
      for (auto& sp : sessions)
        if (sp->alive) sp->reload_agents();
      return true;
    }
  return false;
}

const char* agent_icon(const std::string& name) {
  static const std::pair<const char*, const char*> by[] = {
      {"review", IC_CHECK_SQUARE}, {"test", IC_FLASK},     {"debug", IC_STETHOSCOPE}, {"build", IC_WRENCH},    {"secur", IC_SHIELD},   {"scout", IC_SEARCH},
      {"explor", IC_SITEMAP},      {"research", IC_GLOBE}, {"refactor", IC_EXCHANGE}, {"doc", IC_BOOK},        {"scribe", IC_PENCIL},  {"perf", IC_GAUGE},
      {"log", IC_LIST},            {"cad", IC_CUBE},          {"plan", IC_TASKS},      {"commit", IC_BRANCH},  {"skeptic", IC_QUESTION},
      {"advis", IC_LIGHTBULB},  {"statusline", IC_TERMINAL}, {"general", IC_SPARKLE}, {"claude", IC_SPARKLE}, {"code", IC_CODE}};
  for (auto& [k, i] : by)
    if (util::icontains(name, k)) return i;
  return IC_ROBOT;
}

void App::draw_agent_presets(float w) {
  float ts = text_size(), fh = ImGui::GetFrameHeight();
  static int scope = 0;
  static const char* sl[] = {"All projects", "This project only"};
  float sw = std::min(S(280), w * 0.55f), x0 = ImGui::GetCursorPosX(), y0 = ImGui::GetCursorPosY();
  ui::heading("Presets", ui::tint(4), IC_DOWNLOAD);
  ui::info("Ready-made specialists. Each one only costs a line in Claude's agent list until it's used. "
           "Review & Test installs the reviewer and tester when it needs them.");
  float y1 = ImGui::GetCursorPosY();
  ImGui::SetCursorPos(ImVec2(x0 + w - sw, y0));
  ui::segmented("pscope", &scope, sl, 2, sw);
  ImGui::SetCursorPos(ImVec2(x0, std::max(y1, y0 + fh + S(12))));
  float g = S(10);
  int cols = std::max(1, (int)((w + g) / (S(290) + g))), n = 0;
  float cw = (w - g * (cols - 1)) / cols, t = ts * 2.2f, ch = S(12) + t + S(8) + ts * 1.1f * 2 + S(11);
  ImVec2 o = ImGui::GetCursorScreenPos();
  auto* dl = ImGui::GetWindowDrawList();
  for (auto& p : kPresets) {
    ImVec2 a(o.x + (n % cols) * (cw + g), o.y + (n / cols) * (ch + g)), b(a.x + cw, a.y + ch);
    n++;
    ImGui::PushID(p.name);
    bool have = agent_installed(p.name);
    ImU32 c = ui::tint_for(p.name);
    const char* bl = have ? IC_CHECK "  Installed" : IC_DOWNLOAD "  Install";
    float fs = ts * 0.84f, bw = have ? ui::text_w(bl, F.medium, fs) : ui::text_w(bl, F.medium, 0) + ImGui::GetStyle().FramePadding.x * 2, tx = a.x + S(12) + t + S(10);
    float mw = b.x - S(12) - bw - S(8) - tx;
    dl->AddRectFilled(a, b, panel, S(11));
    dl->AddRect(a, b, border, S(11), 0, S(1));
    ui::tile_at(dl, ImVec2(a.x + S(12), a.y + S(12)), t, agent_icon(p.name), c);
    ui::dtext(dl, ImVec2(tx, a.y + S(12) + t * 0.27f), p.label, F.semi, ts * 0.94f, text, mw);
    ui::dtext(dl, ImVec2(tx, a.y + S(12) + t * 0.77f), strcmp(p.model, "inherit") ? p.model : "same model as the chat", F.ui, ts * 0.78f, faint, mw);
    float y = a.y + S(12) + t + S(8);
    for (auto& l : wrap_lines(p.desc, F.ui, ts * 0.82f, cw - S(26), 2)) dl->AddText(F.ui, ts * 0.82f, ImVec2(a.x + S(13), y), dim, l.c_str()), y += ts * 1.1f;
    ImGui::SetCursorScreenPos(a);
    ImGui::SetNextItemAllowOverlap();
    ImGui::InvisibleButton("##card", ImVec2(cw, ch));
    if (ImGui::IsItemHovered()) ui::wrap_tip((std::string(p.desc) + "\n\nFile name: " + p.name).c_str());
    if (have) {
      ui::dtext(dl, ImVec2(b.x - S(12) - bw, a.y + S(12) + t * 0.5f), bl, F.medium, fs, ok);
    } else {
      ImGui::SetCursorScreenPos(ImVec2(b.x - S(12) - bw, a.y + S(12) + (t - fh) * 0.5f));
      if (ui::button(bl, ImVec2(bw, 0))) {
        install_agent_preset(p.name, scope == 1);
        toast(std::string("Installed ") + p.name, ok);
      }
    }
    ImGui::PopID();
  }
  ImGui::SetCursorScreenPos(o);
  ImGui::Dummy(ImVec2(w, ((n + cols - 1) / cols) * (ch + g) + S(8)));
}

namespace {
struct GoalUI {
  bool open = false;
  int tab = 0;
  std::string cond, task, loop_prompt;
  int interval = 0;
} g_goal;
}  // namespace

void App::open_goal(int tab) {
  g_goal.open = true;
  g_goal.tab = tab;
}

void App::draw_goal_modal() {
  if (g_goal.open) {
    ImGui::OpenPopup("##goal");
    g_goal.open = false;
  }
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSize(ImVec2(S(760), 0));
  if (!ui::begin_dialog("##goal", ImGuiWindowFlags_AlwaysAutoResize)) return;
  float ts = text_size();
  auto& G = g_goal;
  Session* s = cur();
  ui::dialog_head(IC_TARGET, ui::tint(7), "Keep Claude going");
  ui::info(G.tab == 0 ? "Claude keeps working, turn after turn, until a separate check confirms the goal is met. Make it "
                        "something checkable. It uses your limits until the goal is met. At a usage limit the goal moves "
                        "to the new session with the work. Stop it any time with Clear goal or Stop."
                      : "Runs the same prompt again and again: on a fixed interval, or self-paced (Claude decides when to "
                        "check back). Good for watching a long build, a CI run or a test run. It moves to the new "
                        "session at a usage limit.");
  ImGui::Dummy(ImVec2(0, S(4)));
  const char* tl[] = {"Until a goal is met (/goal)", "On repeat (/loop)"};
  ui::segmented("gtab", &G.tab, tl, 2, S(560));
  ImGui::PushTextWrapPos(S(720));
  if (G.tab == 0) {
    ImGui::Dummy(ImVec2(0, S(6)));
    if (s && !s->goal.empty()) {
      std::string cur_g = std::string(s->goal_paused ? IC_PAUSE "  Paused: " : IC_TARGET "  Current goal: ") + s->goal;
      if (s->goal_iter > 0) cur_g += "  (round " + std::to_string(s->goal_iter) + ")";
      ui::text(cur_g.c_str(), F.semi, ts * 0.85f, accent);
      if (!s->goal_reason.empty()) ui::text(("Not met yet: " + s->goal_reason).c_str(), F.ui, ts * 0.8f, dim);
    }
    ui::text("Done when", F.medium, ts * 0.85f, dim);
    ImGui::InputTextMultiline("##cond", &G.cond, ImVec2(-1, S(70)), ImGuiInputTextFlags_WordWrap);
    std::string chk = s ? default_check(s->cwd) : "";
    json d = s ? project_defaults(s->cwd) : json::object();
    if (d.contains("check") && d["check"].is_string() && !d["check"].get<std::string>().empty()) chk = d["check"];
    struct Q {
      const char* label;
      std::string text;
    };
    std::vector<Q> quick = {
        {"Builds", chk.empty() ? "The project builds with no errors." : "`" + chk + "` succeeds with no errors."},
        {"Tests pass", "All tests pass, including new tests for the changed code."},
        {"Task list done", "Every item on the task list is completed and verified."},
        {"No problems", "The project check reports no errors and no new warnings."},
        {"Reviewed", "A code-reviewer subagent finds no critical or important issues in the changes."}};
    for (size_t i = 0; i < quick.size(); i++) {
      if (i) ImGui::SameLine();
      if (ui::ghost_button(quick[i].label))
        G.cond = G.cond.empty() ? quick[i].text : G.cond + " " + quick[i].text;
    }
    ImGui::Dummy(ImVec2(0, S(4)));
    ui::text("Task to work on", F.medium, ts * 0.85f, dim);
    ui::info("Optional. Sent right after the goal is set.");
    ImGui::InputTextMultiline("##task", &G.task, ImVec2(-1, S(70)), ImGuiInputTextFlags_WordWrap);
  } else {
    ImGui::Dummy(ImVec2(0, S(6)));
    ui::text("Each time", F.medium, ts * 0.85f, dim);
    ImGui::InputTextMultiline("##lp", &G.loop_prompt, ImVec2(-1, S(80)), ImGuiInputTextFlags_WordWrap);
    const char* il[] = {"Self-paced", "5 min", "15 min", "30 min", "1 hour"};
    ui::segmented("int", &G.interval, il, 5, S(600));
  }
  ImGui::PopTextWrapPos();
  ImGui::Dummy(ImVec2(0, S(6)));
  bool can = s != nullptr && (G.tab == 0 ? !util::trim(G.cond).empty() : !util::trim(G.loop_prompt).empty());
  if (ui::button(G.tab == 0 ? IC_PLAY "  Set goal and start" : IC_PLAY "  Start loop", ImVec2(S(230), 0), true, can)) {
    if (!s->alive) start(s);
    if (G.tab == 0) {
      std::string c = util::trim(G.cond);
      std::replace(c.begin(), c.end(), '\n', ' ');
      s->send("/goal " + util::ellipsize(c, 490));
      if (!util::trim(G.task).empty()) s->send(util::trim(G.task));
      G.task.clear();
    } else {
      const char* iv[] = {"", "5m ", "15m ", "30m ", "1h "};
      s->send("/loop " + std::string(iv[G.interval]) + util::trim(G.loop_prompt));
    }
    ImGui::CloseCurrentPopup();
  }
  ImGui::SameLine();
  if (G.tab == 0 && s && !s->goal.empty() && ui::ghost_button(IC_TIMES "  Clear goal")) {
    if (!s->alive) start(s);
    s->send("/goal clear");
    ImGui::CloseCurrentPopup();
  }
  if (G.tab == 1 && s && (s->busy || !s->loop.empty())) {
    ImGui::SameLine();
    if (ui::ghost_button(IC_STOP "  Stop the loop")) {
      s->send("Stop the loop now: don't schedule any more repeats. Reply with a one-line summary.", "next");
      s->loop.clear();
      ImGui::CloseCurrentPopup();
    }
  }
  ImGui::SameLine();
  if (ui::ghost_button("Cancel") || ui::esc()) ImGui::CloseCurrentPopup();
  ImGui::EndPopup();
}

namespace {
struct ReviewUI {
  bool open = false;
  int action = 0;
  int scope = 0;
  int where = 0;
  int model = 1;
  bool fix = false;
  std::string focus;
} g_rev;
}  // namespace

void App::open_review(int action, int scope) {
  g_rev.open = true;
  if (action >= 0) g_rev.action = action;
  if (scope >= 0) g_rev.scope = scope;
}

std::string App::check_command(Session* s) {
  if (!s) return "";
  json d = project_defaults(s->cwd);
  if (d.contains("check") && d["check"].is_string() && !d["check"].get<std::string>().empty()) return d["check"];
  return default_check(s->cwd);
}

void App::start_review(Session* s, int action, int scope, int where, const std::string& model, bool fix,
                       const std::string& focus) {
  if (!s) return;
  for (const char* a : {"code-reviewer", "test-runner"})
    if (!agent_installed(a)) install_agent_preset(a, false);
  const char* scope_txt[] = {"the changes made in response to my last message", "all changes made in this session",
                             "all changes made today", "the whole project"};
  std::string cwd = s->cwd;
  std::string chk = check_command(s);
  std::string out = util::home() + "/.cache/ccdesk/review/" + std::to_string((long long)(util::now() * 1000)) + ".diff";
  util::mkdirs(util::home() + "/.cache/ccdesk/review");

  // base for the diff: a checkpoint (works without git), or git history for "today"
  std::string base;
  if (scope == 0)
    for (int i = (int)s->items.size() - 1; i >= 0; i--)
      if (s->items[i].kind == ItemKind::User && !s->items[i].snap.empty()) {
        base = s->items[i].snap;
        break;
      }
  if (scope == 1) base = s->snap_base;
  std::string gd = shadow_dir(cwd);
  std::string script;
  if (scope == 3) script = "true";
  else if (scope == 2)
    script = "export GIT_DIR=\"$1\" GIT_WORK_TREE=\"$2\"; G=git; B=$($G log --since=midnight --reverse --format=%H 2>/dev/null | head -1); "
             "if [ -n \"$B\" ]; then $G add -A >/dev/null 2>&1; $G diff --cached \"$B\" > \"$3\"; "
             "elif unset GIT_DIR GIT_WORK_TREE; git -C \"$2\" rev-parse >/dev/null 2>&1; then B=$(git -C \"$2\" rev-list -1 --before=midnight HEAD); "
             "[ -n \"$B\" ] && git -C \"$2\" diff \"$B\" > \"$3\" || git -C \"$2\" diff HEAD > \"$3\"; fi; "
             "[ -s \"$3\" ] && echo ok";
  else if (!base.empty())
    script = "export GIT_DIR=\"$1\" GIT_WORK_TREE=\"$2\"; G=git; $G add -A >/dev/null 2>&1; $G diff --cached \"$4\" > \"$3\"; "
             "[ -s \"$3\" ] && echo ok";
  else script = "git -C \"$2\" diff HEAD > \"$3\" 2>/dev/null; [ -s \"$3\" ] && echo ok";

  std::string id = s->id;
  run_cmd({kSh, "-c", script, "sh", gd, cwd, out, base}, cwd,
          [=, this](int, const std::string& o, const std::string&) {
            Session* ss = find(id);
            bool have_diff = util::trim(o) == "ok";
            if (scope != 3 && !have_diff) {
              toast(std::string("No changes found for ") + scope_txt[scope] + ".", warn);
              return;
            }
            std::string where_txt =
                scope == 3 ? "Scope: the whole project in " + util::tilde(cwd) +
                                 ". Split it by area (modules/folders) and run several subagents in parallel."
                           : "Scope: " + std::string(scope_txt[scope]) + ". The diff is in " + out +
                                 " (read it first; read the surrounding code as needed).";
            std::string p;
            if (action == 0 || action == 2)
              p += "Review " + std::string(scope_txt[scope]) + ". " + where_txt +
                   "\nUse the `code-reviewer` subagent (Agent tool) for the reading so this conversation stays small; for "
                   "a big scope run several in parallel. Verify findings. Then give me one table: severity, file:line, "
                   "problem, fix.\n";
            if (action == 1 || action == 2)
              p += std::string(action == 2 ? "\nThen test it. " : "Test " + std::string(scope_txt[scope]) + ". " + where_txt + "\n") +
                   "Use the `test-runner` subagent. Build and run the existing tests" +
                   (chk.empty() ? std::string("") : " (the project check is `" + chk + "`)") +
                   "; write focused tests for changed code that has none; give a manual checklist for what can't be "
                   "automated (hardware, UI). Report a pass/fail table.\n";
            if (!util::trim(focus).empty()) p += "\nFocus especially on: " + util::trim(focus) + "\n";
            p += fix ? "\nAfterwards, fix the confirmed critical/important issues and failing tests, then re-run the "
                       "check to prove it."
                     : "\nDon't change the code under review (tests you add are fine). I'll decide what to fix.";
            if (where == 1 && ss) {
              if (!ss->alive) start(ss);
              ss->send(p, ss->busy ? "later" : "");
            } else {
              const char* lbl[] = {"Review", "Test", "Review & test"};
              Session* ns = new_session(cwd, p, ss ? ss->account : -1, model, "medium");
              if (ns) ns->title = std::string(lbl[action]) + ": " + (scope == 3 ? "whole project" : scope_txt[scope]);
            }
          });
}

void App::draw_review_modal() {
  if (g_rev.open) {
    ImGui::OpenPopup("##review");
    g_rev.open = false;
  }
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSize(ImVec2(S(760), 0));
  if (!ui::begin_dialog("##review", ImGuiWindowFlags_AlwaysAutoResize)) return;
  float ts = text_size();
  auto& R = g_rev;
  Session* s = cur();
  ui::dialog_head(IC_CHECK_SQUARE, ui::tint(3), "Review & test");
  ui::info("Subagents do the reading, so it stays cheap. Results land in chat and in the Progress panel.");
  ImGui::Dummy(ImVec2(0, S(6)));
  auto row = [&](const char* label) {
    ImGui::AlignTextToFramePadding();
    ui::text(label, F.medium, ts * 0.85f, dim);
    ImGui::SameLine(S(150));
  };
  const char* al[] = {"Review", "Test", "Both"};
  row("Do");
  ui::segmented("act", &R.action, al, 3, S(420));
  const char* sl[] = {"Last change", "This session", "Today", "Whole project"};
  row("What");
  ui::segmented("scope", &R.scope, sl, 4, S(560));
  const char* wl[] = {"New session (keeps this one small)", "This session"};
  row("Run in");
  ui::segmented("where", &R.where, wl, 2, S(560));
  const char* ml[] = {"Haiku", "Sonnet", "Opus"};
  if (R.where == 0) {
    row("Model");
    ui::segmented("model", &R.model, ml, 3, S(420));
  }
  row("Then");
  ui::check("Fix what it finds", &R.fix);
  ui::info("Otherwise it only reports.");
  row("Focus");
  ImGui::SetNextItemWidth(S(560));
  ui::input_hint("##focus", "optional: e.g. the login page, error handling, thread safety", &R.focus);
  if (s) {
    std::string chk = check_command(s);
    ui::text(("Check command: " + (chk.empty() ? std::string("none detected (Projects > Settings)") : chk)).c_str(), F.ui,
             ts * 0.75f, faint);
  }
  ImGui::Dummy(ImVec2(0, S(6)));
  if (ui::button(IC_PLAY "  Start", ImVec2(S(200), 0), true, s != nullptr)) {
    const char* mm[] = {"haiku", "sonnet", "opus"};
    start_review(s, R.action, R.scope, R.where, mm[R.model], R.fix, R.focus);
    R.focus.clear();
    ImGui::CloseCurrentPopup();
  }
  ImGui::SameLine();
  if (ui::ghost_button("Cancel") || ui::esc()) ImGui::CloseCurrentPopup();
  ImGui::EndPopup();
}

bool App::wrap_up(Session* s) {
  auto& m = store.session_meta(s->id);
  if (m.wrap_up == "on") return true;
  if (m.wrap_up == "off") return false;
  json d = project_defaults(s->cwd);
  if (d.contains("wrap_up") && d["wrap_up"].is_boolean()) return d["wrap_up"];
  return store.cfg.value("wrap_up", true);
}

static std::string find_wrapup(const std::string& start) {
  std::string dir = util::dirname(start), base = util::basename(start), best;
  for (auto& n : util::list_dir(dir))
    if (n.size() > base.size() + 3 && n.rfind(base, 0) == 0 && util::ends_with(n, ".md") && n > best) best = n;
  return best.empty() ? "" : dir + "/" + best;
}

// ---------------------------------------------------------------- subagents near the limit
// A subagent's report costs one more long reply, and the chat has to read it, so they are stopped before the
// chat's own wrap-up line, by a share of the limit for each: agent_room_pct for an Opus one with up to 50k of
// context, more with more.

double App::agent_room(const std::string& model, double ctx) {
  double w = model.find("haiku") != std::string::npos ? 0.2 : model.find("sonnet") != std::string::npos ? 0.5 : model.find("fable") != std::string::npos ? 2 : 1;
  return store.cfg.value("agent_room_pct", 2.5) * w * std::clamp(0.5 + ctx / 100000, 1.0, 2.5);
}

// For every subagent running or starting on this account, in all chats: they share the limit.
double App::agents_room(int account) {
  double room = 0, now = util::now();
  for (auto& s : sessions) {
    if (!s->alive || s->account != account) continue;
    std::erase_if(s->spawning, [&](const Subagent& a) { return now - a.since > 20; });
    for (auto& [id, a] : s->agents) room += agent_room(a.model, a.ctx);
    for (auto& a : s->spawning) room += agent_room(a.model, 0);
  }
  return room;
}

std::string App::usage_close(Session* s, double room, double* reset) {
  auto& u = acc.list[std::clamp(s->account, 0, (int)acc.list.size() - 1)].usage;
  double now = util::now();
  auto done = [&](double r) {
    return warned(s, r) || std::any_of(s->agents_stopped_for.begin(), s->agents_stopped_for.end(), [&](double x) { return std::fabs(x - r) < 120; });
  };
  bool five = u.five_reset > now && u.five >= std::max(50.0, store.cfg.value("wrap_up_pct", 90.0) - room) && !done(u.five_reset);
  // a percent of the week is several times as many tokens as one of the 5 hours
  bool week = u.week_reset > now && u.week >= std::max(80.0, store.cfg.value("wrap_up_week_pct", 98.0) - room / 6) && !done(u.week_reset);
  if (!five && !week) return "";
  if (reset) *reset = five ? u.five_reset : u.week_reset;
  char why[200];
  snprintf(why, sizeof why, "Usage is at %d%% of the %s limit (resets %s).", (int)(five ? u.five : u.week), five ? "5-hour" : "weekly",
           util::fmt_clock(five ? u.five_reset : u.week_reset).c_str());
  return why;
}

std::string App::may_spawn(Session* s, const std::string& model) {
  if (!wrap_up(s) || store.cfg.value("agent_room_pct", 2.5) <= 0) return "";
  std::string why = s->agents_stop.empty() ? usage_close(s, agents_room(s->account) + agent_room(model, 0)) : s->agents_stop;
  if (why.empty()) return "";
  return "[CCDesk] " + why + " That leaves no room for another subagent and its report. Don't start subagents: do the work yourself, or leave it for later and say so.";
}

void App::stop_agents(Session* s, const std::string& why, double until) {
  if (store.cfg.value("agent_room_pct", 2.5) <= 0) return;
  bool was = !s->agents_stop.empty();
  s->agents_stop = why;
  s->agents_stop_until = until;
  for (auto& [id, a] : s->agents)
    if (!was) a.told = -1;
  if (was || s->agents.empty()) return;
  int n = (int)s->agents.size();
  s->add_note(std::string(IC_GAUGE "  Told ") + (n == 1 ? "the running subagent" : std::to_string(n) + " running subagents") + " to report now: " + why);
}

void App::pump_agents() {
  static double last = 0;
  if (util::now() - last < 2) return;
  last = util::now();
  for (auto& sp : sessions) {
    Session* s = sp.get();
    if (s->agents_stop_until > 0 && util::now() > s->agents_stop_until) s->agents_stop.clear(), s->agents_stop_until = 0;
    if (!s->alive || s->retired || s->agents.empty() || !s->agents_stop.empty() || !wrap_up(s)) continue;
    skip_old_warning(s);
    double reset = 0;
    std::string why = usage_close(s, agents_room(s->account), &reset);
    if (why.empty()) continue;
    std::erase_if(s->agents_stopped_for, [](double r) { return r < util::now(); });
    s->agents_stopped_for.push_back(reset);
    stop_agents(s, why, reset);
    if (!s->agents_stop.empty()) notify("Subagents report before the limit", (s->title.empty() ? "Session" : s->title) + ": " + why, s);
  }
}

void App::wrap_up_now(Session* s, const std::string& why, bool limit) {
  if (!s || !s->alive || wrapping.count(s->id)) return;
  bool git = git_cfg(s).mode != "off";
  std::string path = store.handoff_dir(s->cwd) + "/" + util::fmt_date(util::now(), "%Y-%m-%d-%H%M") + "-wrapup-" + s->id.substr(0, 8) + "-";
  util::mkdirs(util::dirname(path));
  std::string p = "[CCDesk] " + why +
                  " Wrap up now, so a new session can carry on without re-reading this chat. Do all of it in this turn "
                  "(start no new subagents; wait for any still running and use what they found):\n"
                  "1. Get to a safe stopping point: no half-made edits, the code builds. Don't start new long runs; note any "
                  "that are still running and where their output goes. Cancel your scheduled repeats (/loop, cron jobs, wakeups): CCDesk "
                  "starts the loop again in the new session. List any other schedule in the handoff.\n"
                  "2. " + docs_prompt(s->cwd) + "\n"
                  "3. Write a handoff to `" + path + "TOPIC.md`, where TOPIC is 2-5 lowercase words with hyphens for what the work is about now "
                  "(like login-timeout; not \"continued\" or \"handoff\"). Start it with `# Handoff: ` and that topic in plain words. "
                  "Markdown, with headings: the goal, where things stand, the key numbers, "
                  "what was tried and dropped and why, the files and commands that matter, what's still running, and the "
                  "exact next steps in order. Write it for someone who hasn't seen this chat.\n" +
                  (git ? "4. Commit the work in progress.\n" : "") + "Then stop and reply with a 5-line summary.";
  s->pause_goal();
  if (!s->loop.empty()) s->carry_loop = s->loop;
  wrapping[s->id] = {path, util::now(), limit};
  stop_agents(s, why, limit ? next_reset(s->account, s) : 0);
  s->send(p, s->busy ? "next" : "");
  s->add_note(std::string(IC_SAVE "  Asked Claude to wrap up (docs and a handoff): ") + why);
}

void App::pump_wrapup() {
  pump_agents();
  for (auto& sp : sessions) {
    Session* s = sp.get();
    if (s->busy) s->last_busy_at = util::now();
    if (s->retired) {
      s->bg_done.clear();
      continue;
    }
    if (!s->bg_done.empty()) {
      double t0 = s->bg_done.front().first;
      if (s->busy && s->last_busy_at > t0) s->bg_done.clear();
      else if (!s->busy && s->alive && util::now() - t0 > 20 && util::now() - s->last_busy_at > 15) {
        if (store.cfg.value("resume_on_bg_done", true) && s->limited_until < util::now()) {
          std::string what;
          for (auto& [t, d] : s->bg_done) what += (what.empty() ? "" : ", ") + util::ellipsize(d, 60);
          s->send("[CCDesk] Background job finished: " + what + ". Check its output and continue with the task.", "");
          s->add_note(std::string(IC_PLAY "  Background job finished, so Claude was told to continue: ") + what);
        }
        s->bg_done.clear();
      }
    }
  }
  for (auto it = wrapping.begin(); it != wrapping.end();) {
    Session* s = find(it->first);
    if (!s) {
      it = wrapping.erase(it);
      continue;
    }
    if (s->busy) it->second.idle = util::now();
    if (s->busy || util::now() - it->second.idle < (find_wrapup(it->second.path).empty() ? 8.0 : 1.5)) {
      ++it;
      continue;
    }
    Wrapping w = it->second;
    w.path = find_wrapup(w.path);
    it = wrapping.erase(it);
    bool good = looks_like_handoff(w.path.empty() ? "" : util::read_file(w.path).value_or(""));
    if (good) wrap_file[s->id] = {w.path, s->items.size()};
    s->add_note(good ? std::string(IC_SAVE "  Wrapped up: docs updated and a handoff written. Fresh continues from it without "
                                           "re-reading this chat.")
                     : std::string(IC_WARN "  The wrap-up didn't finish (no handoff). A fresh session will write one from the chat."));
    if (!w.limit) continue;
    if (auto p = limit_wait.find(s->id); p != limit_wait.end() && p->second.chosen) p->second.ready = good ? w.path : "", save_plan(s);
    else limit_next(s, good ? w.path : "");
  }
  static double last = 0;
  if (util::now() - last < 15) return;
  last = util::now();
  double pct = store.cfg.value("wrap_up_pct", 90.0);
  for (auto& sp : sessions) {
    Session* s = sp.get();
    if (!s->alive || s->retired) continue;
    skip_old_warning(s);
    if ((!s->busy && s->loop.empty()) || !wrap_up(s) || wrapping.count(s->id)) continue;
    auto& u = acc.list[std::clamp(s->account, 0, (int)acc.list.size() - 1)].usage;
    bool five = u.five >= pct && u.five_reset > util::now() && !warned(s, u.five_reset);
    bool week = u.week >= store.cfg.value("wrap_up_week_pct", 98.0) && u.week_reset > util::now() && !warned(s, u.week_reset);
    if (!five && !week) continue;
    double reset = five ? u.five_reset : u.week_reset;
    if (five) mark_warned(s, u.five_reset);
    if (week) mark_warned(s, u.week_reset);
    if (!auto_continue(s) || limit_how(s) == "ask") limit_ask[s->id] = {reset, s->items.size()};
    char why[200];
    snprintf(why, sizeof why, "Usage is at %d%% of the %s limit (resets %s).", (int)(five ? u.five : u.week), five ? "5-hour" : "weekly",
             util::fmt_clock(reset).c_str());
    wrap_up_now(s, why, true);
    notify("Wrapping up before the limit", s->title.empty() ? "Session" : s->title, s);
  }
}

void App::draw_limit_menu(Session* s) {
  if (!ImGui::BeginPopup("##limitmenu")) return;
  float ts = text_size();
  int n = (int)acc.list.size();
  auto& A = acc.list[std::clamp(s->account, 0, n - 1)];
  auto& u = A.usage;
  ui::text((A.name + " limits").c_str(), F.semi, ts * 0.9f);
  char b[160];
  snprintf(b, sizeof b, "5-hour %s, resets %s  ·  weekly %s, resets %s", u.five >= 0 ? (std::to_string((int)u.five) + "%").c_str() : "–",
           u.five_reset > 0 ? util::fmt_until(u.five_reset).c_str() : "–", u.week >= 0 ? (std::to_string((int)u.week) + "%").c_str() : "–",
           u.week_reset > 0 ? util::fmt_until(u.week_reset).c_str() : "–");
  ui::text(b, F.ui, ts * 0.78f, dim);
  ImGui::Separator();
  double reset = next_reset(s->account, s);
  bool full = full_until(s->account, s) > 0;
  if (ui::menu_item(IC_LIST "  Choose what happens next…")) ask_next(s, false, s->account, full, true);
  if (reset > util::now() && ui::menu_item((IC_CLOCK "  Wait, carry on here at " + util::fmt_clock(reset)).c_str())) {
    LimitWait w;
    w.account = s->account, w.at = reset;
    choose_next(s, w);
  }
  if (s->alive && ui::menu_item(IC_SAVE "  Wrap up now (save, handoff, stop)")) wrap_up_now(s, "You asked to stop here.");
  for (int i = 0; i < n; i++) {
    if (i == s->account) continue;
    auto& B = acc.list[i];
    if (B.usage.known && !B.usage.logged_in) continue;
    ImGui::Separator();
    std::string st = B.name + (B.usage.five >= 0 ? "  (5h " + std::to_string((int)B.usage.five) + "%, week " +
                                                       std::to_string((int)std::max(0.0, B.usage.week)) + "%)"
                                                 : "");
    ui::text(st.c_str(), F.semi, ts * 0.8f, account_color(B.color));
    bool later = full_until(i, s) > 0;
    if (ui::menu_item((std::string(IC_SIGN_IN "  Move this chat to ") + B.name + "…").c_str())) ask_next(s, false, i, later);
    if (ui::menu_item((std::string(IC_FORWARD "  Fresh chat on ") + B.name + "…").c_str())) ask_next(s, true, i, later);
  }
  ImGui::Separator();
  if (ui::menu_item(IC_GAUGE "  Usage dashboard")) view = View::Usage;
  ImGui::EndPopup();
}

bool App::draw_activity(Session* s, float x0, float x_end, float cy) {
  if (!store.cfg.value("chip_activity", true) || (s->perms.empty() && !s->busy)) return false;
  bool ask = !s->perms.empty();
  float ts = text_size(), fs = ts * 0.8f, h = ts * 1.5f, room = x_end - x0 - S(9) - fs - S(8) - S(10);
  if (room < S(50)) return true;
  std::string act, left;
  if (ask) act = s->perms.front().tool == "AskUserQuestion" ? "Asks you something" : "Needs your OK";
  else {
    act = "Thinking";
    for (int i = (int)s->tools.size() - 1; i >= 0; i--) {
      auto& t = s->tools[i];
      if (t.has_result) continue;
      std::string arg;
      for (const char* k : {"file_path", "path", "pattern", "description", "command", "query", "url"})
        if (t.input.contains(k) && t.input[k].is_string()) {
          arg = t.input[k].get<std::string>();
          break;
        }
      if (t.input.contains("file_path")) arg = util::basename(arg);
      act = (t.name == "Edit" || t.name == "MultiEdit" ? "Editing " : t.name == "Write" ? "Writing " : t.name == "Read" ? "Reading "
             : t.name == "Bash" ? "Running " : t.name == "Agent" || t.name == "Task" ? "Agent: " : t.name + " ") + util::first_line(arg, 200);
      break;
    }
    if (!s->status.empty() && s->status != "requesting") act = s->status, act[0] = (char)toupper((unsigned char)act[0]);
    left = util::fmt_duration(util::now() - s->busy_since);
  }
  ImU32 col = ask ? warn : accent;
  float lw = left.empty() ? 0 : ui::text_w(left.c_str(), F.semi, fs) + S(8);
  std::string shown = ui::fit(act.c_str(), F.medium, fs, std::min(room - lw, S(520)));
  float aw = ui::text_w(shown.c_str(), F.medium, fs), wdt = S(9) + fs + S(8) + aw + lw + S(10);
  ImVec2 p(x_end - wdt, cy - h * 0.5f);
  auto* dl = ImGui::GetWindowDrawList();
  ImGui::SetCursorScreenPos(p);
  bool r = ImGui::InvisibleButton("##activity", ImVec2(wdt, h)), hv = ImGui::IsItemHovered();
  dl->AddRectFilled(p, ImVec2(p.x + wdt, p.y + h), alpha(col, hv ? 0.24f : 0.14f), h * 0.5f);
  if (ask) ui::dtext(dl, ImVec2(p.x + S(9), cy), IC_BELL, F.ui, fs, col);
  else {
    float a = (float)std::fmod(ImGui::GetTime() * 5.0, 6.2831853);
    dl->PathArcTo(ImVec2(p.x + S(9) + fs * 0.5f, cy), fs * 0.42f, a, a + 4.4f, 20);
    dl->PathStroke(col, 0, S(1.6f));
  }
  ui::dtext(dl, ImVec2(p.x + S(9) + fs + S(8), cy), shown.c_str(), F.medium, fs, ask ? col : mix(text, dim, 0.2f));
  if (!left.empty()) ui::dtext(dl, ImVec2(p.x + wdt - S(10) - lw + S(8), cy), left.c_str(), F.semi, fs, col);
  if (hv) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand), ui::tooltip((act + "\n\n" + (ask ? "Claude waits for your answer above." : "Click for the overview of this chat.")).c_str());
  if (r) right_panel = true, right_tab = 6;
  return true;
}

void App::draw_status_chips(Session* s, float x_end) {
  float ts = text_size();
  float fs = ts * 0.76f;
  auto* dl = ImGui::GetWindowDrawList();
  ImVec2 start = ImGui::GetCursorScreenPos();
  float x = start.x, y = start.y, h = ts * 1.5f;
  int idx = 0;
  auto chip = [&](const std::string& label, ImU32 col, const std::string& tip, bool outline = false) -> bool {
    float wdt = ui::text_w(label.c_str(), F.ui, fs) + S(14);
    if (x + wdt > x_end) return false;
    ImGui::SetCursorScreenPos(ImVec2(x, y));
    ImGui::PushID(idx++);
    bool r = ImGui::InvisibleButton("chip", ImVec2(wdt, h));
    bool hv = ImGui::IsItemHovered();
    ImGui::PopID();
    dl->AddRectFilled(ImVec2(x, y), ImVec2(x + wdt, y + h), alpha(col, hv ? 0.22f : outline ? 0.0f : 0.12f), h * 0.5f);
    if (outline || hv) dl->AddRect(ImVec2(x, y), ImVec2(x + wdt, y + h), alpha(col, 0.35f), h * 0.5f);
    dl->AddText(F.ui, fs, ImVec2(x + S(7), y + (h - fs) * 0.5f), col, label.c_str());
    if (hv && !tip.empty()) ui::tooltip(tip.c_str());
    x += wdt + S(5);
    return r;
  };

  auto on = [&](const char* k) { return store.cfg.value(k, true); };

  if (on("chip_limits")) {
    auto& A = acc.list[std::clamp(s->account, 0, (int)acc.list.size() - 1)];
    auto& u = A.usage;
    bool wk_out = u.week >= 99 && u.week_reset > util::now(), h5_out = u.five >= 99 && u.five_reset > util::now();
    const std::string click = std::string("Click to wait for the reset") + (multi() ? ", wrap up, or carry on with another account." : " or wrap up.");
    bool open = false;
    bool bars = x_end - x > S(268);
    auto meter = [&](const char* id, const char* name, double pct, double reset) {
      std::string v = std::to_string((int)std::round(pct)) + "%";
      ImU32 col = usage_color(pct);
      float nw = ui::text_w(name, F.ui, fs), vw = ui::text_w(v.c_str(), F.semi, fs), bw = bars ? S(26) : 0;
      float wdt = S(9) + nw + S(6) + (bw > 0 ? bw + S(6) : 0) + vw + S(9);
      if (x + wdt > x_end) return;
      ImGui::SetCursorScreenPos(ImVec2(x, y));
      open |= ImGui::InvisibleButton(id, ImVec2(wdt, h));
      bool hv = ImGui::IsItemHovered();
      float cy = y + h * 0.5f, tx = x + S(9);
      dl->AddRectFilled(ImVec2(x, y), ImVec2(x + wdt, y + h), alpha(col, hv ? 0.24f : 0.13f), h * 0.5f);
      ui::dtext(dl, ImVec2(tx, cy), name, F.ui, fs, dim);
      tx += nw + S(6);
      if (bw > 0) {
        dl->AddRectFilled(ImVec2(tx, cy - S(2)), ImVec2(tx + bw, cy + S(2)), alpha(text, 0.13f), S(2));
        dl->AddRectFilled(ImVec2(tx, cy - S(2)), ImVec2(tx + bw * (float)std::clamp(pct / 100, 0.04, 1.0), cy + S(2)), col, S(2));
        tx += bw + S(6);
      }
      ui::dtext(dl, ImVec2(tx, cy), v.c_str(), F.semi, fs, col);
      if (hv) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        ui::tooltip((A.name + ": " + v + " of its " + (id[2] == '5' ? "5-hour" : "weekly") + " limit is used" + (reset > util::now() ? ". Resets " + util::fmt_clock(reset) + ", " + util::fmt_until(reset) : "") +
                     ".\n\n" + click).c_str());
      }
      x += wdt + S(5);
    };
    if (s->limited_until > util::now() || wk_out || h5_out) {
      // the weekly one wins: it resets later
      bool weekly = wk_out || (s->limited_until > util::now() && s->limit_kind == "seven_day");
      double r = wk_out ? u.week_reset : h5_out ? u.five_reset : s->limited_until;
      std::string tip = "This account's " + std::string(weekly ? "weekly" : "5-hour") + " limit is used up. It resets " + util::fmt_clock(r) + ".\n\n" + click;
      std::string l = std::string(IC_CLOCK "  ") + (weekly ? "Week" : "5h") + " full, " + util::fmt_until(r);
      open |= chip(l, bad, tip);
      if (weekly && u.five >= 0) meter("##5h", "5h", u.five, u.five_reset);
      else if (!weekly && u.week >= 0) meter("##wk", "week", u.week, u.week_reset);
    } else {
      float both = ui::text_w("5h100%week100%", F.semi, fs) + S(12) + S(36) + S(5);
      if (u.five >= 0 && u.week >= 0 && x + both > x_end) {
        double top = std::max(u.five, u.week);
        std::string l = std::to_string((int)std::round(u.five)) + "% · " + std::to_string((int)std::round(u.week)) + "%";
        open |= chip(l, usage_color(top), A.name + ": " + std::to_string((int)std::round(u.five)) + "% of the 5-hour limit, " + std::to_string((int)std::round(u.week)) + "% of the weekly limit.\n\n" + click);
      } else {
        if (u.five >= 0) meter("##5h", "5h", u.five, u.five_reset);
        if (u.week >= 0) meter("##wk", "week", u.week, u.week_reset);
      }
    }
    if (open) ImGui::OpenPopup("##limitmenu");
    draw_limit_menu(s);
  }

  if (on("chip_goal") && !s->after_reset.empty()) {
    std::string tip = multi() ? "Held until the usage limit resets, or until auto-continue moves the work to another account:" : "Held until the usage limit resets:";
    for (auto& m : s->after_reset) tip += "\n• " + util::ellipsize(util::first_line(m, 80), 70);
    tip += std::string("\n\nClick to change or drop them.") + (multi() ? " To send them now on another account, use the limits chip." : "");
    if (chip(IC_INBOX "  " + std::to_string(s->after_reset.size()) + " held", warn, tip)) ImGui::OpenPopup("##heldmenu");
    if (ImGui::BeginPopup("##heldmenu")) {
      ui::text("Not sent yet", F.semi, text_size() * 0.88f);
      ui::info(multi() ? "They go out when the usage limit resets. To send them now on another account, click the usage pill in the bottom bar." : "They go out when the usage limit resets.");
      int gone = -1;
      for (int i = 0; i < (int)s->after_reset.size(); i++) {
        ImGui::PushID(i);
        if (ui::ghost_button(IC_PENCIL " Edit")) composers[s].edit(s->after_reset[i]), gone = i, ImGui::CloseCurrentPopup();
        if (ImGui::IsItemHovered()) ui::tooltip("Take it back and change it in the message box");
        ImGui::SameLine();
        if (ui::ghost_button(IC_TIMES " Drop")) gone = i;
        ImGui::SameLine();
        ImGui::TextUnformatted(util::ellipsize(util::first_line(s->after_reset[i], 80), 70).c_str());
        ImGui::PopID();
      }
      if (gone >= 0) s->after_reset.erase(s->after_reset.begin() + gone);
      if (s->after_reset.size() > 1 && ui::menu_item(IC_TIMES "  Drop all of them")) s->after_reset.clear();
      if (s->after_reset.empty()) ImGui::CloseCurrentPopup();
      ImGui::EndPopup();
    }
  }
  if (on("chip_goal") && !s->goal.empty()) {
    std::string g = std::string(s->goal_paused ? IC_PAUSE "  Goal paused" : IC_TARGET "  Goal") +
                    (s->goal_iter > 0 ? " · round " + std::to_string(s->goal_iter) : "");
    std::string tip = "Goal: " + s->goal + (s->goal_reason.empty() ? "" : "\n\nNot met yet: " + s->goal_reason) + "\n\nClick to change or clear.";
    if (chip(g, s->goal_paused ? warn : accent, tip)) open_goal(0);
  }

  if (on("chip_cache") && s->last_api > 0) {
    bool cold = false;
    std::string cost = next_cost(s, &cold);
    double left = 3600 - (util::now() - s->last_api);
    std::string l = cold ? IC_SNOWFLAKE "  cache cold" : IC_BOLT "  cache " + std::to_string((int)(left / 60)) + "m";
    ImU32 col = cold ? (s->last_ctx > 60000 ? warn : faint) : (left < 600 ? warn : ok);
    std::string tip = (cost.empty() ? "" : "Next message: " + cost + "\n\n") +
                      "The prompt cache lasts 1 hour after the last reply. While it's warm, continuing is cheap; once it's "
                      "cold, the next message re-reads the whole conversation at full price.";
    if (chip(l, col, tip)) {
      right_panel = true;
      right_tab = 0;
    }
  }

  if (on("chip_files")) {
    auto it = diffs.find(s);
    int nf = it == diffs.end() ? 0 : (int)it->second.size();
    if (nf > 0 && chip(IC_PENCIL "  " + std::to_string(nf) + (nf == 1 ? " file" : " files"), dim,
                       "Files changed in this session. Click to review the diffs.")) {
      right_panel = true;
      right_tab = 4;
    }
  }

  struct A {
    bool on;
    const char* icon;
    std::string tip;
  };
  {
    std::string pl, pt;
    ImU32 pc = dim;
    if (on("chip_pr") && pr_chip(s, pl, pc, pt) && chip(pl, pc, pt)) ImGui::OpenPopup("##prmenu");
    draw_pr_menu(s);
  }
  json d = project_defaults(s->cwd);
  auto pbool = [&](const char* k) { return d.contains(k) && d[k].is_boolean() && d[k].get<bool>(); };
  std::vector<A> autos = {
      {auto_continue(s), IC_REFRESH, "Auto-continue: at a usage limit, carries on by itself on the account with room soonest."},
      {wrap_up(s), IC_SAVE,
       "Wrap-up: at " + std::to_string((int)store.cfg.value("wrap_up_pct", 90.0)) + "% of a limit Claude updates the docs, writes a handoff and stops."},
      {pbool("auto_check"), IC_STETHOSCOPE, std::string("Check after edits") + (pbool("auto_fix") ? " + send failures back to fix" : "") + ": `" + check_command(s) + "`"},
      {s->rc_wanted, IC_PHONE, "Remote Control is on: continue from your phone."}};
  for (auto& a : autos)
    if (on("chip_auto") && a.on && chip(a.icon, dim, a.tip + "\n\nClick for the Progress panel settings.", true)) {
      right_panel = true;
      right_tab = 6;
    }
  ImGui::SetCursorScreenPos(start);
}
