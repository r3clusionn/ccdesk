#include <algorithm>

#include "app.h"
#include "imgui_stdlib.h"
#include "markdown.h"

using namespace theme;

int run_blocking(const std::vector<std::string>& argv, const std::string& cwd);

namespace {
struct Template {
  const char* name;
  const char* lang;
  const char* build;
  const char* test;
  const char* run;
  const char* lint;
  const char* ignore;
};

const Template kTemplates[] = {
    {"Blank", "", "", "", "", "", ""},
    {"C++ (meson)", "C++23, meson + ninja", "meson setup build --reconfigure && ninja -C build", "meson test -C build",
     "./build/{name}", "", "build/\n.cache/\ncompile_commands.json\n"},
    {"C++ (CMake)", "C++20, CMake", "cmake -B build && cmake --build build -j", "ctest --test-dir build",
     "./build/{name}", "", "build/\n.cache/\n"},
    {"Python", "Python 3, uv", "uv sync", "uv run pytest", "uv run python -m {name}", "uv run ruff check .",
     "__pycache__/\n.venv/\n*.egg-info/\n.pytest_cache/\n.ruff_cache/\n"},
    {"Rust", "Rust, cargo", "cargo build", "cargo test", "cargo run", "cargo clippy", "target/\n"},
    {"TypeScript / Node", "TypeScript, Node, npm", "npm run build", "npm test", "npm start", "npm run lint",
     "node_modules/\ndist/\n.env\n"},
    {"Web app (Vite)", "TypeScript, Vite", "npm run build", "npm test", "npm run dev", "npm run lint",
     "node_modules/\ndist/\n.env\n"},
    {"Go", "Go", "go build ./...", "go test ./...", "go run .", "go vet ./...", "/bin/\n"},
    {"Java (Gradle)", "Java, Gradle", "./gradlew build", "./gradlew test", "./gradlew run", "", ".gradle/\nbuild/\n"},
    {"Android", "Java, Android, Gradle", "./gradlew assembleDebug", "./gradlew test", "", "",
     ".gradle/\nbuild/\nlocal.properties\n*.iml\n.idea/\n"},
    {"Docs / writing", "Markdown", "", "", "", "", ""},
};

struct Wiz {
  int step = 0;
  std::string name, parent, what, audience;
  int tmpl = 0;
  std::string lang, build, test, run, lint;
  bool tests = true, small_commits = true, ask_deps = true, simple = true, verify = true, explain = true;
  std::string never, notes;
  int perm = 0;
  bool f_git = true, f_claude = true, f_readme = true, f_ignore = true, f_settings = true, f_cmds = true,
       f_handoffs = true;
  int finish = 1;
  std::string claude_md;
  bool md_edited = false;
  std::shared_ptr<void> preview;
};

const char* kPerms[] = {"default", "acceptEdits", "plan", "auto"};
const char* kPermLabels[] = {"Ask first", "Accept edits", "Plan first", "Auto"};

std::string first_cmd(const std::string& c) {
  auto p = c.find("&&");
  std::string f = util::trim(p == std::string::npos ? c : c.substr(0, p));
  return f;
}

std::string gen_claude_md(const Wiz& w) {
  std::string n = util::trim(w.name);
  std::string md = "# " + n + "\n\n";
  md += util::trim(w.what).empty() ? "Describe the project here.\n" : util::trim(w.what) + "\n";
  if (!util::trim(w.audience).empty()) md += "\nFor: " + util::trim(w.audience) + "\n";
  if (!util::trim(w.lang).empty()) md += "\n## Stack\n\n" + util::trim(w.lang) + "\n";
  std::string cmds;
  auto add = [&](const char* label, const std::string& c) {
    if (!util::trim(c).empty()) cmds += "- " + std::string(label) + ": `" + util::replace_all(util::trim(c), "{name}", n) + "`\n";
  };
  add("Build", w.build);
  add("Test", w.test);
  add("Run", w.run);
  add("Lint", w.lint);
  if (!cmds.empty()) md += "\n## Commands\n\n" + cmds;
  std::string rules;
  if (w.simple) rules += "- Prefer the simplest solution that works; no speculative abstractions.\n";
  if (w.tests) rules += "- Add or update tests for new behavior.\n";
  if (w.verify) rules += "- Build and run the tests before saying something is done; report real output.\n";
  if (w.ask_deps) rules += "- Ask before adding a new dependency.\n";
  if (w.small_commits) rules += "- Keep commits small and focused. Never push unless asked.\n";
  if (w.explain) rules += "- After a change, explain briefly what changed and why.\n";
  for (auto& l : util::split(w.never, '\n'))
    if (!util::trim(l).empty()) rules += "- Never: " + util::trim(l) + "\n";
  if (!rules.empty()) md += "\n## How to work here\n\n" + rules;
  if (!util::trim(w.notes).empty()) md += "\n## Notes\n\n" + util::trim(w.notes) + "\n";
  if (w.f_handoffs) md += "\n## Handoffs\n\nHandoff documents for continuing work across sessions live in `.claude/handoffs/`.\n";
  return md;
}

bool next_button(const char* label, bool enabled = true) {
  return ui::button(label, ImVec2(S(150), 0), true, enabled);
}

}  // namespace

