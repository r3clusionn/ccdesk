#include <sys/stat.h>

#include <filesystem>
#include <map>

#include "app.h"
#include "settings_ui.h"
#include "imgui_stdlib.h"

using namespace theme;
namespace fs = std::filesystem;
std::vector<std::string> terminal_cmd(const std::string& title, const std::string& script);

bool App::token_saver_on() { return store.cfg.value("token_saver", true); }

bool App::feat(const char* key) {
  static const std::map<std::string, bool> defs = {
      {"ft_forecast", true}, {"ft_memory", false}, {"ft_guard_cmd", false}, {"ft_guard_secrets", false},
      {"ft_board", true},   {"ft_bestof", true},     {"ft_timeline", true},
      {"ft_phases", true},   {"ft_export", true},  {"ft_market", true}};
  auto it = defs.find(key);
  return store.cfg.value(key, it == defs.end() ? true : it->second);
}

namespace {
struct Samples {
  std::vector<std::pair<double, double>> v;
  double warned_for = 0;
};
std::map<int, Samples> FC;
}  // namespace

void App::forget_forecast() { FC.clear(); }

void App::pump_forecast() {
  static double last = 0;
  if (!feat("ft_forecast") || util::now() - last < 30) return;
  last = util::now();
  for (int i = 0; i < (int)acc.list.size(); i++) {
    auto& u = acc.list[i].usage;
    if (u.five < 0) continue;
    auto& s = FC[i];
    if (!s.v.empty() && u.five < s.v.back().second - 1) s.v.clear();  // the window reset
    if (s.v.empty() || s.v.back().second != u.five) s.v.push_back({util::now(), u.five});
    while (s.v.size() > 1 && util::now() - s.v.front().first > 90 * 60) s.v.erase(s.v.begin());
    double eta = forecast_eta(i);
    if (eta > 0 && eta - util::now() < 30 * 60 && s.warned_for != u.five_reset) {
      s.warned_for = u.five_reset;
      notify(acc.list[i].name + " is close to its 5-hour limit",
             "At this pace it runs out at " + util::fmt_clock(eta) + " (resets " + util::fmt_until(u.five_reset) + ").", nullptr);
    }
  }
}

double App::forecast_eta(int a) {
  if (!feat("ft_forecast") || a < 0 || a >= (int)acc.list.size()) return 0;
  auto& s = FC[a];
  auto& u = acc.list[a].usage;
  if (s.v.size() < 2) return 0;
  if (u.five >= 99 || (u.five_reset > 0 && u.five_reset <= util::now())) return 0;
  double dt = util::now() - s.v.front().first, dp = s.v.back().second - s.v.front().second;
  if (dt < 8 * 60 || dp < 2) return 0;
  double eta = util::now() + (100 - u.five) / (dp / dt);
  if (u.five_reset > 0 && eta >= u.five_reset) return 0;
  return eta;
}

std::string App::forecast_text(int a) {
  if (!feat("ft_forecast") || a < 0 || a >= (int)acc.list.size()) return "";
  double eta = forecast_eta(a);
  if (eta > 0) return "at this pace it runs out at " + util::fmt_clock(eta) + ", before the reset";
  if (acc.list[a].usage.five >= 99 && acc.list[a].usage.five_reset > util::now())
    return "at the limit, resets " + util::fmt_until(acc.list[a].usage.five_reset) + " (" + util::fmt_clock(acc.list[a].usage.five_reset) + ")";
  auto& s = FC[a];
  if (s.v.size() >= 2 && util::now() - s.v.front().first >= 8 * 60) return "at this pace it lasts until the reset";
  return "";
}

namespace {
std::string mem_path() { return util::home() + "/.config/ccdesk/memory.json"; }
}  // namespace

void App::memory_after_turn(Session* s) {
  if (!feat("ft_memory") || !s) return;
  std::string text = util::trim(progress_text(s));
  if (text.size() < 40) return;
  if (text.size() > 900) text = text.substr(0, util::utf8_start(text, 900)) + "…";
  json m = util::read_json(mem_path()).value_or(json::object());
  if (!m.is_object()) m = json::object();
  json& list = m[s->cwd];
  if (!list.is_array()) list = json::array();
  json e = {{"sid", s->id}, {"title", s->title}, {"ts", util::now()}, {"text", text}};
  bool found = false;
  for (auto& x : list)
    if (x.is_object() && x.value("sid", std::string()) == s->id) x = e, found = true;
  if (!found) list.push_back(e);
  while (list.size() > 12) list.erase(list.begin());
  util::write_file(mem_path(), m.dump(1));
}

