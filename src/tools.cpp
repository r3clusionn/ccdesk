#include <algorithm>
#include <filesystem>
#include <future>
#include <set>

#include "app.h"
#include "settings_ui.h"
#include "imgui_stdlib.h"
#include "markdown.h"

using namespace theme;
namespace fs = std::filesystem;

std::vector<std::string> terminal_cmd(const std::string& title, const std::string& script);

std::string App::editor_cmd() {
  std::string c = store.cfg.value("editor_cmd", std::string());
  if (!c.empty()) return c;
  if (!util::find_exe("code").empty()) return "code -g {file}:{line}";
  if (!util::find_exe("codium").empty()) return "codium -g {file}:{line}";
  if (!util::find_exe("subl").empty()) return "subl {file}:{line}";
  const char* e = getenv("EDITOR");
  std::string ed = e && *e ? e : !util::find_exe("nvim").empty() ? "nvim" : !util::find_exe("vim").empty() ? "vim" : "vi";
  return "term: " + ed + " +{line} {file}";
}

void App::open_in_editor(const std::string& path, int line) {
  std::string c = editor_cmd();
  bool term = c.rfind("term:", 0) == 0;
  if (term) c = util::trim(c.substr(5));
  // the path and line go in as arguments, never into the script text
  c = util::replace_all(util::replace_all(c, "{file}", "\"$1\""), "{line}", "\"$2\"");
  std::string ln = std::to_string(std::max(1, line));
  std::vector<std::string> argv;
  if (term) {
    argv = terminal_cmd(util::basename(path), c);
    if (argv.empty()) {
      toast("No terminal found for the editor", warn);
      return;
    }
  } else {
    argv = {"/bin/sh", "-c", c};
  }
  argv.insert(argv.end(), {"sh", path, ln});
  util::spawn_detached(argv);
}

void App::claude_in_terminal(const std::string& cwd, int account, const std::string& arg) {
  auto& a = acc.list[std::clamp(account, 0, (int)acc.list.size() - 1)];
  std::string script = std::string("cd \"$1\" || exit 1; ") + (a.dir.empty() ? "" : "export CLAUDE_CONFIG_DIR=\"$3\"; ") +
                       "claude \"$2\"; echo; echo 'Done. Press Enter to close.'; read x";
  auto cmd = terminal_cmd("claude", script);
  if (cmd.empty()) {
    toast("No terminal found (st, alacritty, kitty, foot, xterm)", warn);
    return;
  }
  cmd.insert(cmd.end(), {"sh", cwd, arg, a.dir});
  util::spawn_detached(cmd);
}

