#include <algorithm>

#include "app.h"
#include "imgui_internal.h"
#include "imgui_stdlib.h"
#include "util.h"

using namespace theme;
std::vector<std::string> wrap_lines(std::string s, ImFont* f, float size, float w, int lines);

namespace {
std::string str(const json& j, const char* k) {
  auto it = j.find(k);
  return it != j.end() && it->is_string() ? it->get<std::string>() : "";
}

struct Suggest {
  const char *name, *title, *why, *icon;
  std::vector<std::string> cmd;
  const char* note;
};
const std::vector<Suggest>& suggestions() {
  static const std::vector<Suggest> v = {
      {"context7", "Context7", "Current library and API docs on demand: fewer made-up functions", IC_BOOK, {"npx", "-y", "@upstash/context7-mcp"}, ""},
      {"playwright", "Playwright", "Drives a real browser to test web pages and HTML artifacts", IC_GLOBE, {"npx", "-y", "@playwright/mcp@latest"}, ""},
      {"sequential-thinking", "Sequential Thinking", "A step-by-step scratchpad for hard problems", IC_BRAIN,
       {"npx", "-y", "@modelcontextprotocol/server-sequential-thinking"}, ""},
      {"memory", "Memory", "A small store of facts that carries over between chats", IC_BOOKMARK, {"npx", "-y", "@modelcontextprotocol/server-memory"}, ""},
      {"sculta", "Sculta", "Tiny 3D modeling engine: meshes, booleans and previews without Blender", IC_CUBE,
       {"npx", "-y", "-p", "sculta-3d", "sculta-mcp"}, ""},
      {"blender", "Blender", "Controls a running Blender, for real renders and materials", IC_FILM, {"uvx", "blender-mcp"},
       "Needs uv, and Blender with the blender-mcp addon"},
  };
  return v;
}

const std::map<std::string, std::string>& recommended() {
  static const std::map<std::string, std::string> m = {
      {"clangd-lsp", "C/C++ errors and go-to-definition for Claude"},
      {"jdtls-lsp", "Java errors and go-to-definition for Claude"},
      {"pyright-lsp", "Python type checking"},
      {"commit-commands", "/commit and /commit-push-pr shortcuts"},
      {"code-review", "Reviews a pull request or diff with several agents"},
      {"pr-review-toolkit", "Specialised reviewers (tests, errors, types)"},
      {"github", "Issues, pull requests and Actions from the chat"},
      {"context7", "Up-to-date library docs (fewer made-up functions)"},
      {"claude-md-management", "Keeps CLAUDE.md files tidy and current"},
      {"hookify", "Turns “never do X again” into a rule that's enforced"},
      {"security-guidance", "Warns about risky code as it's written"},
      {"playwright", "Drives a browser to test web pages"},
      {"feature-dev", "Guided explore, plan, build workflow"},
      {"code-simplifier", "Cleans up code after a feature"},
      {"remember", "Carries memory across sessions"},
      {"session-report", "Reports on what sessions did"},
      {"duckdb-skills", "Query your past session logs with SQL"},
      {"skill-creator", "Make your own skills"},
      {"learning-output-style", "Teaching mode: explains as it works"},
      {"frontend-design", "Better-looking HTML artifacts"},
  };
  return m;
}

int g_scope = 0;

void scope_row(App& a) {
  float ts = text_size();
  const char* sc[] = {"All projects", "This project only"};
  ImGui::AlignTextToFramePadding();
  ui::text("Install for", F.medium, ts * 0.88f, dim);
  ImGui::SameLine(0, S(10));
  ui::segmented("scope", &g_scope, sc, 2, S(270));
  if (!g_scope) return;
  ImGui::SameLine(0, S(12));
  ui::dot(a.project_color(a.project));
  ImGui::SameLine(0, S(7));
  ui::text(a.project_label(a.project).c_str(), F.ui, ts * 0.86f, dim);
  if (ImGui::IsItemHovered()) ui::tooltip(util::tilde(a.project).c_str());
}

// written for every account at once
void set_server(App& a, bool local, const std::string& name, const ojson& cfg) {
  auto edit = [&](const std::string& path, bool project_scope) {
    auto j = util::read_ojson(path).value_or(ojson::object());  // Claude Code writes this file too
    if (!j.is_object()) j = ojson::object();
    if (project_scope && cfg.is_null() && !(j.contains("projects") && j["projects"].contains(a.project))) return;
    ojson& at = project_scope ? j["projects"][a.project] : j;
    if (!at.contains("mcpServers") || !at["mcpServers"].is_object()) at["mcpServers"] = ojson::object();
    if (cfg.is_null()) at["mcpServers"].erase(name);
    else at["mcpServers"][name] = cfg;
    util::write_json(path, j);
  };
  std::string main = util::home() + "/.claude.json";
  if (!local) edit(main, false), a.acc.ensure_setup();
  else {
    edit(main, true);
    for (auto& x : a.acc.list)
      if (!x.dir.empty()) edit(x.global_json(), true);
  }
}

struct Srv {
  std::string name, status, error, cmd;
  int tools = -1;
  bool local = false, configured = false;
};
}  // namespace