std::string App::memory_note(const std::string& cwd, const std::string& sid) {
  if (!feat("ft_memory")) return "";
  json m = util::read_json(mem_path()).value_or(json::object());
  if (!m.is_object() || !m.contains(cwd) || !m[cwd].is_array()) return "";
  std::vector<json> v;
  for (auto& x : m[cwd])
    if (x.is_object() && x.value("sid", std::string()) != sid) v.push_back(x);
  std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.value("ts", 0.0) > b.value("ts", 0.0); });
  if (v.empty()) return "";
  std::string o = "Notes CCDesk kept from recent sessions in this project (newest first; may be out of date):";
  for (size_t i = 0; i < v.size() && i < 3; i++)
    o += "\n\n### " + v[i].value("title", std::string("Session")) + " (" + util::fmt_date(v[i].value("ts", 0.0), "%b %d %H:%M") +
         ")\n" + v[i].value("text", std::string());
  return o;
}

void App::guard_args(std::vector<std::string>& args) {
  bool cmd = feat("ft_guard_cmd"), sec = feat("ft_guard_secrets");
  bool nosleep = token_saver_on() && store.cfg.value("ft_nosleep", true), img = token_saver_on() && store.cfg.value("ft_imgonce", true);
  if (!cmd && !sec && !nosleep && !img) return;
  std::string dir = util::home() + "/.config/ccdesk/guards";
  util::mkdirs(dir);
  std::string sh = dir + "/guard.sh";
  static const char* script = R"SH(#!/bin/sh
# CCDesk guardrails: PreToolUse hook. Exit 2 blocks the tool call and tells Claude why.
in=$(cat)
[ -n "$WINDIR" ] && [ "$1" != shell ] && [ "$1" != sleep ] && in=$(printf '%s' "$in" | sed 's/\\\\/\//g')  # C:\\a -> C:/a
case "$1" in
  shell)
    if printf '%s' "$in" | grep -qE '"command" *: *"[^"]*(rm +-[a-zA-Z]*r[a-zA-Z]* +(/|~|\$HOME)/? *("|;|&|$)|mkfs|dd +if=[^"]* of=/dev/|git +push[^"]*(--force|[[:space:]]-f([[:space:]]|"))|git +reset +--hard|chmod +-R +777 +/|:\(\) *\{)'; then
      echo "Blocked by a CCDesk guardrail: this command is on the dangerous list (recursive delete of home or /, disk writes, force push, hard reset). Ask the user to run it themselves if it is really needed." >&2
      exit 2
    fi ;;
  secrets)
    if printf '%s' "$in" | grep -qE '"file_path" *: *"[^"]*(/\.env(\.[a-z]+)?|\.pem|\.key|/id_rsa[^"/]*|/id_ed25519[^"/]*|credentials\.json|/\.netrc)"'; then
      echo "Blocked by a CCDesk guardrail: that file holds secrets. Ask the user to change it themselves." >&2
      exit 2
    fi ;;
  sleep)  # token saver: no foreground sleep-polling
    printf '%s' "$in" | grep -qE '"run_in_background" *: *true' && exit 0
    if printf '%s' "$in" | grep -qE '"command" *: *"([^"]*[;&|( ])?sleep +([3-9][0-9]|[1-9][0-9]{2,})'; then
      echo "Blocked by CCDesk token saver: waiting with sleep re-reads the whole conversation each time you poll. Start the long job with run_in_background and wait for its completion notification (or use Monitor) instead." >&2
      exit 2
    fi ;;
  img)  # token saver: don't re-read an unchanged image in the same conversation
    f=$(printf '%s' "$in" | grep -oE '"file_path" *: *"[^"]*\.([Pp][Nn][Gg]|[Jj][Pp][Ee]?[Gg]|[Gg][Ii][Ff]|[Ww][Ee][Bb][Pp])"' | sed 's/.*"\([^"]*\)"$/\1/')
    [ -n "$f" ] && [ -f "$f" ] || exit 0
    sid=$(printf '%s' "$in" | grep -oE '"session_id" *: *"[^"]*"' | sed 's/.*"\([^"]*\)"$/\1/')
    st="${XDG_RUNTIME_DIR:-/tmp}/ccdesk-seen-images"
    key="$sid $(stat -c %Y "$f") $f"
    if grep -qxF "$key" "$st" 2>/dev/null; then
      echo "Blocked by CCDesk token saver: you already viewed $f in this conversation and it hasn't changed. Use what you saw. If it has scrolled out of context (after a compaction it is allowed again), tell the user why you need it." >&2
      exit 2
    fi
    echo "$key" >> "$st" ;;
  reset)  # PreCompact: images leave the context, so allow them again
    sid=$(printf '%s' "$in" | grep -oE '"session_id" *: *"[^"]*"' | sed 's/.*"\([^"]*\)"$/\1/')
    st="${XDG_RUNTIME_DIR:-/tmp}/ccdesk-seen-images"
    [ -n "$sid" ] && [ -f "$st" ] && grep -v "^$sid " "$st" > "$st.tmp"; [ -f "$st.tmp" ] && mv "$st.tmp" "$st" ;;