namespace {
struct HookPreset {
  const char* label;
  const char* tip;
  const char* event;
  const char* matcher;
  const char* command;
};
const HookPreset kHookPresets[] = {
    {"Protect secrets", "Blocks Claude from editing .env, keys, .pem, credentials.json and .netrc files.", "PreToolUse",
     "Edit|Write|MultiEdit",
     R"HK(python3 -c "import sys,json,re;p=json.load(sys.stdin).get('tool_input',{}).get('file_path','');m=re.search(r'(^|/)(\.env[^/]*|id_rsa[^/]*|[^/]*\.pem|[^/]*\.key|credentials\.json|\.netrc)$',p);m and (print('Blocked: '+p+' looks like a secrets file',file=sys.stderr),sys.exit(2))")HK"},
    {"Format C/C++ after edits", "Runs clang-format on C/C++ files Claude edits (only if clang-format is installed).",
     "PostToolUse", "Edit|Write|MultiEdit",
     R"HK(python3 -c "import sys,json,subprocess,shutil;p=json.load(sys.stdin).get('tool_input',{}).get('file_path','');shutil.which('clang-format') and p.endswith(('.c','.cc','.cpp','.h','.hpp')) and subprocess.run(['clang-format','-i',p])")HK"},
    {"Log Bash commands", "Appends every shell command Claude runs to ~/.claude/bash-log.txt.", "PreToolUse", "Bash",
     R"HK(python3 -c "import sys,json,os,time;c=json.load(sys.stdin).get('tool_input',{}).get('command','');open(os.path.expanduser('~/.claude/bash-log.txt'),'a').write(time.strftime('%F %T ')+c.replace(chr(10),' ')+chr(10))")HK"},
    {"Block force-push and rm -rf /", "Stops `git push --force` and `rm -rf` on / or ~.", "PreToolUse", "Bash",
     R"HK(python3 -c "import sys,json,re;c=json.load(sys.stdin).get('tool_input',{}).get('command','');bad=re.search(r'git\s+push\s+.*(--force|-f\b)|rm\s+-[a-z]*r[a-z]*f?\s+(/|~|\$HOME)(\s|$)',c);bad and (print('Blocked: '+c,file=sys.stderr),sys.exit(2))")HK"},
};
const std::pair<const char*, const char*> kEvents[] = {{"PreToolUse", "Before Claude uses a tool"}, {"PostToolUse", "After Claude used a tool"},
                                                       {"UserPromptSubmit", "When you send a message"}, {"Notification", "When Claude needs you"},
                                                       {"Stop", "When Claude is done"},                {"SubagentStop", "When a subagent is done"},
                                                       {"SessionStart", "When a chat starts"},         {"SessionEnd", "When a chat ends"},
                                                       {"PreCompact", "Before a compact"}};
}  // namespace

