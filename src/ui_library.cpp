#include <unistd.h>

#include <algorithm>

#include "app.h"
#include "imgui_stdlib.h"
#include "markdown.h"

using namespace theme;

namespace {
std::string jstr(const json& j, const char* k) {
  auto it = j.find(k);
  return (it != j.end() && it->is_string()) ? it->get<std::string>() : "";
}

// "key: value" lines between --- markers
struct FrontDoc {
  std::vector<std::pair<std::string, std::string>> fm;
  std::string body;
  std::string get(const std::string& k) const {
    for (auto& [a, b] : fm)
      if (a == k) return b;
    return "";
  }
  void set(const std::string& k, const std::string& v) {
    for (auto& [a, b] : fm)
      if (a == k) {
        b = v;
        return;
      }
    fm.push_back({k, v});
  }
};

FrontDoc parse_front(const std::string& s) {
  FrontDoc d;
  if (!s.starts_with("---")) {
    d.body = s;
    return d;
  }
  auto end = s.find("\n---", 3);
  if (end == std::string::npos) {
    d.body = s;
    return d;
  }
  for (auto& line : util::split(s.substr(4, end - 4), '\n')) {
    auto c = line.find(':');
    if (c == std::string::npos) continue;
    std::string v = util::trim(line.substr(c + 1));
    if (v.size() >= 2 && (v.front() == '"' || v.front() == '\'') && v.back() == v.front()) v = v.substr(1, v.size() - 2);
    d.fm.push_back({util::trim(line.substr(0, c)), v});
  }
  auto nl = s.find('\n', end + 4);
  d.body = nl == std::string::npos ? "" : s.substr(nl + 1);
  while (d.body.starts_with("\n")) d.body.erase(0, 1);
  return d;
}

std::string yaml_val(const std::string& v) {
  if (v.empty()) return "\"\"";
  if (v.find_first_of(":#\"'{}[]&*!|>%@`") != std::string::npos || v.front() == ' ' || v.back() == ' ') {
    std::string e = "\"";
    for (char c : v) e += c == '"' ? std::string("\\\"") : std::string(1, c);
    return e + "\"";
  }
  return v;
}

std::string write_front(const FrontDoc& d) {
  std::string s = "---\n";
  for (auto& [k, v] : d.fm)
    if (!v.empty()) s += k + ": " + yaml_val(v) + "\n";
  s += "---\n\n" + d.body;
  if (!s.ends_with("\n")) s += "\n";
  return s;
}

std::string clean_name(const std::string& n) {
  std::string out;
  for (char c : util::lower(util::trim(n))) {
    if (isalnum((unsigned char)c) || c == '-' || c == '_' || c == ':') out += c;
    else if (c == ' ' && !out.empty() && out.back() != '-') out += '-';
  }
  return out;
}

void reload_all(App& app) {
  for (auto& s : app.sessions)
    if (s->alive) {
      s->request("reload_skills", json::object(), [ss = s.get()](const json& r, const std::string& e) {
        if (e.empty() && r.contains("commands")) ss->init["commands"] = r["commands"];
      });
      s->request("reload_plugins", json::object(), [ss = s.get()](const json& r, const std::string& e) {
        if (e.empty() && r.contains("commands")) ss->init["commands"] = r["commands"];
        if (e.empty() && r.contains("agents")) ss->init["agents"] = r["agents"];
      });
    }
}

struct Entry {
  std::string name, path, scope, desc;
  bool builtin = false;
  std::string model;
  double changed = 0;
  std::string color = "";
};

double g_scanned = 0;

std::vector<std::pair<std::string, std::string>> lib_roots(App& app) {
  std::vector<std::pair<std::string, std::string>> r;
  auto add = [&](const std::string& d, const std::string& label) {
    if (d.empty() || d == "/" || d == util::home()) return;
    for (auto& [p, l] : r)
      if (p == d) return;
    r.push_back({d, label});
  };
  std::vector<std::string> open = {app.project};
  if (Session* s = app.cur()) open.push_back(s->cwd);
  for (auto& o : open)
    for (std::string d = o; !util::at_top(d) && d != util::home(); d = util::dirname(d)) add(d, "This project (" + util::basename(d) + ")");
  for (auto& p : app.store.projects) add(p.path, "Only in " + util::basename(p.path));
  return r;
}

bool rescan_due(App& app) {
  static std::string at;
  std::string here = app.project + "\n" + (app.cur() ? app.cur()->cwd : "") + "\n" + std::to_string((int)app.view);
  if (here == at && util::now() - g_scanned < 3) return false;
  at = here, g_scanned = util::now();
  return true;
}

bool is_new_file(const Entry& e) { return e.changed > util::now() - 7 * 86400; }

const char* kColors[] = {"", "red", "blue", "green", "yellow", "purple", "orange", "pink", "cyan"};
const int kColorTint[] = {-1, 7, 0, 3, 6, 2, 1, 4, 5};
ImU32 agent_col(const std::string& color, const std::string& name) {
  for (int i = 1; i < 9; i++)
    if (color == kColors[i]) return ui::tint(kColorTint[i]);
  return ui::tint_for(name);
}

void field(const char* label, const char* tip = nullptr) {
  ImGui::Dummy(ImVec2(0, S(3)));
  ui::text(label, F.medium, text_size() * 0.84f, dim);
  if (tip) ui::info(tip);
}

void group_head(const std::string& s) {
  bool own = s.rfind("Yours", 0) == 0, here = s.rfind("This project", 0) == 0, only = s.rfind("Only in", 0) == 0, plug = s == "From plugins";
  ui::heading(s.c_str(), ui::tint(own ? 3 : here ? 0 : only ? 1 : plug ? 2 : 9), own ? IC_USER : here ? IC_FOLDER_OPEN : only ? IC_FOLDER : plug ? IC_PUZZLE : IC_CUBE);
}

}  // namespace