esac
exit 0
)SH";
  if (util::read_file(sh).value_or("") != script) {
    util::write_file(sh, script);
    chmod(sh.c_str(), 0755);
  }
  std::string cmd_sh = plat::win ? "sh \"" + sh + "\"" : sh;  // hooks run in Git Bash there; the path may hold spaces
  json pre = json::array();
  if (cmd) pre.push_back({{"matcher", "Bash"}, {"hooks", {{{"type", "command"}, {"command", cmd_sh + " shell"}}}}});
  if (sec)
    pre.push_back({{"matcher", "Edit|Write|MultiEdit|NotebookEdit"}, {"hooks", {{{"type", "command"}, {"command", cmd_sh + " secrets"}}}}});
  if (nosleep) pre.push_back({{"matcher", "Bash"}, {"hooks", {{{"type", "command"}, {"command", cmd_sh + " sleep"}}}}});
  if (img) pre.push_back({{"matcher", "Read"}, {"hooks", {{{"type", "command"}, {"command", cmd_sh + " img"}}}}});
  json st = {{"hooks", {{"PreToolUse", pre}}}};
  if (img) st["hooks"]["PreCompact"] = json::array({{{"hooks", {{{"type", "command"}, {"command", cmd_sh + " reset"}}}}}});
  std::string f = dir + std::string("/settings-") + (cmd ? "c" : "") + (sec ? "s" : "") + (nosleep ? "z" : "") + (img ? "i" : "") + ".json";
  if (util::read_file(f).value_or("") != st.dump(1)) util::write_file(f, st.dump(1));
  args.insert(args.end(), {"--settings", f});
}

namespace {
bool bo_open = false;
std::string bo_text;
int bo_n = 2;
std::vector<std::string> bo_ids;
}  // namespace

void App::open_bestof() {
  bo_open = true;
  bo_ids.clear();
}