void App::draw_hooks_settings(ojson& doc, bool& dirty) {
  float ts = text_size();
  ojson hooks = doc.contains("hooks") && doc["hooks"].is_object() ? doc["hooks"] : ojson::object();
  // a hand-edited file can hold odd shapes
  for (auto& [ev, arr] : hooks.items()) {
    if (!arr.is_array()) { arr = ojson::array(); continue; }
    for (size_t gi = arr.size(); gi-- > 0;) {
      if (!arr[gi].is_object()) { arr.erase(gi); continue; }
      ojson& hs = arr[gi]["hooks"];
      if (!hs.is_array()) hs = ojson::array();
      for (size_t hi = hs.size(); hi-- > 0;)
        if (!hs[hi].is_object()) hs.erase(hi);
    }
  }
  bool ch = false;
  auto command = [](const ojson& h) { return h.contains("command") && h["command"].is_string() ? h["command"].get<std::string>() : std::string(); };
  std::set<std::string> ready;

  sui::group("Ready-made");
  for (HookPreset p : kHookPresets) {
    static std::map<std::string, std::string> win_cmd;  // Windows: the program is "python", and paths come with backslashes
    if (plat::win) {
      auto& c = win_cmd[p.command];
      if (c.empty()) c = util::replace_all(util::replace_all(p.command, "python3 -c", "python -c"), ".get('file_path','')", ".get('file_path','').replace(chr(92),'/')");
      p.command = c.c_str();
    }
    ready.insert(p.command);
    bool have = false;
    if (hooks.contains(p.event))
      for (auto& g : hooks[p.event])
        for (auto& h : g["hooks"]) have |= command(h) == p.command;
    if (!sui::sw(p.label, &have, p.tip, "hook preset")) continue;
    ch = true;
    if (have) {
      ojson h = {{"type", "command"}, {"command", p.command}};
      hooks[p.event].push_back(ojson{{"matcher", p.matcher}, {"hooks", ojson::array({h})}});
    } else {
      for (auto& g : hooks[p.event])
        for (size_t hi = g["hooks"].size(); hi-- > 0;)
          if (command(g["hooks"][hi]) == p.command) g["hooks"].erase(hi);
    }
  }

  sui::group("Your own", "Commands Claude Code runs on this PC at set moments. They get the details as JSON on stdin. A command before a tool that ends with code 2 stops the tool, and "
                         "Claude reads why. They cost no usage.");
  for (auto& [ev, arr] : hooks.items()) {
    const char* when = ev.c_str();
    for (auto& [k, w] : kEvents)
      if (ev == k) when = w;
    bool tool = ev == "PreToolUse" || ev == "PostToolUse";
    for (size_t gi = 0; gi < arr.size(); gi++) {
      for (size_t hi = 0; hi < arr[gi]["hooks"].size(); hi++) {
        ojson& h = arr[gi]["hooks"][hi];
        std::string c = command(h);
        if (ready.count(c)) continue;
        ImGui::PushID((ev + std::to_string(gi) + "." + std::to_string(hi)).c_str());
        bool del = false;
        if (sui::block("", nullptr, ("hook " + ev + " " + when + " " + c).c_str())) {
          float w = sui::width(), x0 = ImGui::GetCursorPosX();
          ImGui::AlignTextToFramePadding();
          ui::text(when, F.medium, ts * 0.92f);
          if (tool) {
            std::string m = arr[gi].contains("matcher") && arr[gi]["matcher"].is_string() ? arr[gi]["matcher"].get<std::string>() : "";
            ImGui::SameLine(x0 + S(200));
            ImGui::SetNextItemWidth(w - S(200) - S(44));
            if (ui::input_hint("##m", "Which tools, like Edit|Write (empty: all)", &m)) arr[gi]["matcher"] = m, ch = true;
          }
          ImGui::SameLine(x0 + w - ts * 1.7f);
          del = ui::icon_button("del", IC_TRASH, "Remove this hook");
          ImGui::PushFont(F.mono, ts * 0.84f);
          ImGui::SetNextItemWidth(w);
          if (ui::input_hint("##c", "The command", &c)) h["command"] = c, h["type"] = "command", ch = true;
          ImGui::PopFont();
          sui::block_end();
        }
        ImGui::PopID();
        if (del) {
          arr[gi]["hooks"].erase(hi), ch = true;
          break;
        }
      }
    }
  }
  if (sui::row("Add one", nullptr, S(250), "hook new command event")) {
    if (ImGui::BeginCombo("##add", "When should it run?")) {
      for (auto& [k, w] : kEvents)
        if (ImGui::Selectable(w)) {
          ojson h = {{"type", "command"}, {"command", ""}}, g = ojson::object();
          if (!strcmp(k, "PreToolUse") || !strcmp(k, "PostToolUse")) g["matcher"] = "";
          g["hooks"] = ojson::array({h});
          hooks[k].push_back(g), ch = true;
        }
      ImGui::EndCombo();
    }
    sui::row_end();
  }
  if (ch) doc["hooks"] = hooks, dirty = true;

  sui::group("In the terminal", "Claude Code outside CCDesk.");
  std::string cur = doc.contains("statusLine") && doc["statusLine"].is_object() ? doc["statusLine"].value("command", std::string()) : "";
  static const std::string usage = "cat ~/.cache/ccdesk/bar 2>/dev/null";
  auto set = [&](const std::string& c) {
    if (c.empty()) doc.erase("statusLine");
    else doc["statusLine"] = {{"type", "command"}, {"command", c}};
    dirty = true;
  };
  if (sui::row("Status line", "The line at the bottom of Claude Code in a terminal.", S(250), "statusline usage")) {
    if (ImGui::BeginCombo("##sl", cur.empty() ? "None" : cur == usage ? "Limits and what's running" : "My own command")) {
      if (ImGui::Selectable("None", cur.empty())) set("");
      if (ImGui::Selectable("Limits and what's running", cur == usage)) set(usage);
      ImGui::EndCombo();
    }
    sui::row_end();
  }
  if (sui::row("Its command", "Prints one line.", S(340), "status line statusline")) {
    ImGui::PushFont(F.mono, ts * 0.84f);
    if (ui::input_hint("##slc", "None", &cur)) set(cur);
    ImGui::PopFont();
    sui::row_end();
  }
}