static void servers_page(App& a, float W) {
  float ts = text_size();
  Session* s = a.cur();
  bool live = s && s->alive;
  static json status;
  static double fetched = 0, read_at = 0;
  static std::string for_id;
  static json cfg;
  if (util::now() - read_at > 3) read_at = util::now(), cfg = util::read_json(util::home() + "/.claude.json").value_or(json::object());
  if (live && (for_id != s->id || util::now() - fetched > 10)) {
    if (for_id != s->id) status = json();
    for_id = s->id, fetched = util::now();
    s->request("mcp_status", json::object(), [](const json& r, const std::string& err) { status = err.empty() ? r : json{{"error", err}}; });
  }
  std::vector<Srv> v;
  auto add_cfg = [&](const json& j, bool local) {
    if (!j.is_object()) return;
    for (auto& [n, c] : j.items()) {
      Srv x{n, "", "", c.is_object() ? (c.contains("url") ? str(c, "url") : str(c, "command")) : "", -1, local, true};
      if (c.is_object() && c.contains("args") && c["args"].is_array())
        for (auto& g : c["args"])
          if (g.is_string()) x.cmd += " " + g.get<std::string>();
      v.push_back(x);
    }
  };
  if (cfg.contains("mcpServers")) add_cfg(cfg["mcpServers"], false);
  if (cfg.contains("projects") && cfg["projects"].is_object() && cfg["projects"].contains(a.project) && cfg["projects"][a.project].is_object() &&
      cfg["projects"][a.project].contains("mcpServers"))
    add_cfg(cfg["projects"][a.project]["mcpServers"], true);
  if (live && status.is_object())
    for (auto k : {"servers", "mcpServers"})
      if (status.contains(k) && status[k].is_array())
        for (auto& m : status[k]) {
          if (!m.is_object()) continue;
          Srv* x = nullptr;
          for (auto& o : v)
            if (o.name == str(m, "name")) x = &o;
          if (!x) v.push_back({str(m, "name")}), x = &v.back();
          x->status = str(m, "status"), x->error = str(m, "error");
          if (m.contains("tools") && m["tools"].is_array()) x->tools = (int)m["tools"].size();
        }

  ui::heading("Your servers", 0, IC_PLUG);
  if (v.empty()) ui::text("None yet. Add one below.", F.ui, ts * 0.9f, faint);
  for (auto& x : v) {
    ImGui::PushID(x.name.c_str());
    bool on = x.status != "disabled";
    ImU32 c = x.status == "connected" ? ok : x.status == "pending" || x.status.empty() ? (x.status.empty() ? ui::tint(0) : warn) : x.status == "disabled" ? faint : bad;
    std::string st = x.status == "connected"  ? "Connected"
                     : x.status == "pending"  ? "Connecting…"
                     : x.status == "disabled" ? "Off in this chat"
                     : x.status == "needs-auth" ? "Needs you to sign in"
                     : x.status.empty()       ? (live ? "Not in this chat yet" : "Starts with the next chat")
                                              : "Failed to start";
    if (x.tools >= 0) st += "  ·  " + std::to_string(x.tools) + " tools";
    if (x.configured) st += x.local ? "  ·  only in " + a.project_label(a.project) : "  ·  every project";
    else st += "  ·  from a plugin or your account";
    if (!x.error.empty()) st += "  ·  " + util::first_line(x.error, 80);
    float fh = ImGui::GetFrameHeight(), keep = (live && !x.status.empty() ? fh + ts * 2.6f + S(16) : 0) + (x.configured ? fh + S(8) : 0);
    ImVec2 p = ImGui::GetCursorScreenPos();
    float h = ts * 3.3f;
    ui::row("srv", x.name.c_str(), {.icon = IC_PLUG, .col = c, .card = true, .sub = st.c_str(), .w = W, .h = h, .keep = keep});
    if (ImGui::IsItemHovered() && !(x.cmd + x.error).empty()) ui::tooltip((x.cmd + (x.error.empty() ? "" : "\n\n" + x.error)).c_str());
    ImVec2 after = ImGui::GetCursorScreenPos();
    float bx = p.x + W - S(10), by = p.y + (h - fh) * 0.5f;
    if (x.configured) {
      bx -= fh;
      ImGui::SetCursorScreenPos(ImVec2(bx, by));
      if (ui::icon_button("rm", IC_TRASH_O, "Remove it for good")) {
        set_server(a, x.local, x.name, ojson());
        read_at = 0;
        a.toast("Removed " + x.name + ". Running chats keep it until they restart.", ok);
      }
      bx -= S(8);
    }
    if (live && !x.status.empty()) {
      bx -= ts * 2.4f;
      ImGui::SetCursorScreenPos(ImVec2(bx, by));
      std::string name = x.name;
      if (ui::toggle("tg", &on)) s->request("mcp_toggle", {{"serverName", name}, {"enabled", on}}, nullptr), fetched = util::now() - 9;
      if (ImGui::IsItemHovered()) ui::tooltip(on ? "Turn off in this chat" : "Turn on in this chat");
      bx -= fh + S(8);
      ImGui::SetCursorScreenPos(ImVec2(bx, by));
      if (ui::icon_button("rc", IC_REFRESH, "Connect again")) {
        App* ap = &a;
        s->request("mcp_reconnect", {{"serverName", name}}, [ap, name](const json&, const std::string& err) {
          ap->toast(err.empty() ? "Reconnected " + name : "Couldn't reconnect: " + err, err.empty() ? ok : bad);
        });
        fetched = util::now() - 9;
      }
    }
    ImGui::SetCursorScreenPos(after);
    ImGui::Dummy(ImVec2(0, 0));
    ImGui::PopID();
  }

  ui::heading("Add a server", 0, IC_PLUS);
  scope_row(a);
  ImGui::Dummy(ImVec2(0, S(2)));
  int cols = std::max(1, (int)((W + S(10)) / S(330)));
  float cw = (W - S(10) * (cols - 1)) / cols, ch = ts * 5.2f;
  int k = 0;
  for (auto& m : suggestions()) {
    bool have = false;
    for (auto& x : v) have |= x.name == m.name;
    if (k++ % cols) ImGui::SameLine(0, S(10));
    ImGui::PushID(m.name);
    ImVec2 p = ImGui::GetCursorScreenPos(), q(p.x + cw, p.y + ch);
    ImU32 c = ui::tint(k - 1);
    auto* dl = ImGui::GetWindowDrawList();
    ImGui::BeginGroup();
    ImGui::Dummy(ImVec2(cw, ch));
    dl->AddRectFilled(p, q, panel, S(10));
    dl->AddRect(p, q, border, S(10), 0, S(1));
    float tz = ts * 1.9f, fh = ImGui::GetFrameHeight();
    ui::tile_at(dl, ImVec2(p.x + S(12), p.y + S(11)), tz, m.icon, c);
    float bw = have ? S(74) : S(70);
    ui::dtext(dl, ImVec2(p.x + S(22) + tz, p.y + S(11) + tz * 0.5f), m.title, F.semi, ts * 0.95f, text, cw - tz - bw - S(46));
    float y = p.y + S(11) + tz + S(7);
    for (auto& l : wrap_lines(m.why, F.ui, ts * 0.8f, cw - S(26), 2)) dl->AddText(F.ui, ts * 0.8f, ImVec2(p.x + S(13), y), dim, l.c_str()), y += ts * 1.05f;
    ImGui::SetCursorScreenPos(ImVec2(q.x - bw - S(10), p.y + S(11) + (tz - fh) * 0.5f));
    bool can = !*m.note || !util::find_exe(m.cmd[0]).empty();
    if (have) {
      ui::dtext(dl, ImVec2(q.x - bw - S(4), p.y + S(11) + tz * 0.5f), IC_CHECK "  Added", F.medium, ts * 0.84f, ok);
      ImGui::Dummy(ImVec2(1, fh));
    } else {
      if (ui::button("Add", ImVec2(bw, 0), false, can)) {
        ojson c2 = {{"type", "stdio"}, {"command", m.cmd[0]}, {"args", std::vector<std::string>(m.cmd.begin() + 1, m.cmd.end())}};
        set_server(a, g_scope == 1, m.name, c2);
        read_at = 0;
        a.toast(std::string("Added ") + m.title + ". New chats get it.", ok);
      }
      if (*m.note && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ui::tooltip(m.note);
    }
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy(ImVec2(cw, ch));
    ImGui::EndGroup();
    ImGui::PopID();
  }

  static bool own = false;
  static std::string name, target, args, env;
  static int transport = 0;
  ImGui::Dummy(ImVec2(0, S(2)));
  if (ui::row("own", "Add another server yourself", {.icon = own ? IC_CHEV_DOWN : IC_CHEV_RIGHT, .col = dim, .tile = false, .card = true, .w = W, .tip = "With a command or a web address"})) own = !own;
  if (own) {
    ui::card_begin("ownf", ImVec2(W, 0), panel);
    float iw = ImGui::GetContentRegionAvail().x, lw = S(130);
    auto field = [&](const char* label, const char* tip) {
      ImGui::AlignTextToFramePadding();
      ui::text(label, F.medium, ts * 0.88f, dim);
      ui::info(tip);
      ImGui::SameLine(lw);
      ImGui::SetNextItemWidth(iw - lw + ImGui::GetStyle().WindowPadding.x);
    };
    const char* tl[] = {"A program on this PC", "A web address", "Web address (old SSE)"};
    ImGui::AlignTextToFramePadding();
    ui::text("It's", F.medium, ts * 0.88f, dim);
    ImGui::SameLine(lw);
    ui::segmented("tr", &transport, tl, 3, S(480));
    field("Name", nullptr);
    ui::input_hint("##name", "For example: my-server", &name);
    field(transport ? "Address" : "Command", nullptr);
    ui::input_hint("##target", transport ? "https://…" : "For example: npx", &target);
    if (!transport) {
      field("Arguments", "Separated by spaces.");
      ui::input_hint("##args", "For example: -y some-mcp-server", &args);
    }
    field(transport ? "Headers" : "Variables", transport ? "One \"Name: value\" on each line." : "Environment variables, one KEY=value on each line.");
    ImGui::InputTextMultiline("##env", &env, ImVec2(iw - lw + ImGui::GetStyle().WindowPadding.x, S(60)));
    ImGui::SetCursorPosX(lw);
    if (ui::button(IC_PLUS "  Add server", ImVec2(S(150), 0), true, !util::trim(name).empty() && !util::trim(target).empty())) {
      ojson c = ojson::object(), kv = ojson::object();
      for (auto& l : util::split(env, '\n'))
        if (auto at = l.find(transport ? ':' : '='); at != std::string::npos) kv[util::trim(l.substr(0, at))] = util::trim(l.substr(at + 1));
      if (!transport) {
        c["type"] = "stdio", c["command"] = util::trim(target);
        ojson ar = ojson::array();
        for (auto& x : util::split(util::trim(args), ' '))
          if (!x.empty()) ar.push_back(x);
        c["args"] = ar;
        if (!kv.empty()) c["env"] = kv;
      } else {
        c["type"] = transport == 1 ? "http" : "sse", c["url"] = util::trim(target);
        if (!kv.empty()) c["headers"] = kv;
      }
      set_server(a, g_scope == 1, util::trim(name), c);
      read_at = 0;
      a.toast("Added " + util::trim(name) + ". New chats get it.", ok);
      name.clear(), target.clear(), args.clear(), env.clear(), own = false;
    }
    ui::card_end();
  }
  ImGui::Dummy(ImVec2(0, S(20)));
}

static void plugins_page(App& a, float W) {
  float ts = text_size();
  static std::vector<json> cat;
  static json installed, enabled;
  static double loaded = 0;
  if (util::now() - loaded > 30) {
    loaded = util::now();
    cat.clear();
    std::string mdir = util::home() + "/.claude/plugins/marketplaces";
    for (auto& m : util::list_dir(mdir)) {
      auto j = util::read_json(mdir + "/" + m + "/.claude-plugin/marketplace.json");
      if (!j || !j->contains("plugins")) continue;
      for (auto& p : (*j)["plugins"]) {
        json e = p;
        e["_market"] = j->value("name", m);
        cat.push_back(e);
      }
    }
    installed = util::read_json(util::home() + "/.claude/plugins/installed_plugins.json").value_or(json::object());
    enabled = util::read_json(util::home() + "/.claude/settings.json").value_or(json::object()).value("enabledPlugins", json::object());
  }
  auto is_installed = [&](const json& p) {
    std::string key = str(p, "name") + "@" + str(p, "_market");
    if (installed.contains("plugins") && installed["plugins"].contains(key)) return true;
    return enabled.contains(key) && enabled[key].is_boolean() && enabled[key].get<bool>();
  };
  static std::string filter, kind = "+rec";
  ui::search_box("pf", "Find a plugin", &filter, std::min(S(300), W * 0.35f));
  ImGui::SameLine(0, S(16));
  scope_row(a);
  std::map<std::string, int> cats;
  for (auto& p : cat)
    if (std::string c = str(p, "category"); !c.empty()) cats[c]++;
  struct C {
    std::string key, label;
    ImU32 col;
  };
  std::vector<C> chips = {{"+rec", "Picked for you", ui::tint(6)}, {"+in", "Installed", ok}, {"", "All", 0}};
  for (auto& [c, n] : cats)
    if (n >= 3) {
      std::string l = c;
      l[0] = (char)toupper((unsigned char)l[0]);
      chips.push_back({c, l, 0});
    }
  for (size_t i = 0; i < chips.size(); i++) {
    if (i) ui::chip_line(chips[i].label.c_str());
    if (ui::chip(("k" + chips[i].key).c_str(), chips[i].label.c_str(), filter.empty() && kind == chips[i].key, chips[i].col)) kind = chips[i].key, filter.clear();
  }
  ImGui::Dummy(ImVec2(0, S(2)));
  ImGui::BeginChild("##pls");
  ui::vscroll_only();
  float iw = ImGui::GetContentRegionAvail().x;
  int cols = std::max(1, (int)((iw + S(10)) / S(330)));
  float cw = (iw - S(10) * (cols - 1)) / cols, ch = ts * 5.2f;
  int k = 0;
  std::string scope_arg = g_scope ? "local" : "user", scope_cwd = g_scope ? a.project : util::home();
  App* ap = &a;
  for (auto& p : cat) {
    std::string name = str(p, "name"), desc = str(p, "description"), market = str(p, "_market");
    auto rec = recommended().find(name);
    bool inst = is_installed(p);
    if (!filter.empty()) {
      if (!util::icontains(name, filter) && !util::icontains(desc, filter)) continue;
    } else if (kind == "+rec" ? rec == recommended().end() : kind == "+in" ? !inst : !kind.empty() && str(p, "category") != kind) continue;
    if (k++ % cols) ImGui::SameLine(0, S(10));
    ImGui::PushID((name + market).c_str());
    ImVec2 c0 = ImGui::GetCursorScreenPos(), q(c0.x + cw, c0.y + ch);
    ImGui::BeginGroup();
    ImGui::Dummy(ImVec2(cw, ch));
    if (ImGui::IsItemVisible()) {
      bool hov = ImGui::IsItemHovered();
      auto* dl = ImGui::GetWindowDrawList();
      ImU32 c = ui::tint_for(name);
      std::string why = rec != recommended().end() ? rec->second : desc;
      dl->AddRectFilled(c0, q, inst ? mix(panel, ok, 0.05f) : panel, S(10));
      dl->AddRect(c0, q, inst ? alpha(ok, 0.45f) : border, S(10), 0, S(1));
      float tz = ts * 1.9f, fh = ImGui::GetFrameHeight();
      std::string letter(1, (char)toupper((unsigned char)(name.empty() ? '?' : name[0])));
      ui::tile_at(dl, ImVec2(c0.x + S(12), c0.y + S(11)), tz, letter.c_str(), c);
      std::string nice = util::replace_all(name, "-", " ");
      if (!nice.empty()) nice[0] = (char)toupper((unsigned char)nice[0]);
      float bw = inst ? S(84) : S(74);
      ui::dtext(dl, ImVec2(c0.x + S(22) + tz, c0.y + S(11) + tz * 0.5f), nice.c_str(), F.semi, ts * 0.93f, text, cw - tz - bw - S(46));
      float y = c0.y + S(11) + tz + S(7);
      for (auto& l : wrap_lines(why, F.ui, ts * 0.8f, cw - S(26), 2)) dl->AddText(F.ui, ts * 0.8f, ImVec2(c0.x + S(13), y), dim, l.c_str()), y += ts * 1.05f;
      if (hov) ui::tooltip((name + "\n\n" + util::ellipsize(desc, 400)).c_str());
      ImGui::SetCursorScreenPos(ImVec2(q.x - bw - S(10), c0.y + S(11) + (tz - fh) * 0.5f));
      if (inst) {
        if (ui::ghost_button("Remove", ImVec2(bw, 0)))
          a.run_job("plugin", {a.claude, "plugin", "uninstall", name + "@" + market}, a.acc.active, util::home(), [ap, name](bool k2, const std::string& out) {
            ap->toast(k2 ? "Removed " + name : "Couldn't remove it: " + util::ellipsize(out, 120), k2 ? ok : bad);
            loaded = 0;
          });
      } else if (ui::button("Install", ImVec2(bw, 0))) {
        a.toast("Installing " + name + "…");
        a.run_job("plugin", {a.claude, "plugin", "install", "-s", scope_arg, name + "@" + market}, a.acc.active, scope_cwd,
                  [ap, name](bool k2, const std::string& out) {
                    ap->toast(k2 ? "Installed " + name + ". New chats get it; running ones load it now." : "Couldn't install it: " + util::ellipsize(out, 120), k2 ? ok : bad);
                    loaded = 0;
                    for (auto& s2 : ap->sessions)
                      if (s2->alive) s2->request("reload_plugins");
                  });
      }
      ImGui::SetCursorScreenPos(c0);
      ImGui::Dummy(ImVec2(cw, ch));
    }
    ImGui::EndGroup();
    ImGui::PopID();
  }
  if (!k) {
    if (cat.empty()) ui::empty(IC_PUZZLE, "No plugin catalogue yet", "Claude Code downloads it the first time you use /plugin in a terminal.");
    else ui::empty(IC_PUZZLE, kind == "+in" && filter.empty() ? "No plugins installed" : "No plugin matches", "Try All, or another word.");
  }
  ImGui::Dummy(ImVec2(0, S(20)));
  ImGui::EndChild();
}

void App::draw_plugins(float w, float h) {
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(22), S(16)));
  ImGui::BeginChild("##plug", ImVec2(w, h), ImGuiChildFlags_AlwaysUseWindowPadding);
  ui::vscroll_only();
  static int tab = 0;
  bool market = feat("ft_market");
  if (!market) tab = 0;
  float W = ImGui::GetContentRegionAvail().x - S(8);
  if (market) {
    const char* tabs[] = {"MCP servers", "Plugins"};
    ui::segmented("plt", &tab, tabs, 2, S(260));
    ui::info(tab == 0 ? "MCP servers are extra tools Claude can use, like your CAD program." : "Plugins are add-ons with commands, skills and checkers for Claude.");
  }
  ImGui::Dummy(ImVec2(0, S(2)));
  if (tab == 0) {
    ImGui::BeginChild("##mcp");
    ui::vscroll_only();
    servers_page(*this, std::min(W - S(4), S(1100)));
    ImGui::EndChild();
  } else plugins_page(*this, W);
  ImGui::EndChild();
  ImGui::PopStyleVar();
}