void App::draw_bestof_modal() {
  if (bo_open) ImGui::OpenPopup("Try it several ways");
  bo_open = false;
  ImGui::SetNextWindowSize(ImVec2(S(740), 0));
  if (!ui::begin_dialog("Try it several ways", ImGuiWindowFlags_AlwaysAutoResize)) return;
  float ts = text_size();
  Session* s = cur();
  std::string dir = s ? s->cwd : project;
  if (!dir.empty() && git_info[dir].checked == 0 && !git_info[dir].loading) refresh_git(dir);
  bool checking = !dir.empty() && git_info[dir].checked == 0;
  bool repo = !dir.empty() && git_info[dir].is_repo;
  ui::dialog_head(IC_COLUMNS, ui::tint(1), "Same prompt, 2 or 3 chats at once");
  ui::info("Runs the same prompt in 2 or 3 sessions at once, each in its own worktree, shown side by side. Keep the best "
           "one (Merge in its Changes tab) and close the rest. Each try uses its own tokens.");
  if (checking) ui::text(IC_SPINNER "  Checking the repo…", F.ui, ts * 0.85f, faint);
  else if (!repo) ui::text(IC_WARN "  This project isn't a git repo, so it can't make worktrees.", F.ui, ts * 0.85f, warn);
  ui::input_area("##bo", "What should each chat do?", &bo_text, ImVec2(-1, S(120)));
  {
    static const char* nl[] = {"2 tries", "3 tries"};
    int i = bo_n == 3;
    if (ui::segmented("tries", &i, nl, 2, S(240))) bo_n = 2 + i;
  }
  if (ui::button(IC_PLAY "  Start", ImVec2(S(160), 0), true, repo && !util::trim(bo_text).empty())) {
    std::string stamp = util::fmt_date(util::now(), "%H%M%S"), text = bo_text;
    for (int k = 1; k <= bo_n; k++)
      new_worktree_session(dir, "try-" + stamp + "-" + std::to_string(k), text, [this, k, text](Session* ns) {
        ns->title = "Try " + std::to_string(k) + ": " + util::ellipsize(text, 30);
        bo_ids.push_back(ns->id);
        if (bo_ids.size() == 2) split_a = bo_ids[0], split_b = bo_ids[1], split_on = true;
      });
    bo_text.clear();
    ImGui::CloseCurrentPopup();
  }
  ImGui::SameLine();
  if (ui::ghost_button("Cancel") || ui::esc()) ImGui::CloseCurrentPopup();
  ImGui::EndPopup();
}

namespace {
bool tl_open = false;
}
void App::open_timeline() { tl_open = true; }