std::string App::preview_png(const std::string& path) {
  // at most 2 renders at a time
  static std::map<std::string, double> running;
  static std::set<std::string> failed;
  static bool cleaned = false;
  std::string dir = util::home() + "/.cache/ccdesk/thumbs";
  if (!cleaned) {
    cleaned = true;
    std::error_code ec;
    for (auto it = fs::directory_iterator(dir, ec); !ec && it != fs::directory_iterator(); it.increment(ec))
      if (util::now() - util::mtime(it->path().generic_string()) > 30 * 86400) fs::remove(it->path(), ec);
  }
  double mt = util::mtime(path);
  if (mt <= 0 || util::now() - mt < 10) return "";
  std::string key = std::to_string(std::hash<std::string>{}(path)) + "-" + std::to_string((long long)mt);
  std::string png = dir + "/" + key + ".png";
  if (util::exists(png)) {
    running.erase(png);
    return png;
  }
  if (failed.count(png)) return "";
  for (auto it = running.begin(); it != running.end();)
    if (util::now() - it->second > 45) failed.insert(it->first), it = running.erase(it);
    else ++it;
  if (running.count(png) || running.size() >= 2) return "";
  std::string l = util::lower(path);
  std::vector<std::string> argv;
  if (util::ends_with(l, ".mp4") || util::ends_with(l, ".webm") || util::ends_with(l, ".mkv")) {
    if (util::find_exe("ffmpeg").empty()) return failed.insert(png), "";
    argv = {"/bin/sh", "-c", "{ ffmpeg -loglevel error -y -ss 2 -i \"$1\" -frames:v 1 -vf scale=480:-1 \"$2.tmp.png\"; [ -s \"$2.tmp.png\" ] || "
                      "ffmpeg -loglevel error -y -i \"$1\" -frames:v 1 -vf scale=480:-1 \"$2.tmp.png\"; } && mv \"$2.tmp.png\" \"$2\"", "sh", path, png};
  } else if (util::ends_with(l, ".pdf")) {
    if (util::find_exe("pdftoppm").empty()) return failed.insert(png), "";
    argv = {"/bin/sh", "-c", "pdftoppm -png -f 1 -l 1 -singlefile -scale-to 900 \"$1\" \"$2.tmp\" && mv \"$2.tmp.png\" \"$2\"", "sh", path, png};
  } else {
    std::string br = plat::browser();
    if (br.empty()) return failed.insert(png), "";
    // parallel renders would fight over a profile lock
    argv = {"/bin/sh", "-c",
            "p=$(mktemp -d) || exit 1; timeout 40 \"$1\" --headless=new --disable-gpu --hide-scrollbars --mute-audio "
            "--user-data-dir=\"$p\" --window-size=1280,860 --virtual-time-budget=4000 --screenshot=\"$3.tmp.png\" \"$2\" "
            ">/dev/null 2>&1; rm -rf \"$p\"; [ -s \"$3.tmp.png\" ] && mv \"$3.tmp.png\" \"$3\"",
            "sh", br, plat::file_url(path), png};
  }
  util::mkdirs(dir);
  running[png] = util::now();
  util::spawn_detached(argv);
  return "";
}

// walks up to 60k entries
static std::vector<std::string> walk_pages(const std::string& cwd) {
  std::vector<std::pair<double, std::string>> found;
  std::error_code ec;
  int seen = 0;
  for (auto it = fs::recursive_directory_iterator(cwd, fs::directory_options::skip_permission_denied, ec);
       !ec && it != fs::recursive_directory_iterator() && ++seen < 60000; it.increment(ec)) {
    std::string name = it->path().filename().string();
    if (it->is_directory(ec)) {
      if (it.depth() >= 4 || name.empty() || name[0] == '.' || name == "node_modules" || name == "build" || name == "venv" ||
          name == "__pycache__" || name == "validate")
        it.disable_recursion_pending();
      continue;
    }
    std::string l = util::lower(name);
    if (util::ends_with(l, ".html") || util::ends_with(l, ".htm") || util::ends_with(l, ".pdf") || util::ends_with(l, ".svg"))
      found.push_back({util::mtime(it->path().generic_string()), it->path().generic_string()});
  }
  std::sort(found.begin(), found.end(), [](auto& a, auto& b) { return a.first > b.first; });
  std::vector<std::string> out;
  for (size_t i = 0; i < found.size() && i < 40; i++) out.push_back(found[i].second);
  return out;
}