void App::draw_project_wizard() {
  static Wiz w;
  if (show_wizard) {
    w = Wiz{};
    w.parent = util::home() + "/src";
    ImGui::OpenPopup("##wizard");
    show_wizard = false;
  }
  float ts = text_size();
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSize(ImVec2(S(820), S(760)));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(28), S(22)));
  if (!ImGui::BeginPopupModal("##wizard", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoTitleBar)) {
    ImGui::PopStyleVar();
    return;
  }
  const char* steps[] = {"Basics", "Stack", "How Claude works", "Files", "Review"};
  {
    float aw = ImGui::GetContentRegionAvail().x;
    ImVec2 p = ImGui::GetCursorScreenPos();
    auto* dl = ImGui::GetWindowDrawList();
    float seg = aw / 5;
    for (int i = 0; i < 5; i++) {
      ImVec2 c(p.x + seg * i + S(14), p.y + S(14));
      bool done = i < w.step, on = i == w.step;
      float lx = c.x + S(28) + ui::text_w(steps[i], F.medium, ts * 0.78f);
      if (i < 4 && lx < c.x + seg - S(24)) dl->AddLine(ImVec2(lx, c.y), ImVec2(c.x + seg - S(22), c.y), done ? accent : alpha(text, 0.12f), S(2));
      dl->AddCircleFilled(c, S(13), done || on ? accent : raised);
      std::string num = done ? IC_CHECK : std::to_string(i + 1);
      float nw = ui::text_w(num.c_str(), F.semi, ts * 0.8f);
      dl->AddText(F.semi, ts * 0.8f, ImVec2(c.x - nw * 0.5f, c.y - ts * 0.4f), done || on ? on_accent : dim,
                  num.c_str());
      dl->AddText(F.medium, ts * 0.78f, ImVec2(c.x + S(18), c.y - ts * 0.4f), on ? text : dim, steps[i]);
    }
    ImGui::Dummy(ImVec2(aw, S(36)));
  }
  ImGui::Separator();
  ImGui::Dummy(ImVec2(0, S(6)));
  ImGui::BeginChild("##wbody", ImVec2(0, -S(58)));
  ui::vscroll_only();
  std::string path = util::expand(util::trim(w.parent)) + "/" + util::trim(w.name);
  auto label = [&](const char* t) { ui::text(t, F.medium, ts * 0.85f, dim); };
  auto wrap = [&](const char* t) { ui::info(t); };

  if (w.step == 0) {
    ui::text("What are you starting?", F.semi, ts * 1.3f);
    wrap("A few quick questions. Everything here goes into the files CCDesk creates, so Claude knows the project "
         "from its first message.");
    ImGui::Dummy(ImVec2(0, S(8)));
    label("Project name");
    ImGui::SetNextItemWidth(-1);
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    ui::input_hint("##n", "my-project", &w.name);
    label("Where");
    ImGui::SetNextItemWidth(-1);
    ImGui::InputText("##p", &w.parent);
    bool exists = !util::trim(w.name).empty() && util::exists(path);
    ui::text((IC_FOLDER "  " + util::tilde(path)).c_str(), F.mono, ts * 0.78f, exists ? warn : faint);
    if (exists) ui::info("Already exists: files that exist are kept.");
    ImGui::Dummy(ImVec2(0, S(6)));
    label("What is it?");
    ui::info("One or two sentences.");
    ImGui::InputTextMultiline("##w", &w.what, ImVec2(-1, S(110)), ImGuiInputTextFlags_WordWrap);
    label("Who is it for?");
    ui::info("Optional.");
    ImGui::SetNextItemWidth(-1);
    ui::input_hint("##a", "just me / my team / customers…", &w.audience);
  } else if (w.step == 1) {
    ui::text("What's it built with?", F.semi, ts * 1.3f);
    wrap("Pick the closest starting point; you can edit every command. These go into CLAUDE.md and are pre-approved "
         "so Claude can build and test without asking each time.");
    ImGui::Dummy(ImVec2(0, S(8)));
    int nt = (int)(sizeof kTemplates / sizeof kTemplates[0]);
    float cw = (ImGui::GetContentRegionAvail().x - S(8) * 3) / 4;
    for (int i = 0; i < nt; i++) {
      if (i % 4) ImGui::SameLine(0, S(8));
      ImGui::PushID(i);
      bool on = w.tmpl == i;
      ImGui::PushStyleColor(ImGuiCol_Button, on ? accent_soft : raised);
      ImGui::PushStyleColor(ImGuiCol_Text, on ? accent : text);
      if (ImGui::Button(kTemplates[i].name, ImVec2(cw, ts * 2.2f))) {
        w.tmpl = i;
        auto& t = kTemplates[i];
        w.lang = t.lang;
        w.build = t.build;
        w.test = t.test;
        w.run = t.run;
        w.lint = t.lint;
      }
      ImGui::PopStyleColor(2);
      ImGui::PopID();
    }
    ImGui::Dummy(ImVec2(0, S(8)));
    label("Language / framework");
    ImGui::SetNextItemWidth(-1);
    ui::input_hint("##l", "e.g. TypeScript with React", &w.lang);
    float half = (ImGui::GetContentRegionAvail().x - S(12)) / 2;
    auto cmd = [&](const char* l, const char* id, std::string& v, const char* hint) {
      ImGui::BeginGroup();
      label(l);
      ImGui::SetNextItemWidth(half);
      ImGui::PushFont(F.mono, ts * 0.85f);
      ui::input_hint(id, hint, &v);
      ImGui::PopFont();
      ImGui::EndGroup();
    };
    cmd("Build", "##b", w.build, "make");
    ImGui::SameLine(0, S(12));
    cmd("Test", "##t", w.test, "make test");
    cmd("Run", "##r", w.run, "./app");
    ImGui::SameLine(0, S(12));
    cmd("Lint / format", "##li", w.lint, "optional");
  } else if (w.step == 2) {
    ui::text("How should Claude work here?", F.semi, ts * 1.3f);
    wrap("These become the project's ground rules in CLAUDE.md.");
    ImGui::Dummy(ImVec2(0, S(8)));
    ui::check("Prefer simple solutions, no over-engineering", &w.simple);
    ui::check("Write tests for new behavior", &w.tests);
    ui::check("Build and test before saying it's done", &w.verify);
    ui::check("Ask before adding dependencies", &w.ask_deps);
    ui::check("Small commits, never push unless asked", &w.small_commits);
    ui::check("Briefly explain each change", &w.explain);
    ImGui::Dummy(ImVec2(0, S(6)));
    label("Things Claude must never do");
    ui::info("One per line.");
    ImGui::InputTextMultiline("##nv", &w.never, ImVec2(-1, S(80)));
    label("Anything else it should know");
    ui::info("Style, gotchas, links.");
    ImGui::InputTextMultiline("##nt", &w.notes, ImVec2(-1, S(80)), ImGuiInputTextFlags_WordWrap);
    label("Permissions in this project");
    ui::segmented("perm", &w.perm, kPermLabels, 4, -1);
  } else if (w.step == 3) {
    ui::text("Files to create", F.semi, ts * 1.3f);
    wrap("Existing files are never overwritten.");
    ImGui::Dummy(ImVec2(0, S(8)));
    auto opt = [&](const char* l, bool* v, const char* d) {
      ui::check(l, v);
      ui::info(d);
    };
    opt("git repository", &w.f_git, "git init");
    opt("CLAUDE.md", &w.f_claude, "project memory Claude reads every session");
    opt("README.md", &w.f_readme, "what it is and how to build it");
    opt(".gitignore", &w.f_ignore, "build output and secrets for the chosen stack");
    opt(".claude/settings.json", &w.f_settings, "permission mode, pre-approved build/test, .env protected");
    opt("Starter slash commands", &w.f_cmds, "/build, /test, /check in .claude/commands");
    opt("Handoffs folder", &w.f_handoffs, ".claude/handoffs for picking up where you left off");
  } else {
    ui::text("Review", F.semi, ts * 1.3f);
    if (!w.md_edited) w.claude_md = gen_claude_md(w);
    label("CLAUDE.md");
    ui::info("Edit freely.");
    ImGui::PushFont(F.mono, ts * 0.82f);
    if (ImGui::InputTextMultiline("##md", &w.claude_md, ImVec2(-1, S(300)))) w.md_edited = true;
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, S(6)));
    label("When it's created");
    ui::info(w.finish == 1 ? "Claude asks you a few multiple-choice questions about anything still open, then sets "
                             "up the folder structure and a minimal working version."
                           : w.finish == 0 ? "A new session opens in the project, ready for your first message."
                                           : "Nothing else happens; the project appears in Projects.");
    const char* fin[] = {"Open an empty session", "Claude interviews me & scaffolds", "Just create the files"};
    ui::segmented("fin", &w.finish, fin, 3, -1);
  }
  ImGui::EndChild();

  ImGui::Separator();
  ImGui::Dummy(ImVec2(0, S(4)));
  if (ui::ghost_button("Cancel")) ImGui::CloseCurrentPopup();
  ImGui::SameLine();
  float rx = ImGui::GetContentRegionAvail().x;
  ImGui::SetCursorPosX(ImGui::GetCursorPosX() + rx - S(150) * 2 - S(8));
  if (ui::button(IC_CHEV_LEFT "  Back", ImVec2(S(150), 0), false, w.step > 0)) w.step--;
  ImGui::SameLine(0, S(8));
  bool valid = !util::trim(w.name).empty() && w.name.find('/') == std::string::npos;
  if (w.step < 4) {
    if (next_button("Next  " IC_CHEV_RIGHT, valid)) w.step++;
  } else if (next_button(IC_CHECK "  Create", valid)) {
    std::string n = util::trim(w.name);
    util::mkdirs(path);
    auto put = [&](const std::string& rel, const std::string& content) {
      std::string f = path + "/" + rel;
      if (util::exists(f)) return;
      util::mkdirs(util::dirname(f));
      util::write_file(f, content);
    };
    if (w.f_git && !util::exists(path + "/.git")) run_blocking({"git", "init", "-q"}, path);
    if (w.f_claude) put("CLAUDE.md", w.claude_md);
    if (w.f_readme) {
      std::string r = "# " + n + "\n\n" + (util::trim(w.what).empty() ? "" : util::trim(w.what) + "\n");
      if (!util::trim(w.build).empty() || !util::trim(w.run).empty()) {
        r += "\n## Getting started\n\n```sh\n";
        if (!util::trim(w.build).empty()) r += util::replace_all(util::trim(w.build), "{name}", n) + "\n";
        if (!util::trim(w.run).empty()) r += util::replace_all(util::trim(w.run), "{name}", n) + "\n";
        r += "```\n";
      }
      put("README.md", r);
    }
    if (w.f_ignore) put(".gitignore", std::string(kTemplates[w.tmpl].ignore) + ".env\n.env.*\n.claude/settings.local.json\n");
    if (w.f_settings) {
      json allow = json::array();
      for (auto* c : {&w.build, &w.test, &w.lint})
        if (!util::trim(*c).empty()) allow.push_back("Bash(" + util::replace_all(first_cmd(*c), "{name}", n) + ":*)");
      json st = {{"permissions",
                  {{"defaultMode", kPerms[w.perm]}, {"allow", allow}, {"deny", {"Read(./.env)", "Read(./.env.*)"}}}}};
      put(".claude/settings.json", st.dump(2) + "\n");
    }
    if (w.f_cmds) {
      auto c = [&](const std::string& v) { return util::replace_all(util::trim(v), "{name}", n); };
      if (!util::trim(w.build).empty())
        put(".claude/commands/build.md", "---\ndescription: Build the project and fix any errors\n---\n\nRun `" +
                                             c(w.build) + "`. If it fails, fix the errors and build again until it passes.\n");
      if (!util::trim(w.test).empty())
        put(".claude/commands/test.md", "---\ndescription: Run the tests and fix failures\nargument-hint: [filter]\n---\n\nRun `" +
                                            c(w.test) + "` $ARGUMENTS. Fix real failures (not the tests' expectations unless they are wrong), then run them again.\n");
      put(".claude/commands/check.md",
          "---\ndescription: Review the uncommitted changes before committing\n---\n\nLook at `git diff` and review it "
          "for bugs, leftovers and missing tests. Fix what's clearly wrong, list anything you're unsure about.\n");
    }
    if (w.f_handoffs) util::mkdirs(path + "/.claude/handoffs");
    store.add_project(path);
    set_project(path);
    view = View::Projects;
    if (w.finish == 0) {
      new_session(path);
    } else if (w.finish == 1) {
      new_session(path,
                  "This is a brand-new project (see CLAUDE.md). Use the AskUserQuestion tool to ask me, a few at a "
                  "time and with sensible options, about anything you still need to know to scaffold it (structure, "
                  "libraries, features for a first version). Then create a minimal, working first version: folder "
                  "layout, build setup, a tiny piece of real functionality and a test, and make sure it builds and the "
                  "test passes. Update CLAUDE.md with anything important you learn. Keep it small.");
    }
    toast("Created " + util::tilde(path), ok);
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
  ImGui::PopStyleVar();
}