void App::draw_timeline_modal() {
  if (tl_open) ImGui::OpenPopup("Timeline");
  tl_open = false;
  ImGui::SetNextWindowSize(ImVec2(S(840), S(560)), ImGuiCond_Appearing);
  if (!ui::begin_dialog("Timeline")) return;
  float ts = text_size();
  Session* s = cur();
  ui::dialog_head(IC_HISTORY, ui::tint(6), "Your messages, newest first");
  ui::info("Branch from one to try a different direction (the original stays), or put the files back to how they were just before it.");
  ImGui::BeginChild("##tl", ImVec2(0, -ImGui::GetFrameHeightWithSpacing() - S(6)));
  ui::vscroll_only();
  int shown = 0;
  if (s) {
    for (int i = (int)s->items.size() - 1; i >= 0; i--) {
      auto& it = s->items[i];
      if (it.kind != ItemKind::User || it.queued) continue;
      std::string t = util::trim(util::strip_notes(it.text));
      if (t.empty() || t[0] == '<') continue;
      if (auto nl = t.find('\n'); nl != std::string::npos) t = t.substr(0, nl) + " …";
      shown++;
      ImGui::PushID(i);
      ui::card_begin("##msg", ImVec2(ImGui::GetContentRegionAvail().x, 0), panel);
      float tx = ImGui::GetContentRegionAvail().x;
      std::string when = it.ts > 0 ? util::fmt_clock(it.ts) : std::string();
      float ww = when.empty() ? 0 : ui::text_w(when.c_str(), F.ui, ts * 0.8f) + S(14);
      ImVec2 at = ImGui::GetCursorScreenPos();
      ui::dtext(ImGui::GetWindowDrawList(), ImVec2(at.x, at.y + ts * 0.6f), t.c_str(), F.medium, ts * 0.92f, text, tx - ww);
      if (ww > 0) ui::dtext(ImGui::GetWindowDrawList(), ImVec2(at.x + tx - ww + S(14), at.y + ts * 0.6f), when.c_str(), F.ui, ts * 0.8f, faint);
      ImGui::Dummy(ImVec2(tx, ts * 1.25f));
      if (ImGui::IsItemHovered()) ui::tooltip(util::ellipsize(it.text, 600).c_str());
      if (ui::ghost_button(IC_BRANCH "  Branch from here")) {
        branch_from(s, i, false);
        ImGui::CloseCurrentPopup();
      }
      ImGui::SameLine();
      if (ui::button(IC_UNDO "  Files back to before this", ImVec2(0, 0), false, !it.snap.empty() && !s->busy)) {
        restore_snapshot(s, it.snap, false);
        toast("Files restored to before that message. Redo is in More.", ok);
      }
      if (it.snap.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ui::tooltip("No file snapshot for this message (snapshots need a git repo or a project folder CCDesk can snapshot).");
      ui::card_end();
      ImGui::Dummy(ImVec2(0, S(2)));
      ImGui::PopID();
    }
  }
  if (!shown) ui::text("No messages yet.", F.ui, ts * 0.85f, faint);
  ImGui::EndChild();
  if (ui::ghost_button("Close") || ui::esc()) ImGui::CloseCurrentPopup();
  ImGui::EndPopup();
}

void App::agent_args(LaunchCfg& c, const std::string& cwd) {
  json a = json::object();  // a second --agents would replace the first
  if (store.cfg.value("opus_advisor", false)) {
    a["advisor"] = {{"description",
                     "Senior engineer on Opus for the hard parts only: a diagnosis that isn't obvious, a design choice that is "
                     "costly to undo, or a problem still unsolved after two attempts. Not for searches, routine edits or running things."},
                    {"prompt",
                     "You advise another Claude session that does the work. Judge only from the brief and the few files it names; "
                     "read those excerpts yourself when the answer depends on them, but don't explore widely. Never edit files or "
                     "start long jobs. Answer in at most 25 lines: the most likely cause or best approach, why, the exact next steps, "
                     "what would prove you wrong, and anything in the brief that looks mistaken."},
                    {"tools", {"Read", "Grep", "Glob", "Bash"}},
                    {"model", "opus"}};
    c.append_prompt += "\n\nIf you are not running on Opus: you do the work, and the `advisor` agent (Opus) is there for hard "
                       "points only. Ask it before committing to a diagnosis or design you're unsure of, or after two failed "
                       "attempts at the same problem. Give it a brief of under 300 words: the goal, what you tried with exact "
                       "results, the relevant file:line references, and one specific question. Don't use it for routine steps.\n"
                       "If you are running on Opus: the user asks you to get a second opinion before something expensive or hard to "
                       "undo is built on a diagnosis, and after two failed fixes for the same problem. Ask `advisor` to prove the "
                       "diagnosis wrong. If the project has its own `skeptic` agent, use that one instead, there and in every other "
                       "case the project's rules name; the user wants that, so don't ask first.";
  }
  if (!a.empty()) c.extra_args.insert(c.extra_args.end(), {"--agents", a.dump()});
}

void App::token_env(std::vector<std::string>& env) {
  int ck = store.cfg.value("compact_k", 0);
  if (ck > 0) env.push_back("CLAUDE_CODE_AUTO_COMPACT_WINDOW=" + std::to_string(ck * 1000));
  std::string sm = store.cfg.value("subagent_model", std::string());
  if (!sm.empty()) env.push_back("CLAUDE_CODE_SUBAGENT_MODEL=" + sm);
  if (store.cfg.value("no_api_key", true)) env.push_back("ANTHROPIC_API_KEY=");  // bill the plan, never an API key
}

namespace {
struct Tool {
  const char* id;
  const char* name;
  const char* what;
  const char* fits;
  const char* check;
  const char* install;
  const char* url;
};
const Tool kTools[] = {
    {"context-mode", "context-mode (MCP)",
     "Keeps big tool outputs (logs, test results, web pages) out of the chat in a local database Claude searches instead.",
     "Long build output, logs and web pages.",
     "grep -q '\"context-mode\"' \"${CLAUDE_CONFIG_DIR:-$HOME}/.claude.json\" 2>/dev/null",
     "claude mcp add -s user context-mode -- npx -y context-mode", "https://github.com/mksglu/context-mode"},
    {"caveman", "caveman (plugin)",
     "Terse replies (/caveman), plus /caveman-compress for CLAUDE.md.",
     "Long explanations and planning chats.",
     "test -d \"$HOME/.claude/plugins/marketplaces/caveman\"",
     "claude plugin marketplace add JuliusBrussee/caveman && claude plugin install caveman@caveman",
     "https://github.com/JuliusBrussee/caveman"},
    {"ponytail", "Ponytail (plugin)",
     "\"Smallest correct solution\" rules: less code, less overbuilding. Independent test: about 10% cheaper.",
     "New features in small projects. Needs node.",
     "test -d \"$HOME/.claude/plugins/marketplaces/ponytail\"",
     "claude plugin marketplace add DietrichGebert/ponytail && claude plugin install ponytail@ponytail",
     "https://github.com/DietrichGebert/ponytail"},
    {"rtk", "RTK (shell output compressor)",
     "A Bash hook that shrinks noisy command output. Helps only with very noisy output; can cost more on quiet commands.",
     "Noisy builds. Try it, then check the Usage page; remove it if it does not help.",
     "command -v rtk >/dev/null",
     "curl -fsSL https://raw.githubusercontent.com/rtk-ai/rtk/refs/heads/master/install.sh | sh && rtk init -g",
     "https://github.com/rtk-ai/rtk"},
    {"jdtls", "Java language server (plugin)",
     "Go-to-definition for Java, so Claude jumps to code instead of grepping and reading many files.",
     "Java projects.",
     "test -d \"$HOME/.claude/plugins/cache/claude-plugins-official/jdtls-lsp\"",
     "claude plugin install jdtls-lsp@claude-plugins-official", "https://claude.com/plugins"},
    {"clangd", "C/C++ language server (plugin)", "Same, for C and C++.", "C and C++ projects.",
     "test -d \"$HOME/.claude/plugins/cache/claude-plugins-official/clangd-lsp\"",
     "claude plugin install clangd-lsp@claude-plugins-official", "https://claude.com/plugins"},
};
std::map<std::string, int> tool_state;
double tools_checked = 0;
}  // namespace

void App::draw_token_tools() {
  if (util::now() - tools_checked > 20) {
    tools_checked = util::now();
    for (auto& t : kTools) {
      std::string id = t.id;
      run_cmd({"/bin/sh", "-c", t.check}, util::home(), [id](int code, const std::string&, const std::string&) { tool_state[id] = code == 0 ? 1 : 2; });
    }
  }
  sui::group("Tools that save tokens", "Made by others. Install opens a terminal, so you can watch. Each one can be removed later.");
  for (auto& t : kTools) {
    bool have = tool_state[t.id] == 1;
    float bw = S(100), iw = ImGui::GetFrameHeight();
    std::string tip = std::string(t.what) + "\n\nGood for: " + t.fits;
    if (!sui::row(t.name, tip.c_str(), iw + S(8) + bw, "install tool")) continue;
    if (ui::icon_button("pg", IC_EXTERNAL, "Open its page")) util::open_url(t.url);
    ImGui::SameLine(0, S(8));
    ImVec2 p = ImGui::GetCursorScreenPos();
    if (have) {
      float w = ui::text_w(IC_CHECK "  Installed", F.ui, text_size() * 0.86f);
      ui::dtext(ImGui::GetWindowDrawList(), ImVec2(p.x + (bw - w) * 0.5f, p.y + ImGui::GetFrameHeight() * 0.5f), IC_CHECK "  Installed", F.ui, text_size() * 0.86f, ok);
    } else if (ui::button("Install", ImVec2(bw, 0))) {
      std::string run = t.install;
      if (std::string(t.id) == "context-mode") {  // MCP servers are per account: add it to each one
        run.clear();
        for (auto& ac : acc.list)
          run += (run.empty() ? "" : " ; ") + (ac.dir.empty() ? std::string("env -u CLAUDE_CONFIG_DIR ") : "CLAUDE_CONFIG_DIR='" + ac.dir + "' ") + t.install;
      }
      auto cmd = terminal_cmd("ccdesk-install", "cd \"$HOME\"; echo \"$1\"; echo; sh -c \"$1\"; echo; echo 'Done. Press Enter to close.'; read x");
      if (cmd.empty()) toast("No terminal found (st, alacritty, kitty, foot, xterm)", warn);
      else {
        cmd.insert(cmd.end(), {"sh", run});
        util::spawn_detached(cmd);
      }
      tools_checked = util::now() - 15;
    }
    sui::row_end();
  }
}