std::vector<std::string> App::project_pages(const std::string& cwd) {
  struct C {
    double at = -100;
    std::vector<std::string> pages;
    std::future<std::vector<std::string>> job;
  };
  static std::map<std::string, C> cache;
  if (cwd.empty() || cwd == util::home() || cwd == "/") return {};
  auto& c = cache[cwd];
  if (c.job.valid() && c.job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) c.pages = c.job.get();
  if (!c.job.valid() && util::now() - c.at > 30) {
    c.at = util::now();
    c.job = std::async(std::launch::async, walk_pages, cwd);
  }
  return c.pages;
}

namespace {
const char* kAskFirst =
    "[The user turned on \"Ask me first\" for this message: before doing any work, ask with the AskUserQuestion tool. "
    "Ask 1 to 4 focused questions about the choices that most change the result (scope, approach, design, what "
    "\"done\" means), each with concrete options and your recommendation first. Don't ask what you can find out "
    "yourself. Only skip asking if the request already names the exact change and the exact files.]";
const char* kLookOnly =
    "[Look only: investigate and report, but don't change any files, don't commit, and don't run anything that "
    "modifies state. End with what you found and the plan you'd follow; then wait for me.]";
const char* kAskPlanning =
    "When you plan a multi-step task, or before a big or hard-to-undo change, ask the user clarifying questions with "
    "the AskUserQuestion tool first (a few focused questions with options and your recommendation), unless the "
    "request is already unambiguous.";
}  // namespace

int App::msg_mode(Session* s) {
  if (s->msg_mode >= 0) return s->msg_mode;
  json d = project_defaults(s->cwd);
  return d.contains("ask_first") && d["ask_first"].is_boolean() ? (d["ask_first"].get<bool>() ? 1 : 0)
                                                                 : (store.cfg.value("ask_first", false) ? 1 : 0);
}

std::string App::ask_planning_note(Session& s) {
  json d = project_defaults(s.cwd);
  bool on = d.contains("ask_when_planning") && d["ask_when_planning"].is_boolean() ? d["ask_when_planning"].get<bool>()
                                                                                  : store.cfg.value("ask_when_planning", true);
  return on ? kAskPlanning : "";
}

bool App::apply_msg_mode(Session* s, std::string& t) {
  int m = msg_mode(s);
  if (m == 1) t += std::string("\n\n") + kAskFirst;
  else if (m == 2) {
    t += std::string("\n\n") + kLookOnly;
    s->msg_mode = -1;
  } else if (m == 3) {
    s->msg_mode = -1;
    quick_answer(s, t);
    return false;
  }
  return true;
}

void App::undo_notes(Session* s, std::string& t) {
  for (auto [note, once] : {std::pair{kAskFirst, false}, std::pair{kLookOnly, true}})
    if (std::string n = std::string("\n\n") + note; util::ends_with(t, n)) {
      t.resize(t.size() - n.size());
      if (once) s->msg_mode = 2;
    }
}