void App::draw_agents_lib(float W, float H) {
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(28), S(18)));
  ImGui::BeginChild("##agents", ImVec2(W, H), ImGuiChildFlags_AlwaysUseWindowPadding);
  ui::vscroll_only();
  float ts = text_size();
  static std::string sel_path;
  static FrontDoc doc;
  static std::string name, loaded;
  static int scope = 0;
  static std::shared_ptr<void> preview;

  static std::vector<Entry> files;
  auto scan = [&](const std::string& dir, const std::string& sc) {
    for (auto& f : util::list_dir(dir)) {
      if (!util::ends_with(f, ".md")) continue;
      auto txt = util::read_file(dir + "/" + f).value_or("");
      auto d = parse_front(txt);
      files.push_back({d.get("name").empty() ? f.substr(0, f.size() - 3) : d.get("name"), dir + "/" + f, sc,
                       d.get("description"), false, d.get("model"), util::mtime(dir + "/" + f), d.get("color")});
    }
  };
  if (rescan_due(*this)) {
    files.clear();
    for (auto& [d, label] : lib_roots(*this)) scan(d + "/.claude/agents", label);
    scan(util::home() + "/.claude/agents", "Yours, all projects");
  }
  std::vector<Entry> list = files;
  Session* here = cur();
  bool adv = store.cfg.value("opus_advisor", false);
  const char* kOwn = "Added by CCDesk";
  list.push_back({"advisor", "", kOwn, "Gives a short second opinion at hard points. Switch it with Settings > Token saving.", true, adv ? "opus, on" : "opus, off"});
  if (here && here->init.contains("agents") && here->init["agents"].is_array())
    for (bool plugin : {true, false})
      for (auto& a : here->init["agents"]) {
        std::string n = jstr(a, "name");
        if ((n.find(':') != std::string::npos) != plugin) continue;
        if (std::any_of(list.begin(), list.end(), [&](auto& e) { return e.name == n; })) continue;
        list.push_back({n, "", plugin ? "From plugins" : "Built into Claude Code", jstr(a, "description"), true, jstr(a, "model")});
      }

  float left = std::clamp(ImGui::GetContentRegionAvail().x * 0.36f, S(220), S(330));
  ImGui::BeginChild("##alist", ImVec2(left, 0), ImGuiChildFlags_None);
  ui::vscroll_only();
  if (ui::button(IC_PLUS "  New agent", ImVec2(-1, 0), true)) {
    sel_path = "new";
    doc = FrontDoc{};
    doc.set("name", "");
    doc.set("description", "");
    doc.set("tools", "");
    doc.set("model", "inherit");
    doc.body = "You are a focused specialist. When invoked:\n\n1. …\n2. …\n\nReport back with a short summary of what "
               "you found or changed.\n";
    name.clear();
    loaded = "new";
  }
  if (ui::button(IC_DOWNLOAD "  Presets", ImVec2(-1, 0))) {
    sel_path.clear();
    loaded.clear();
  }
  ImGui::Dummy(ImVec2(0, S(6)));
  std::string last_scope;
  for (auto& e : list) {
    if (e.scope != last_scope) group_head(last_scope = e.scope);
    ImGui::PushID((e.path + "|" + e.name).c_str());
    bool on = !e.path.empty() ? sel_path == e.path : sel_path == "builtin:" + e.name;
    std::string sub = (e.model.empty() || e.model == "inherit" ? "" : e.model + "  ·  ") + e.desc;
    if (ui::row("e", e.name.c_str(), {.icon = agent_icon(e.name), .col = agent_col(e.color, e.name), .sel = on, .sub = sub.empty() ? " " : sub.c_str(),
                                      .right = is_new_file(e) ? "new" : nullptr, .right_col = ok, .w = ImGui::GetContentRegionAvail().x - S(6)})) {
      sel_path = e.path.empty() ? "builtin:" + e.name : e.path;
      if (!e.path.empty()) {
        doc = parse_front(util::read_file(e.path).value_or(""));
        name = e.name;
        loaded = e.path;
      } else {
        doc = FrontDoc{};
        doc.set("name", e.name);
        doc.set("description", e.desc);
        doc.set("group", e.scope);
        doc.set("model", e.model);
        loaded = "builtin";
      }
    }
    ImGui::PopID();
  }
  ImGui::EndChild();
  ImGui::SameLine(0, S(20));

  ImGui::BeginChild("##aedit", ImVec2(0, 0), ImGuiChildFlags_None);
  ui::vscroll_only();
  if (sel_path.empty()) {
    draw_agent_presets(ImGui::GetContentRegionAvail().x - S(8));
  } else if (loaded == "builtin") {
    std::string sub = doc.get("group") + (doc.get("model").empty() ? "" : "  ·  Model: " + doc.get("model"));
    ui::head(agent_icon(doc.get("name")), agent_col("", doc.get("name")), doc.get("name").c_str(), sub.c_str());
    ImGui::Dummy(ImVec2(0, S(4)));
    ImGui::PushTextWrapPos(0);
    ui::text(doc.get("description").c_str(), F.ui, ts * 0.9f, dim);
    ImGui::PopTextWrapPos();
  } else {
    bool is_new = loaded == "new";
    std::string where = is_new ? "" : util::tilde(loaded), nm = doc.get("name");
    ui::head(is_new && nm.empty() ? IC_PLUS : agent_icon(nm), agent_col(doc.get("color"), nm), is_new ? "New agent" : ("Edit " + name).c_str(), where.c_str());
    ImGui::Dummy(ImVec2(0, S(2)));
    float FW = ImGui::GetContentRegionAvail().x, scw = std::min(S(280), FW * 0.5f);
    field("Name");
    ImGui::SetNextItemWidth(is_new ? FW - scw - S(12) : FW);
    if (ui::input_hint("##n", "code-reviewer", &nm)) doc.set("name", clean_name(nm));
    if (is_new) {
      ImGui::SameLine(0, S(12));
      const char* sc[] = {"All projects", "This project"};
      ui::segmented("sc", &scope, sc, 2, scw);
    }
    field("When should Claude use it?");
    std::string desc = doc.get("description");
    if (ui::input_area("##d", "e.g. After code changes, to look for bugs before a commit", &desc, ImVec2(-1, S(70)))) doc.set("description", desc);
    field("Tools", "Comma separated. Empty: all tools.");
    std::string tools = doc.get("tools");
    ImGui::SetNextItemWidth(-1);
    if (ui::input_hint("##t", "Read, Grep, Glob, Bash", &tools)) doc.set("tools", tools);
    ImGui::BeginGroup();
    field("Model");
    std::string model = doc.get("model");
    ImGui::SetNextItemWidth(S(200));
    if (ImGui::BeginCombo("##m", model.empty() ? "inherit" : model.c_str())) {
      for (auto m : {"inherit", "fable", "opus", "sonnet", "haiku"})
        if (ImGui::Selectable(m, model == m)) doc.set("model", m);
      ImGui::EndCombo();
    }
    ImGui::EndGroup();
    ImGui::SameLine(0, S(24));
    ImGui::BeginGroup();
    field("Color");
    {
      std::string color = doc.get("color");
      auto* dl = ImGui::GetWindowDrawList();
      float d = ImGui::GetFrameHeight();
      for (int i = 0; i < 9; i++) {
        if (i) ImGui::SameLine(0, S(2));
        ImGui::PushID(i);
        ImVec2 q = ImGui::GetCursorScreenPos(), c(q.x + d * 0.5f, q.y + d * 0.5f);
        if (ImGui::InvisibleButton("##col", ImVec2(d, d))) doc.set("color", kColors[i]);
        bool hv = ImGui::IsItemHovered();
        if (hv) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand), ui::tooltip(i ? kColors[i] : "none");
        if (i) dl->AddCircleFilled(c, d * (hv ? 0.33f : 0.28f), ui::tint(kColorTint[i]), 24);
        else ui::dtext(dl, ImVec2(c.x - ui::text_w(IC_TIMES, F.ui, ts * 0.8f) * 0.5f, c.y), IC_TIMES, F.ui, ts * 0.8f, hv ? text : dim);
        if (color == kColors[i]) dl->AddCircle(c, d * 0.42f, text, 28, S(1.5f));
        ImGui::PopID();
      }
    }
    ImGui::EndGroup();
    field("Instructions", "The agent's system prompt.");
    ImGui::PushFont(F.mono, ts * 0.85f);
    ImGui::InputTextMultiline("##b", &doc.body, ImVec2(-1, std::max(S(220), ImGui::GetContentRegionAvail().y - S(60))),
                              ImGuiInputTextFlags_WordWrap);
    ImGui::PopFont();
    bool valid = !doc.get("name").empty() && !doc.get("description").empty();
    if (ui::button(IC_CHECK "  Save agent", ImVec2(S(160), 0), true, valid)) {
      std::string dir = scope == 1 ? project + "/.claude/agents" : util::home() + "/.claude/agents";
      std::string path = is_new ? dir + "/" + doc.get("name") + ".md" : loaded;
      if (util::write_file(path, write_front(doc))) {
        toast("Saved " + util::tilde(path), ok);
        sel_path = loaded = path;
        g_scanned = 0;
        name = doc.get("name");
        reload_all(*this);
      } else {
        toast("Couldn't save " + path, bad);
      }
    }
    if (!is_new) {
      ImGui::SameLine();
      if (ui::ghost_button(IC_TRASH "  Delete")) ImGui::OpenPopup("del");
      if (ImGui::BeginPopup("del")) {
        ui::text(("Delete " + util::tilde(loaded) + "?").c_str(), F.ui, ts * 0.9f);
        if (ui::button("Delete", ImVec2(0, 0), true)) {
          unlink(loaded.c_str());
          sel_path.clear();
          g_scanned = 0;
          toast("Deleted", ok);
          ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
      }
    }
    if (Session* s = cur(); s && s->alive) {
      ImGui::SameLine();
      if (ui::ghost_button(IC_MAGIC "  Let Claude write it")) {
        std::string req = "Create a Claude Code subagent definition file at `" +
                          (scope == 1 ? project + "/.claude/agents/" : util::home() + "/.claude/agents/") +
                          (doc.get("name").empty() ? "<name>" : doc.get("name")) +
                          ".md` (YAML front matter with name, description, optional tools and model; then the system "
                          "prompt). Purpose: " +
                          (doc.get("description").empty() ? "(ask me)" : doc.get("description"));
        s->send(req);
        view = View::Chat;
      }
    }
  }
  ImGui::EndChild();
  ImGui::EndChild();
  ImGui::PopStyleVar();
  (void)preview;
}