void App::quick_answer(Session* s, const std::string& q) {
  quick.q = q;
  quick.a.clear();
  quick.busy = true;
  quick.open = true;
  std::string ctx;
  for (int i = (int)s->items.size() - 1; i >= 0 && ctx.size() < 3000; i--)
    if (s->items[i].shown() == ItemKind::Text && !s->items[i].text.empty()) {
      ctx = s->items[i].text.substr(0, util::utf8_len(s->items[i].text, 3000));
      break;
    }
  std::string prompt = (ctx.empty() ? "" : "Context (Claude's latest reply in my coding session):\n" + ctx + "\n\n---\n") +
                       "Answer briefly and directly, in plain text:\n" + q;
  std::string model = store.cfg.value("quick_model", std::string("haiku"));
  run_job("quick", {util::find_exe("claude"), "-p", "--model", model, "--effort", "low", "--tools", "", "--strict-mcp-config",
                    "--no-session-persistence", "--output-format", "json", prompt},
          s->account, s->cwd, [this](bool ok, const std::string& out) {
            quick.busy = false;
            try {
              auto p = out.rfind("{\"type\":\"result\"");
              json j = json::parse(p == std::string::npos ? util::trim(out) : out.substr(p));
              quick.a = j.value("result", std::string());
              if (j.value("is_error", false) && quick.a.empty()) quick.a = "Error: " + out.substr(0, 400);
            } catch (...) {
              quick.a = ok ? util::trim(out).substr(0, 4000) : "Couldn't get an answer:\n" + out.substr(0, 400);
            }
          });
}

void App::draw_quick_answer() {
  if (quick.open && !ImGui::IsPopupOpen("##quick")) ImGui::OpenPopup("##quick");
  float ts = text_size();
  ImGui::SetNextWindowSize(ImVec2(S(760), 0), ImGuiCond_Always);
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  if (!ui::begin_dialog("##quick", ImGuiWindowFlags_AlwaysAutoResize)) return;
  ui::dialog_head(IC_BOLT, ui::tint(6), "Quick answer", "From Haiku, without tools. It isn't added to the chat.");
  ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x);
  ui::text(util::ellipsize(util::first_line(quick.q, 200), 160).c_str(), F.medium, ts * 0.92f);
  ImGui::PopTextWrapPos();
  ImGui::Dummy(ImVec2(0, S(6)));
  static std::shared_ptr<void> cache;
  if (quick.busy) ui::text(IC_CLOCK "  Thinking…", F.ui, ts * 0.9f, dim);
  else {
    ImGui::BeginChild("##qa", ImVec2(ImGui::GetContentRegionAvail().x, std::min(S(520), ImGui::GetTextLineHeight() * 2 + ts * 1.6f * (1 + std::count(quick.a.begin(), quick.a.end(), '\n') + (float)quick.a.size() / 90))), false);
    md::sel_begin();
    md::render(quick.a, (int)quick.a.size() ^ (int)std::hash<std::string>{}(quick.a), cache, ImGui::GetContentRegionAvail().x - S(10), md::Opts{ts * 0.95f, 0, true});
    md::sel_end();
    ImGui::EndChild();
  }
  ImGui::Dummy(ImVec2(0, S(6)));
  if (!quick.busy && ui::ghost_button(IC_COPY "  Copy")) util::set_clipboard(quick.a);
  ImGui::SameLine();
  if (!quick.busy && ui::ghost_button(IC_COMMENTS "  Ask in the session instead") && cur()) {
    cur()->send(quick.q, "later");
    quick.open = false;
    ImGui::CloseCurrentPopup();
  }
  ImGui::SameLine();
  if (ui::button("Close", ImVec2(S(120), 0), true) || (ImGui::IsKeyPressed(ImGuiKey_Escape) && !ImGui::IsAnyItemActive())) {
    quick.open = false;
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
}