void App::draw_commands_lib(float W, float H) {
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(28), S(18)));
  ImGui::BeginChild("##cmds", ImVec2(W, H), ImGuiChildFlags_AlwaysUseWindowPadding);
  ui::vscroll_only();
  float ts = text_size();
  static std::string sel, loaded;
  static FrontDoc doc;
  static std::string name;
  static int scope = 0, kind = 0;
  static std::string filter;
  static std::shared_ptr<void> preview, body_view;
  static bool editing = false;

  static std::vector<Entry> files;
  auto scan_cmds = [&](const std::string& dir, const std::string& sc) {
    for (auto& f : util::list_dir(dir))
      if (util::ends_with(f, ".md")) {
        auto d = parse_front(util::read_file(dir + "/" + f).value_or(""));
        files.push_back({f.substr(0, f.size() - 3), dir + "/" + f, sc, d.get("description"), false, "command", util::mtime(dir + "/" + f)});
      }
  };
  auto scan_skills = [&](const std::string& dir, const std::string& sc) {
    for (auto& f : util::list_dir(dir)) {
      std::string p = dir + "/" + f + "/SKILL.md";
      if (!util::exists(p)) continue;
      auto d = parse_front(util::read_file(p).value_or(""));
      files.push_back({d.get("name").empty() ? f : d.get("name"), p, sc, d.get("description"), false, "skill", util::mtime(p)});
    }
  };
  if (rescan_due(*this)) {
    files.clear();
    auto roots = lib_roots(*this);
    roots.push_back({util::home(), "Yours, all projects"});
    for (auto& [d, label] : roots) {
      scan_skills(d + "/.claude/skills", label);
      scan_cmds(d + "/.claude/commands", label);
    }
  }

  float left = std::clamp(ImGui::GetContentRegionAvail().x * 0.4f, S(240), S(380));
  ImGui::BeginChild("##clist", ImVec2(left, 0), ImGuiChildFlags_None);
  ui::vscroll_only();
  if (ui::button(IC_PLUS "  New slash command", ImVec2(-1, 0), true)) {
    sel = loaded = "new", editing = true;
    doc = FrontDoc{};
    doc.set("name", "");
    doc.set("description", "");
    doc.set("argument-hint", "");
    doc.set("allowed-tools", "");
    doc.set("model", "");
    doc.body = "Do the following for $ARGUMENTS:\n\n1. …\n2. …\n";
    name.clear();
  }
  ImGui::Dummy(ImVec2(0, S(4)));
  ui::search_box("f", "Find a command", &filter, -1);
  ImGui::Dummy(ImVec2(0, S(4)));
  std::string group;
  for (auto& e : files) {
    if (!util::icontains(e.name, filter) && !util::icontains(e.desc, filter)) continue;
    if (e.scope != group) group_head(group = e.scope);
    ImGui::PushID(e.path.c_str());
    std::string sub = e.model + (e.desc.empty() ? "" : "  ·  " + e.desc);
    bool skill = e.model == "skill";
    if (ui::row("e", ("/" + e.name).c_str(), {.icon = skill ? IC_MAGIC : IC_TERMINAL, .col = ui::tint_for(e.name), .sel = sel == e.path, .sub = sub.c_str(),
                                              .right = is_new_file(e) ? "new" : nullptr, .right_col = ok, .w = ImGui::GetContentRegionAvail().x - S(6)})) {
      sel = loaded = e.path, editing = false;
      doc = parse_front(util::read_file(e.path).value_or(""));
      name = e.name;
      if (doc.get("name").empty()) doc.set("name", e.name);
    }
    ImGui::PopID();
  }
  if (Session* s = cur(); s && s->init.contains("commands")) {
    ui::heading("Everything in this session", ui::tint(9), IC_COMMENTS);
    for (auto& c : s->init["commands"]) {
      std::string n = jstr(c, "name");
      if (!util::icontains(n, filter) && !util::icontains(jstr(c, "description"), filter)) continue;
      ImGui::PushID(n.c_str());
      bool own = c.value("builtin", false);
      std::string src = own ? "built-in" : jstr(c, "source"), sub = src + (jstr(c, "description").empty() ? "" : (src.empty() ? "" : "  ·  ") + jstr(c, "description"));
      if (ui::row("b", ("/" + n).c_str(), {.icon = own ? IC_TERMINAL : n.find(':') != std::string::npos ? IC_PUZZLE : IC_MAGIC, .col = own ? ui::tint(9) : ui::tint_for(n),
                                           .sel = sel == "builtin:" + n, .sub = sub.empty() ? " " : sub.c_str(), .w = ImGui::GetContentRegionAvail().x - S(6)})) {
        sel = "builtin:" + n;
        loaded = "builtin";
        doc = FrontDoc{};
        doc.set("name", n);
        doc.set("description", jstr(c, "description"));
        doc.set("argument-hint", jstr(c, "argumentHint"));
        doc.set("source", c.value("builtin", false) ? "built-in" : jstr(c, "source"));
      }
      ImGui::PopID();
    }
  }
  ImGui::EndChild();
  ImGui::SameLine(0, S(20));

  ImGui::BeginChild("##cedit", ImVec2(0, 0), ImGuiChildFlags_None);
  ui::vscroll_only();
  if (sel.empty()) {
    ui::empty(IC_TERMINAL, "Prompts you run with a /",
              "A command is a saved prompt. It can take arguments ($ARGUMENTS, $1, $2), read files (@path) and use the output of a program (!`command`). "
              "New ones work right away in open chats.", ui::tint(9));
  } else if (loaded == "builtin" || !editing) {
    bool file = loaded != "builtin";
    const Entry* en = nullptr;
    for (auto& e : files)
      if (e.path == loaded) en = &e;
    md::sel_begin();
    std::string cname = file ? name : doc.get("name"), kind_s = en ? en->model + "  ·  " + en->scope : doc.get("source");
    bool cmd = file ? en && en->model == "command" : doc.get("source") == "built-in";
    ui::head(cmd ? IC_TERMINAL : IC_MAGIC, !file && cmd ? ui::tint(9) : ui::tint_for(cname), ("/" + cname).c_str(), kind_s.c_str(), 0, F.mono_bold);
    ImGui::Dummy(ImVec2(0, S(4)));
    ImGui::PushTextWrapPos(0);
    ui::text(doc.get("description").empty() ? "It has no description." : doc.get("description").c_str(), F.ui, ts * 0.95f);
    ImGui::PopTextWrapPos();
    ImGui::Dummy(ImVec2(0, S(2)));
    auto fact = [&](const char* k, const std::string& v) {
      if (v.empty()) return;
      ui::text(k, F.medium, ts * 0.82f, dim);
      ImGui::SameLine(S(120));
      ImGui::PushTextWrapPos(0);
      ui::text(v.c_str(), F.mono, ts * 0.8f, dim);
      ImGui::PopTextWrapPos();
    };
    fact("Arguments", doc.get("argument-hint"));
    fact("Model", doc.get("model"));
    fact("May use", doc.get("allowed-tools"));
    if (file) fact("File", util::tilde(loaded));
    ImGui::Dummy(ImVec2(0, S(6)));
    Session* s = cur();
    if (ui::button(s ? IC_PLAY "  Use in the chat" : IC_PLAY "  Use in a new chat", ImVec2(0, 0), true)) {
      std::string msg = "/" + (file ? name : doc.get("name")) + " ";
      if (!s) s = new_session(project);
      if (s) {
        auto& box = composers[s].text;
        box = util::trim(box).empty() || box[0] == '/' ? msg : msg + box;
        composers[s].focus = true;
        view = View::Chat;
      }
    }
    if (ImGui::IsItemHovered()) ui::tooltip(s ? ("Puts it in the message box of \"" + s->title + "\". Nothing is sent yet.").c_str() : "Opens a chat with it in the message box. Nothing is sent yet.");
    if (file) {
      ImGui::SameLine();
      if (ui::button(IC_PENCIL "  Edit")) editing = true;
      ImGui::SameLine();
      if (ui::ghost_button(IC_FOLDER_OPEN "  Open folder")) util::open_url(util::dirname(loaded));
      ImGui::Dummy(ImVec2(0, S(6)));
      ui::heading("What it tells Claude", ui::tint(1), IC_COMMENT);
      md::render(doc.body, (int)std::hash<std::string>{}(loaded + doc.body), body_view, ImGui::GetContentRegionAvail().x - S(16));
    }
    ImGui::Dummy(ImVec2(0, S(20)));
    md::sel_end();
  } else {
    bool is_new = loaded == "new";
    std::string nm = doc.get("name"), where = is_new ? "" : util::tilde(loaded);
    ui::head(is_new ? IC_PLUS : IC_PENCIL, is_new ? ui::tint(9) : ui::tint_for(name), is_new ? "New slash command" : ("/" + name).c_str(), where.c_str());
    ImGui::Dummy(ImVec2(0, S(2)));
    float FW = ImGui::GetContentRegionAvail().x;
    field("Name");
    ImGui::SetNextItemWidth(FW);
    if (ui::input_hint("##n", "fix-issue", &nm)) doc.set("name", clean_name(nm));
    if (is_new) {
      ImGui::Dummy(ImVec2(0, S(2)));
      const char* sc[] = {"All projects", "This project"};
      ui::segmented("sc", &scope, sc, 2, FW * 0.58f - S(6));
      ImGui::SameLine(0, S(12));
      const char* kd[] = {"Skill", "Command"};
      ui::segmented("kd", &kind, kd, 2, FW * 0.42f - S(6));
      if (ImGui::IsItemHovered())
        ui::tooltip("Skill: a folder Claude can also use on its own when relevant. Command: a plain prompt file.");
    }
    field("Description");
    std::string desc = doc.get("description");
    ImGui::SetNextItemWidth(-1);
    if (ui::input_hint("##d", "What it does (shown in the / menu)", &desc)) doc.set("description", desc);
    float half = (ImGui::GetContentRegionAvail().x - S(12)) / 2;
    ImGui::BeginGroup();
    field("Argument hint");
    std::string ah = doc.get("argument-hint");
    ImGui::SetNextItemWidth(half);
    if (ui::input_hint("##ah", "[issue-number]", &ah)) doc.set("argument-hint", ah);
    ImGui::EndGroup();
    ImGui::SameLine(0, S(12));
    ImGui::BeginGroup();
    field("Allowed tools", "Optional.");
    std::string at = doc.get("allowed-tools");
    ImGui::SetNextItemWidth(half);
    if (ui::input_hint("##at", "Bash(git:*), Read", &at)) doc.set("allowed-tools", at);
    ImGui::EndGroup();
    field("Prompt", "$ARGUMENTS: everything after the command\n$1 $2: single arguments\n@file: includes a file\n!`cmd`: includes command output");
    ImGui::PushFont(F.mono, ts * 0.85f);
    ImGui::InputTextMultiline("##b", &doc.body, ImVec2(-1, std::max(S(200), ImGui::GetContentRegionAvail().y * 0.5f)),
                              ImGuiInputTextFlags_WordWrap);
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, S(6)));
    bool valid = !doc.get("name").empty();
    if (ui::button(IC_CHECK "  Save", ImVec2(S(140), 0), true, valid)) {
      std::string base = scope == 1 ? project + "/.claude" : util::home() + "/.claude";
      std::string path = !is_new ? loaded
                         : kind == 0 ? base + "/skills/" + doc.get("name") + "/SKILL.md"
                                     : base + "/commands/" + doc.get("name") + ".md";
      FrontDoc out = doc;
      if (!is_new && util::ends_with(path, ".md") && !util::ends_with(path, "SKILL.md")) {
        std::erase_if(out.fm, [](auto& kv) { return kv.first == "name"; });
      }
      if (util::write_file(path, write_front(out))) {
        toast("Saved /" + doc.get("name"), ok);
        sel = loaded = path, editing = false;
        g_scanned = 0;
        name = doc.get("name");
        reload_all(*this);
      } else {
        toast("Couldn't save " + path, bad);
      }
    }
    if (Session* s = cur(); s && s->alive && !is_new) {
      ImGui::SameLine();
      if (ui::ghost_button(IC_PLAY "  Try it")) {
        composers[s].text = "/" + name + " ";
        composers[s].focus = true;
        view = View::Chat;
      }
    }
    if (!is_new) {
      ImGui::SameLine();
      if (ui::ghost_button("Cancel")) {
        editing = false;
        doc = parse_front(util::read_file(loaded).value_or(""));
        if (doc.get("name").empty()) doc.set("name", name);
      }
      ImGui::SameLine();
      if (ui::ghost_button(IC_TRASH "  Delete")) ImGui::OpenPopup("del");
      if (ImGui::BeginPopup("del")) {
        ui::text(("Delete " + util::tilde(loaded) + "?").c_str(), F.ui, ts * 0.9f);
        if (ui::button("Delete", ImVec2(0, 0), true)) {
          unlink(loaded.c_str());
          if (util::ends_with(loaded, "/SKILL.md")) rmdir(util::dirname(loaded).c_str());
          sel.clear();
          g_scanned = 0;
          reload_all(*this);
          ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
      }
    }
    ImGui::Dummy(ImVec2(0, S(10)));
    ui::heading("Preview", ui::tint(5), IC_EYE);
    std::string pv = write_front(doc);
    md::code_block(pv, "md", ImGui::GetContentRegionAvail().x, preview, (int)std::hash<std::string>{}(pv));
  }
  ImGui::EndChild();
  ImGui::EndChild();
  ImGui::PopStyleVar();
}