void App::draw_mode_button(Session* s) {
  float ts = text_size();
  int m = msg_mode(s);
  const char* icons[] = {IC_PLAY, IC_QUESTION, IC_EYE, IC_BOLT};
  const char* tips[] = {"Mode: just do it. Click for Ask me first, Look only, Quick answer",
                        "Mode: Claude asks you questions before it starts (this session)",
                        "Mode: look only. The next message won't change anything",
                        "Mode: quick answer. The next message goes to Haiku with no tools"};
  if (ui::icon_button("mode", icons[m], tips[m], m != 0, ts * 0.95f)) ImGui::OpenPopup("##msgmode");
  if (ImGui::BeginPopup("##msgmode")) {
    ui::text("How Claude handles your message", F.semi, ts * 0.8f, dim);
    struct O {
      int v;
      const char* label;
      const char* tip;
    } os[] = {{0, IC_PLAY "  Just do it", "Claude starts right away."},
              {1, IC_QUESTION "  Ask me questions first",
               "Claude asks clarifying questions (with options) before it starts, when something would change the "
               "result. Stays on for this session. Set the default in Settings > New chats."},
              {2, IC_EYE "  Look only, don't change anything", "For the next message: Claude investigates and reports a plan, then waits."},
              {3, IC_BOLT "  Quick answer (cheap)",
               "For the next message: a fast Haiku answer with no tools, shown in a popup. Doesn't touch this "
               "session's model, cache or context."}};
    for (auto& o : os) {
      if (ui::menu_item(o.label, nullptr, m == o.v)) s->msg_mode = o.v;
      if (ImGui::IsItemHovered()) ui::tooltip(o.tip);
    }
    ImGui::Separator();
    if (ui::menu_item(IC_TASKS "  Plan with me (plan mode + questions)", nullptr, false, s->alive)) {
      s->set_perm_mode("plan");
      s->msg_mode = 1;
    }
    if (!s->alive && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
      ui::tooltip("Start the session first (send a message).");
    else if (ImGui::IsItemHovered())
      ui::tooltip("Claude explores and asks you questions, then shows a plan for you to approve before it changes anything.");
    ImGui::EndPopup();
  }
}

json& App::project_defaults_rw(const std::string& cwd) {
  json& pm = store.cfg["project_meta"];
  if (!pm.is_object()) pm = json::object();
  std::string key = cwd;
  for (std::string p = cwd; !util::at_top(p); p = util::dirname(p))
    if (pm.contains(p) && pm[p].is_object() && pm[p].contains("defaults") && pm[p]["defaults"].is_object() && !pm[p]["defaults"].empty()) {
      key = p;
      break;
    }
  if (!pm[key].is_object()) pm[key] = json::object();
  json& d = pm[key]["defaults"];
  if (!d.is_object()) d = json::object();
  return d;
}

void App::remember_fact(Session* s, const std::string& text) {
  std::string fact = util::trim(text);
  if (fact.empty()) return;
  if (fact.size() > 1500) fact = util::ellipsize(fact, 1500);
  json& d = project_defaults_rw(s->cwd);
  std::string ap = d.value("append_prompt", std::string());
  if (ap.find(fact) != std::string::npos) {
    toast("Already remembered for this project.", ok);
    return;
  }
  if (ap.find("Project facts to always keep in mind:") == std::string::npos)
    ap += std::string(ap.empty() ? "" : "\n\n") + "Project facts to always keep in mind:";
  ap += "\n- " + fact;
  d["append_prompt"] = ap;
  save_config();
  toast("Remembered for " + util::basename(s->cwd) + ". Change it in Projects > Settings > Extra instructions. New and restarted sessions see it.", ok);
}

static bool g_recovery_read = false;

void App::pump_recovery() {
  {
    bool dirty = false;
    for (auto& sp : sessions) {
      if (sp->id.empty() || sp->perm_mode.empty()) continue;
      auto& m = store.session_meta(sp->id);
      if (m.perm != sp->perm_mode || m.ultracode != sp->ultracode) {
        m.perm = sp->perm_mode, m.ultracode = sp->ultracode, dirty = true;
        if (sp->alive && m.overnight_h == 0 && !m.nonstop)
          store.cfg["last_choice"][sp->cwd] = {{"perm", sp->perm_mode}, {"ultracode", sp->ultracode}};
      }
      if (!sp->model.empty() && m.model != sp->model) m.model = sp->model, dirty = true;
      if (!sp->effort.empty() && m.effort != sp->effort) m.effort = sp->effort, dirty = true;
      if (sp->account >= 0 && m.account != sp->account) m.account = sp->account, dirty = true;
      if ((sp->msg_mode == 0 || sp->msg_mode == 1) && m.msg_mode != sp->msg_mode) m.msg_mode = sp->msg_mode, dirty = true;
    }
    if (dirty) save_config();
  }
  if (!g_recovery_read) return;  // pump() runs before the first frame: don't wipe last run's list
  static double last = 0;
  if (util::now() - last < 5) return;
  last = util::now();
  json cur = json::array();
  for (auto& sp : sessions)
    if (sp->busy && !sp->id.empty()) cur.push_back({{"id", sp->id}, {"cwd", sp->cwd}, {"title", sp->title}});
  if (store.cfg.value("working_sessions", json::array()) != cur) {
    store.cfg["working_sessions"] = cur;
    save_config();
  }
}

void App::draw_recovery_modal() {
  static bool checked = false;
  static json list;
  if (!checked) {
    checked = true;
    g_recovery_read = true;
    list = store.cfg.value("working_sessions", json::array());
    if (!list.is_array() || !store.cfg.value("offer_recovery", true)) list = json::array();
    store.cfg["working_sessions"] = json::array();
    if (!list.empty()) ImGui::OpenPopup("##recover");
  }
  if (!ImGui::IsPopupOpen("##recover") && !list.empty()) ImGui::OpenPopup("##recover");
  float ts = text_size();
  ImGui::SetNextWindowSize(ImVec2(S(640), 0), ImGuiCond_Always);
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  if (!ui::begin_dialog("##recover", ImGuiWindowFlags_AlwaysAutoResize)) return;
  ui::dialog_head(IC_PLAY, ui::tint(1), "Claude was in the middle of something", "CCDesk (or the computer) closed while these chats were working.");
  ImGui::Dummy(ImVec2(0, S(4)));
  for (size_t i = 0; i < list.size() && i < 12; i++) {
    std::string t = list[i].value("title", std::string()), cwd = list[i].value("cwd", std::string());
    ImGui::PushID((int)i);
    ui::row("r", t.empty() ? "Chat without a title" : t.c_str(), {.icon = IC_COMMENT, .col = project_color(cwd), .right = project_label(cwd).c_str(), .h = ts * 2.3f});
    ImGui::PopID();
  }
  ImGui::Dummy(ImVec2(0, S(6)));
  bool close = false;
  if (ui::button(IC_PLAY "  Continue them", ImVec2(S(220), 0), true)) {
    for (auto& e : list) {
      std::string id = e.value("id", std::string()), cwd = e.value("cwd", std::string());
      Session* s = find(id);
      if (!s)
        for (auto& si : store.sessions_for(cwd))
          if (si.id == id) s = open_session(si);
      if (!s) continue;
      if (!s->alive) start(s);
      s->send("[CCDesk] CCDesk or the computer closed while you were working. Check what state things are in (background "
              "jobs were likely stopped) and continue where you left off.",
              "");
    }
    close = true;
  }
  ImGui::SameLine();
  if (ui::ghost_button("Just open them")) {
    for (auto& e : list) {
      std::string id = e.value("id", std::string()), cwd = e.value("cwd", std::string());
      if (!find(id))
        for (auto& si : store.sessions_for(cwd))
          if (si.id == id) open_session(si);
    }
    close = true;
  }
  ImGui::SameLine();
  if (ui::ghost_button("Dismiss") || ImGui::IsKeyPressed(ImGuiKey_Escape)) close = true;
  if (close) {
    list = json::array();
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
}
