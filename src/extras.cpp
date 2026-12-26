#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <map>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <regex>
#include <thread>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include "app.h"
#include "imgui_stdlib.h"
#include "md4c-html.h"
#include "settings_ui.h"

using namespace theme;
namespace fs = std::filesystem;
extern GLFWwindow* g_window;
void wake_ui();

namespace {
struct Todo {
  std::string id, text, status;
};

std::vector<Todo> todos_of(Session* s) {
  std::vector<Todo> out;
  for (auto& t : s->tools) {
    if (!t.parent.empty() || (t.is_error && t.name.starts_with("Task"))) continue;
    if (t.name == "TodoWrite" && t.input.contains("todos") && t.input["todos"].is_array()) {
      out.clear();
      int i = 0;
      for (auto& td : t.input["todos"])
        out.push_back({std::to_string(++i), td.value("content", std::string()), td.value("status", std::string("pending"))});
    } else if (t.name == "TaskCreate") {
      std::string id;
      std::smatch m;
      static const std::regex rx(R"(#?(\d+))");
      if (std::regex_search(t.result, m, rx)) id = m[1];
      if (id.empty()) id = std::to_string(out.size() + 1);
      out.push_back({id, t.input.value("subject", t.input.value("description", std::string())), "pending"});
    } else if (t.name == "TaskUpdate") {
      std::string id = t.input.contains("taskId") ? (t.input["taskId"].is_string() ? t.input["taskId"].get<std::string>()
                                                                                    : t.input["taskId"].dump())
                                                  : "";
      for (auto& td : out)
        if (td.id == id) {
          if (t.input.contains("status")) td.status = t.input.value("status", td.status);
          if (t.input.contains("subject")) td.text = t.input.value("subject", td.text);
        }
      std::string st = t.input.value("status", std::string());
      if (st == "deleted") std::erase_if(out, [&](auto& td) { return td.id == id; });
    }
  }
  return out;
}
}  // namespace

void App::draw_plan_tab(Session* s, float w) {
  float ts = text_size();
  auto todos = todos_of(s);
  struct Edit {
    std::vector<std::string> added, removed;
    std::string draft;
    std::vector<std::string> notes;
  };
  static std::map<std::string, Edit> edits;
  auto& E = edits[s->id];
  bool ask = false;
  int done = 0;
  for (auto& t : todos) done += t.status == "completed";
  ui::box_begin("plan", w);
  w = ImGui::GetContentRegionAvail().x;
  ui::box_title(IC_LIST, ui::tint(3), "Plan", todos.empty() ? "none yet" : (std::to_string(done) + " of " + std::to_string(todos.size()) + " done").c_str(), done == (int)todos.size() ? ok : dim,
                "Claude's task list, for work with several steps. You can add or drop steps and send the changes without stopping Claude.");
  if (todos.empty()) {
    if (ui::button(IC_TASKS "  Ask for a plan", ImVec2(w, 0), false, s->alive)) ask = true;
  } else {
    ImVec2 p = ImGui::GetCursorScreenPos();
    float frac = todos.empty() ? 0 : (float)done / todos.size();
    auto* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + S(6)), alpha(text, 0.1f), S(3));
    if (done) dl->AddRectFilled(p, ImVec2(p.x + w * frac, p.y + S(6)), ok, S(3));
    ImGui::Dummy(ImVec2(w, S(10)));
  }
  for (auto& t : todos) {
    ImGui::PushID(t.id.c_str());
    bool removed = std::find(E.removed.begin(), E.removed.end(), t.text) != E.removed.end();
    const char* ic = t.status == "completed" ? IC_CHECK_CIRCLE : t.status == "in_progress" ? IC_PLAY : IC_CIRCLE;
    ImU32 col = t.status == "completed" ? ok : t.status == "in_progress" ? accent : alpha(text, 0.18f);
    ImVec2 r0 = ImGui::GetCursorScreenPos();
    float x0 = ImGui::GetCursorPosX();
    ui::text(ic, F.ui, ts * 0.82f, col);
    ImGui::SameLine(0, 0);
    ImGui::SetCursorPosX(x0 + ts * 1.4f);
    ImGui::PushTextWrapPos(x0 + w - S(26));
    ui::text(t.text.c_str(), t.status == "in_progress" ? F.medium : F.ui, ts * 0.85f,
             removed ? faint : t.status == "completed" ? dim : text);
    ImGui::PopTextWrapPos();
    if (t.status != "completed") {
      ImVec2 back = ImGui::GetCursorScreenPos();
      ImGui::SetCursorScreenPos(ImVec2(r0.x + w - ts * 1.4f, r0.y + ts * 0.43f - ts * 0.7f));
      if (ui::icon_button("rm", removed ? IC_UNDO : IC_TIMES, removed ? "Keep this step" : "Drop this step", false, ts * 0.7f)) {
        if (removed) std::erase(E.removed, t.text);
        else E.removed.push_back(t.text);
      }
      ImGui::SetCursorScreenPos(ImVec2(back.x, back.y - ImGui::GetStyle().ItemSpacing.y));
      ImGui::Dummy(ImVec2(0, 0));
    }
    ImGui::PopID();
  }
  for (size_t i = 0; i < E.added.size(); i++) {
    ImGui::PushID((int)i + 5000);
    ui::text(IC_PLUS, F.ui, ts * 0.85f, accent);
    ImGui::SameLine();
    ui::text(E.added[i].c_str(), F.ui, ts * 0.85f, accent);
    ImGui::SameLine(w - S(20));
    if (ui::icon_button("rm", IC_TIMES, "Remove", false, ts * 0.75f)) {
      E.added.erase(E.added.begin() + (long)i);
      ImGui::PopID();
      break;
    }
    ImGui::PopID();
  }
  ImGui::SetNextItemWidth(w);
  if (ui::input_hint("##add", "Add a step and press Enter", &E.draft, ImGuiInputTextFlags_EnterReturnsTrue) &&
      !util::trim(E.draft).empty()) {
    E.added.push_back(util::trim(E.draft));
    E.draft.clear();
    ImGui::SetKeyboardFocusHere(-1);
  }
  bool dirty = !E.added.empty() || !E.removed.empty();
  if (ui::button(IC_SEND "  Send plan changes", ImVec2(w, 0), true, dirty && s->alive)) {
    std::string msg = "Update to the plan (keep working, just adjust your task list):";
    for (auto& a : E.added) msg += "\n- Add: " + a;
    for (auto& r : E.removed) msg += "\n- Drop: " + r;
    s->send(msg, s->busy ? "next" : "");
    E = Edit{};
  }
  if (!todos.empty() && ui::button(IC_REFRESH "  Ask for a new plan", ImVec2(w, 0), false, s->alive)) ask = true;
  ui::box_end();
  if (ask) {
    s->send("Before continuing, lay out the remaining work as a task list (use your todo/task tool) so I can track it.",
            s->busy ? "next" : "");
  }
}

void App::notify(const std::string& title, const std::string& body, Session* s) {
  notifications.push_back({util::now(), title, body, s ? s->id : ""});
  if (notifications.size() > 100) notifications.erase(notifications.begin());
  if (!store.cfg.value("notify", true)) return;
  if (!focused && g_window) glfwRequestWindowAttention(g_window);
  if (!focused) plat::notify(title, body);
  if (!focused || !remote::active()) remote::notify(title, body);
}

void App::write_limits() {
  static double last = 0;
  static json old;
  if (util::now() - last < 5) return;
  last = util::now();
  json accounts = json::object(), chats = json::object();
  auto win = [](double pct, double reset) {
    json w = {{"used_percent", std::round(std::max(0.0, pct) * 10) / 10}};
    w["resets_at"] = reset > util::now() ? json(util::fmt_date(reset, "%Y-%m-%d %H:%M")) : json();
    return w;
  };
  for (auto& a : acc.list) {
    auto& u = a.usage;
    if (u.five < 0) continue;
    accounts[a.name] = {{"five_hour", win(u.five_reset > 0 && u.five_reset < util::now() ? 0 : u.five, u.five_reset)},
                        {"week", win(u.week_reset > 0 && u.week_reset < util::now() ? 0 : u.week, u.week_reset)},
                        {"checked_at", util::fmt_date(u.fetched, "%Y-%m-%d %H:%M")}};
  }
  for (auto& s : sessions)
    if (s->account >= 0 && s->account < (int)acc.list.size()) chats[s->id] = acc.list[s->account].name;
  json j = {{"accounts", accounts}, {"chats", chats}};
  if (accounts.empty() || j == old) return;
  old = j;
  util::write_later(util::home() + "/.config/ccdesk/limits.json", [j] { return j.dump(2, ' ', false, json::error_handler_t::replace) + "\n"; });
}

void App::sample_usage() {
  static double last = 0;
  if (util::now() - last < 60) return;
  last = util::now();
  for (int i = 0; i < (int)acc.list.size(); i++) {
    auto& u = acc.list[i].usage;
    if (u.five < 0) continue;
    auto& h = usage_hist[i];
    if (!h.empty() && u.five_reset > 0 && h.back().reset != u.five_reset) h.clear();
    if (h.empty() || h.back().pct != u.five || util::now() - h.back().t > 300) h.push_back({util::now(), u.five, u.five_reset});
    if (h.size() > 400) h.erase(h.begin());
    auto& al = usage_alert[i];
    int lvl = u.five >= 95 ? 3 : u.five >= 90 ? 2 : u.five >= 80 ? 1 : 0;
    if (lvl > al.level) {
      notify(acc.list[i].name + " is at " + std::to_string((int)u.five) + "% of its 5-hour limit",
             "Resets " + util::fmt_until(u.five_reset) + (multi() ? ". Switch accounts from the toolbar if you need to keep going." : "."), nullptr);
      toast(acc.list[i].name + ": " + std::to_string((int)u.five) + "% of the 5-hour limit used", lvl >= 2 ? bad : warn);
    }
    if (al.reset > 0 && u.five_reset != al.reset && al.level >= 2)
      notify(acc.list[i].name + "'s 5-hour limit has reset", "It's ready to use again.", nullptr);
    al.level = lvl;
    al.reset = u.five_reset;
  }
}

std::string App::forecast(int i) {
  auto& u = acc.list[std::clamp(i, 0, (int)acc.list.size() - 1)].usage;
  auto& h = usage_hist[i];
  if (u.five < 0) return "";
  if (u.five >= 99) return "Limit reached, resets " + util::fmt_until(u.five_reset);
  double t0 = util::now() - 3600;
  std::vector<std::pair<double, double>> pts;
  for (auto& s : h)
    if (s.t >= t0) pts.push_back({s.t, s.pct});
  if (pts.size() < 2 || pts.back().first - pts.front().first < 300) return "Not enough data for a forecast yet";
  double n = pts.size(), sx = 0, sy = 0, sxx = 0, sxy = 0;
  for (auto& [x, y] : pts) {
    double xx = (x - t0) / 3600;
    sx += xx;
    sy += y;
    sxx += xx * xx;
    sxy += xx * y;
  }
  double slope = (n * sxy - sx * sy) / std::max(1e-9, n * sxx - sx * sx);
  if (slope <= 0.5) return "At this pace you won't hit the limit before it resets";
  double hours = (100 - u.five) / slope;
  double eta = util::now() + hours * 3600;
  if (u.five_reset > 0 && eta >= u.five_reset) return "At this pace you'll finish the window with room to spare";
  return "At this pace (" + std::to_string((int)slope) + "%/h) you'll hit the limit " + util::fmt_until(eta) + ", at " +
         util::fmt_clock(eta);
}

std::string App::next_cost(Session* s, bool* cold) {
  if (!s || s->last_ctx <= 0) return "";
  bool warm = s->last_api > 0 && util::now() - s->last_api < 3600 - 60;
  if (cold) *cold = !warm;
  double ctx = s->last_ctx;
  // cached reads cost ~0.1x, cache writes ~2x
  double eq = warm ? ctx * 0.1 : ctx * 2.0;
  std::string r = util::fmt_tokens(ctx) + " context, " + (warm ? "cached" : "cache expired");
  r += " (~" + util::fmt_tokens(eq) + " input-equivalent";
  if (!warm && ctx > 60000) r += ": consider a fresh session or /compact";
  return r + ")";
}

void App::run_schedules() {
  static double last = 0;
  if (util::now() - last < 15) return;
  last = util::now();
  if (!store.cfg.contains("schedules") || !store.cfg["schedules"].is_array()) return;
  bool changed = false;
  for (auto& j : store.cfg["schedules"]) {
    if (!j.value("enabled", true)) continue;
    std::string kind = j.value("kind", std::string("once"));
    double due = 0, now = util::now();
    double last_run = j.value("last_run", 0.0);
    if (kind == "once") {
      due = j.value("at", 0.0);
      if (last_run > 0) continue;
    } else if (kind == "daily") {
      int hh = j.value("hour", 9), mm = j.value("minute", 0);
      time_t t = (time_t)now;
      struct tm lt;
      localtime_r(&t, &lt);
      lt.tm_hour = hh;
      lt.tm_min = mm;
      lt.tm_sec = 0;
      due = (double)mktime(&lt);
      if (last_run >= due) continue;
    } else if (kind == "reset") {
      int a = std::clamp(j.value("account", 0), 0, (int)acc.list.size() - 1);
      double rs = acc.list[a].usage.five_reset;
      double armed = j.value("armed_reset", 0.0);
      if (armed == 0 && rs > now) {
        j["armed_reset"] = rs;
        changed = true;
        continue;
      }
      due = armed;
      if (armed == 0 || last_run >= armed) continue;
      j["armed_reset"] = 0.0;
    }
    if (due <= 0 || now < due) continue;
    if (kind == "daily" && now - due > 6 * 3600) continue;
    j["last_run"] = now;
    changed = true;
    std::string prompt = j.value("prompt", std::string());
    std::string sid = j.value("session", std::string());
    Session* s = sid.empty() ? nullptr : find(sid);
    if (s) {
      if (!s->alive) start(s);
      s->send(prompt, s->busy ? "later" : "");
    } else {
      std::string proj = j.value("project", project);
      Session* ns = new_session(proj, prompt, j.value("account", -1), "", j.value("effort", std::string()));
      if (j.value("auto_continue", false)) store.session_meta(ns->id).auto_continue = "on";
      if (j.value("nonstop", false)) set_nonstop(ns, true);
      store.session_meta(ns->id).limit_how = j.value("limit_how", std::string());
    }
    notify("Scheduled prompt started", util::first_line(prompt, 80), s);
  }
  if (changed) save_config();
}

void App::pump_extras() {
  sample_usage(); write_limits();
  run_schedules();
  docs_first_check();
  held_send_check();
  pump_voice();
  pump_retired();
  pump_limits();
  cad_autoview_pump();
  pump_wrapup();
  pump_action();
  pump_recovery();
  pump_preview();
  pump_pr();
  pump_forecast();
  pump_spacing();
  pump_drafts();
  pump_overnight();
}

// "//home/u/notes", on Windows "//c/Users/u/notes"
std::string abs_rule(const std::string& dir) {
  std::string p = plat::norm(dir);
  if (p.size() > 1 && p[1] == ':') p = "/" + std::string(1, (char)tolower((unsigned char)p[0])) + p.substr(2);
  return "/" + p;
}

static const char* kDocs =
    "Update the docs this project's CLAUDE.md names (handoff, notes, README, logs and so on; if it names none, the ones that already "
    "cover this work), following any rules it gives for them: what we found, the numbers, what was tried and dropped, and the next "
    "steps in order. Fix anything in them that's no longer true. Tell me which files you changed, and about anything still running "
    "or untested.";

std::string App::docs_prompt(const std::string& cwd) {
  std::string own = util::trim(project_defaults(cwd).value("docs_prompt", std::string()));
  return own.empty() ? kDocs : own;
}

void App::update_docs(Session* s) {
  if (!s) return;
  if (std::none_of(s->items.begin(), s->items.end(), [](auto& i) { return i.kind == ItemKind::User; })) {
    toast("Nothing to write up yet.", warn);
    return;
  }
  if (!s->alive) start(s);
  s->send(docs_prompt(s->cwd), s->busy ? "later" : "");
}

std::string App::session_markdown(Session* s) {
  std::string md = "# " + (s->title.empty() ? "Session" : s->title) + "\n\n";
  md += "*" + util::tilde(s->cwd) + " · " + s->model_resolved + " · exported " + util::fmt_date(util::now(), "%Y-%m-%d %H:%M") + "*\n\n";
  for (auto& it : s->items) {
    if (!it.parent.empty()) continue;
    switch (it.shown()) {
      case ItemKind::User:
        md += "---\n\n### You\n\n" + it.text + "\n\n";
        for (auto& im : it.images) md += "![](" + im + ")\n\n";
        break;
      case ItemKind::Text: md += "### Claude\n\n" + it.text + "\n\n"; break;
      case ItemKind::Tool:
        if (it.tool >= 0 && it.tool < (int)s->tools.size()) {
          auto& t = s->tools[it.tool];
          std::string arg;
          for (auto k : {"command", "file_path", "pattern", "url", "description", "query"})
            if (t.input.contains(k) && t.input[k].is_string()) {
              arg = t.input[k];
              break;
            }
          md += "> **" + t.name + "**" + (arg.empty() ? "" : " `" + util::first_line(arg, 140) + "`") + "\n\n";
        }
        break;
      case ItemKind::Side: md += "> **Side question:** " + it.label + "\n>\n> " + util::replace_all(it.text, "\n", "\n> ") + "\n\n"; break;
      default: break;
    }
  }
  return md;
}

static void md_html_out(const MD_CHAR* t, MD_SIZE n, void* u) { ((std::string*)u)->append(t, n); }

void App::export_session(Session* s, bool html) {
  if (!s) return;
  std::string md = session_markdown(s);
  std::string dir = util::home() + "/Documents/ccdesk-exports";
  util::mkdirs(dir);
  std::string slug;
  for (char c : util::lower(util::ellipsize(s->title.empty() ? "session" : s->title, 50)))
    slug += isalnum((unsigned char)c) ? c : '-';
  std::string base = dir + "/" + util::fmt_date(util::now(), "%Y-%m-%d") + "-" + slug;
  if (!html) {
    util::write_file(base + ".md", md);
    toast("Exported to " + util::tilde(base + ".md"), ok);
    open_path(base + ".md");
    return;
  }
  std::string body;
  md_html(md.data(), (MD_SIZE)md.size(), md_html_out, &body, MD_DIALECT_GITHUB | MD_FLAG_LATEXMATHSPANS, 0);
  std::string page =
      "<!DOCTYPE html><html><head><meta charset='utf-8'><title>" + s->title +
      "</title><script>window.MathJax={tex:{inlineMath:[['$','$']]}};</script>"
      "<script defer src='https://cdn.jsdelivr.net/npm/mathjax@3/es5/tex-chtml.js'></script><style>"
      "body{font:16px/1.6 Inter,system-ui,sans-serif;max-width:860px;margin:40px auto;padding:0 20px;background:#151518;color:#e8e6e3}"
      "h3{color:#d97757;margin-top:28px}pre{background:#111114;padding:12px;border-radius:8px;overflow:auto}"
      "code{font-family:'DejaVu Sans Mono',monospace;font-size:14px}blockquote{border-left:3px solid #333;margin:0;padding-left:12px;color:#a3a1a8}"
      "table{border-collapse:collapse}td,th{border:1px solid #333;padding:4px 8px}a{color:#8cb4f5}img{max-width:100%}hr{border:0;border-top:1px solid #333}"
      "</style></head><body>" + body + "</body></html>";
  util::write_file(base + ".html", page);
  toast("Exported to " + util::tilde(base + ".html"), ok);
  open_path(base + ".html");
}

json App::project_defaults(const std::string& cwd) {
  json pm = store.cfg.value("project_meta", json::object());
  // the closest configured parent wins
  std::string p = cwd;
  while (!util::at_top(p)) {
    if (pm.contains(p) && pm[p].contains("defaults") && !pm[p]["defaults"].empty()) return pm[p]["defaults"];
    p = util::dirname(p);
  }
  return json::object();
}

void App::apply_project_defaults(Session* s) {
  json d = project_defaults(s->cwd);
  if (d.empty()) return;
  if (d.contains("model") && !d["model"].get<std::string>().empty()) s->model = d["model"];
  if (d.contains("effort") && !d["effort"].get<std::string>().empty()) s->effort = d["effort"];
  if (d.contains("remote")) s->rc_wanted = d["remote"];
  if (d.contains("handoff") && d["handoff"].get<bool>()) {
    s->handoff = true;
    if (s->handoff_path.empty())
      s->handoff_path = store.handoff_dir(s->cwd) + "/" + util::fmt_date(util::now(), "%Y-%m-%d") + "-" + s->id.substr(0, 8) + ".md";
  }
  if (d.contains("perm_mode") && !d["perm_mode"].get<std::string>().empty()) s->perm_mode = d["perm_mode"];
}

void App::draw_project_defaults(const std::string& proj) {
  float ts = text_size();
  json& pm = store.cfg["project_meta"];
  if (!pm.is_object()) pm = json::object();
  json& p = pm[proj];
  json& d = p["defaults"];
  if (!d.is_object()) d = json::object();
  sui::page_begin(*this, std::min(ImGui::GetContentRegionAvail().x - S(8), S(900)));
  float field = std::min(S(400), sui::width() * 0.6f), narrow = std::min(S(250), sui::width() * 0.6f), seg = std::min(S(230), sui::width() * 0.6f);
  auto combo = [&](const char* label, const char* key, const std::vector<std::pair<std::string, std::string>>& opts, const char* tip = nullptr) {
    std::string cur = d.value(key, std::string()), shown = "Use the app default";
    for (auto& [v, l] : opts)
      if (v == cur) shown = l;
    if (!sui::row(label, tip, narrow)) return;
    if (ImGui::BeginCombo("##c", shown.c_str())) {
      if (ImGui::Selectable("Use the app default", cur.empty())) d.erase(key), sui::touch();
      for (auto& [v, l] : opts)
        if (ImGui::Selectable(l.c_str(), v == cur)) d[key] = v, sui::touch();
      ImGui::EndCombo();
    }
    sui::row_end();
  };
  auto tri = [&](json& o, const char* label, const char* key, const char* tip = nullptr) {
    int v = o.contains(key) && o[key].is_boolean() ? (o[key].get<bool>() ? 1 : 2) : 0;
    static const char* l[] = {"Default", "On", "Off"};
    if (!sui::row(label, tip, seg)) return;
    if (ui::segmented("t", &v, l, 3, seg)) {
      if (v == 0) o.erase(key);
      else o[key] = v == 1;
      sui::touch();
    }
    sui::row_end();
  };
  auto line = [&](const char* label, const char* key, const char* hint, const char* tip) {
    if (!sui::row(label, tip, field)) return;
    std::string v = d.value(key, std::string());
    if (ui::input_hint("##v", hint, &v)) d[key] = v, sui::touch();
    sui::row_end();
  };

  sui::group("New chats", "New chats in this project start with these settings. Subfolders and parallel worktrees inherit them.", IC_ROCKET, ui::tint(0));
  combo("Model", "model", {{"opus", "Opus"}, {"sonnet", "Sonnet"}, {"haiku", "Haiku"}, {"fable", "Fable"}});
  combo("Effort", "effort", {{"low", "Low"}, {"medium", "Medium"}, {"high", "High"}, {"xhigh", "Extra high"}, {"max", "Max"}});
  combo("Permissions", "perm_mode",
        {{"default", "Ask before edits"}, {"acceptEdits", "Accept edits"}, {"plan", "Plan first"}, {"bypassPermissions", "Don't ask"}});

  sui::group("How Claude works here", "Default: what Settings says for the whole app.", IC_SLIDERS, ui::tint(4));
  tri(d, "Remote Control", "remote");
  tri(d, "Keep a handoff", "handoff");
  tri(d, "Auto-continue after limit", "auto_continue");
  tri(d, "Wrap up before limit", "wrap_up");
  tri(d, "Ask me questions first", "ask_first");
  tri(d, "Ask questions when planning", "ask_when_planning");
  tri(d, "Token saver", "token_saver");

  sui::group("Checks", nullptr, IC_CHECK_CIRCLE, ui::tint(2));
  tri(d, "Check after Claude edits", "auto_check");
  tri(d, "Send failures back to fix", "auto_fix");
  line("Check command", "check", "e.g. ninja -C build, cargo check, ./gradlew build",
       "Run from the Changes tab: errors are listed as Problems you can send to Claude");

  sui::group("Git", nullptr, IC_BRANCH, ui::tint(3));
  static const char* gl[] = {"Default", "Off", "Commit", "Commit + push"};
  static const char* gv[] = {"inherit", "off", "commit", "push"};
  if (sui::row("Auto-git", nullptr, std::min(S(360), sui::width() * 0.75f))) {
    std::string gm = p.value("git_mode", std::string("inherit"));
    int gi = 0;
    for (int i = 0; i < 4; i++)
      if (gm == gv[i]) gi = i;
    if (ui::segmented("gmode", &gi, gl, 4, std::min(S(360), sui::width() * 0.75f))) p["git_mode"] = gv[gi], sui::touch();
    sui::row_end();
  }
  tri(p, "Create GitHub repo", "github");

  sui::group("Parallel worktrees", nullptr, IC_MERGE, ui::tint(5));
  line("New worktree: copy", "wt_copy", "files not in git, e.g. local.properties .env",
       "Copied from the main checkout into each new parallel worktree (space-separated, relative paths).");
  line("New worktree: setup", "wt_setup", "e.g. ./gradlew assembleDebug, npm install", "Runs in each new parallel worktree; output goes to Run, Last output.");

  sui::group("Run actions", "Buttons under Run in the chat toolbar. Empty: sensible defaults for the project type.", IC_PLAY,
             ui::tint(2));
  if (sui::block("")) {
    static json no_actions;
    no_actions = json::array();
    bool have = d.contains("actions") && d["actions"].is_array();
    json& A = have ? d["actions"] : no_actions;
    int del = -1;
    float W = sui::width(), fh = ImGui::GetFrameHeight(), g = S(8), nw = std::min(S(200), W * 0.32f);
    for (int i = 0; i < (int)A.size(); i++) {
      ImGui::PushID(i + 700);
      std::string n = A[i].value("name", std::string()), c = A[i].value("cmd", std::string());
      ImGui::SetNextItemWidth(nw);
      if (ui::input_hint("##n", "name", &n)) A[i]["name"] = n, sui::touch();
      ImGui::SameLine(0, g);
      ImGui::SetNextItemWidth(W - nw - fh - g * 2);
      if (ui::input_hint("##c", "shell command", &c)) A[i]["cmd"] = c, sui::touch();
      ImGui::SameLine(0, g);
      if (ui::icon_button("x", IC_TRASH_O, "Remove", false, ts * 0.85f)) del = i;
      ImGui::PopID();
    }
    if (del >= 0) A.erase(A.begin() + del), sui::touch();
    if (ui::button(IC_PLUS "  Add action")) {
      if (!have) d["actions"] = json::array();
      d["actions"].push_back({{"name", ""}, {"cmd", ""}});
      sui::touch();
    }
    sui::block_end();
  }

  sui::group("Texts for Claude", nullptr, IC_PENCIL, ui::tint(7));
  if (sui::block("Update docs button", "The message the button sends in this project. Clear it to go back to the built-in one.")) {
    std::string dp = d.contains("docs_prompt") ? d.value("docs_prompt", std::string()) : docs_prompt(proj);
    if (ui::input_area("##docsp", "Empty: the built-in message", &dp, ImVec2(sui::width(), ts * 7))) {
      if (util::trim(dp).empty()) d.erase("docs_prompt");
      else d["docs_prompt"] = dp;
      sui::touch();
    }
    sui::block_end();
  }
  if (sui::block("Extra instructions", "Added to Claude's system prompt in this project (like CLAUDE.md, but not a file in the repo).")) {
    std::string ap = d.value("append_prompt", std::string());
    if (ui::input_area("##ap", "e.g. Answer in short sentences. Never touch the generated folder.", &ap, ImVec2(sui::width(), ts * 5))) d["append_prompt"] = ap, sui::touch();
    sui::block_end();
  }

  sui::group("Advanced", nullptr, IC_GEAR, ui::tint(6));
  if (sui::row("Fallback model", "Used automatically when the main model is overloaded (not when you hit a usage limit).", narrow)) {
    static const char* fbs[] = {"", "sonnet", "haiku", "opus"};
    static const char* fbl[] = {"None", "Sonnet", "Haiku", "Opus"};
    std::string fb = d.value("fallback_model", std::string());
    int fi = 0;
    for (int i = 0; i < 4; i++)
      if (fb == fbs[i]) fi = i;
    if (ImGui::Combo("##fb", &fi, fbl, 4)) d["fallback_model"] = fbs[fi], sui::touch();
    sui::row_end();
  }
  if (sui::row("Max turns per message", "0 = no limit. A safety cap on how many steps Claude takes for one message.", std::min(S(150), narrow))) {
    int mt = d.value("max_turns", 0);
    if (ImGui::InputInt("##mt", &mt)) d["max_turns"] = std::max(0, mt), sui::touch();
    sui::row_end();
  }
  if (sui::row("Extra folders Claude can use", "Several folders: put a ; between them", field)) {
    static std::string dirs, dirs_for;
    static bool typing = false;
    if (!typing || dirs_for != proj) {
      dirs.clear(), dirs_for = proj;
      for (auto& x : d.value("add_dirs", json::array()))
        if (x.is_string()) dirs += (dirs.empty() ? "" : "; ") + util::tilde(x.get<std::string>());
    }
    if (ui::input_hint("##ad", "~/other/folder; ~/libs", &dirs)) {
      json a = json::array();
      for (auto& x : util::split(dirs, ';'))
        if (!util::trim(x).empty()) a.push_back(util::expand(util::trim(x)));
      d["add_dirs"] = a;
      sui::touch();
    }
    typing = ImGui::IsItemActive();
    sui::row_end();
  }
  sui::page_end();
  ImGui::Dummy(ImVec2(0, S(16)));
}

namespace {
struct MemFile {
  std::string label, sub, path, tip;
  const char* icon;
  int col, group;
};
void handoff_name(const std::string& file, std::string& label, std::string& sub) {
  static const std::regex re(R"(^(\d{4})-(\d\d)-(\d\d)-(\d\d)(\d\d)-(.+)\.md$)"), chat(R"(^(wrapup-|auto-)?([0-9a-f]{8}-)?)");
  std::smatch m;
  label = file.substr(0, file.size() - 3);
  if (std::regex_match(file, m, re)) {
    static const char* mon[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    int mo = std::clamp(atoi(m[2].str().c_str()), 1, 12);
    sub = std::string(mon[mo - 1]) + " " + std::to_string(atoi(m[3].str().c_str())) + ", " + m[4].str() + ":" + m[5].str();
    std::string rest = std::regex_replace(m[6].str(), chat, "", std::regex_constants::format_first_only);
    label = rest.empty() ? m[6].str() : rest;
  }
  for (auto& c : label)
    if (c == '-' || c == '_') c = ' ';
  if (!label.empty()) label[0] = (char)toupper((unsigned char)label[0]);
}
}  // namespace

void App::draw_memory_editor(const std::string& proj) {
  float ts = text_size();
  static std::vector<MemFile> files;
  static std::string files_for, open_path_, buf, loaded_for;
  static double listed = 0;
  static bool dirty = false;
  if (files_for != proj || ImGui::GetTime() - listed > 3) {
    if (files_for != proj && !dirty) open_path_.clear();
    files_for = proj, listed = ImGui::GetTime();
    files = {
        {"Project instructions", "CLAUDE.md, in the repo", proj + "/CLAUDE.md", "", IC_BOOK, 2, 0},
        {"Private project notes", "CLAUDE.local.md", proj + "/CLAUDE.local.md", "", IC_LOCK, 5, 0},
        {"Your global instructions", "Every project, every account", util::home() + "/.claude/CLAUDE.md", "", IC_GLOBE, 0, 0},
    };
    std::string memdir = util::home() + "/.claude/projects/" + util::encode_project(proj) + "/memory";
    for (auto& n : util::list_dir(memdir))
      if (util::ends_with(n, ".md")) {
        std::string l = n == "MEMORY.md" ? "Overview" : n.substr(0, n.size() - 3);
        for (auto& c : l)
          if (c == '-' || c == '_') c = ' ';
        if (!l.empty()) l[0] = (char)toupper((unsigned char)l[0]);
        MemFile f{l, "", memdir + "/" + n, "", IC_BRAIN, 4, 1};
        if (n == "MEMORY.md") files.insert(files.begin() + 3, f);
        else files.push_back(f);
      }
    auto hs = util::list_dir(store.handoff_dir(proj));
    std::sort(hs.rbegin(), hs.rend());
    for (auto& n : hs)
      if (util::ends_with(n, ".md")) {
        MemFile f{"", "", store.handoff_dir(proj) + "/" + n, "", IC_HANDSHAKE, 1, 2};
        handoff_name(n, f.label, f.sub);
        files.push_back(f);
      }
  }
  float W = ImGui::GetContentRegionAvail().x, lw = std::clamp(W * 0.3f, S(210), S(310));
  ImGui::BeginChild("##memlist", ImVec2(lw, 0));
  ui::vscroll_only();
  static const char* gname[] = {"Instructions", "Claude's own notes", "Handoffs"};
  static const char* gicon[] = {IC_BOOK, IC_BRAIN, IC_HANDSHAKE};
  static const char* gtip[] = {"What you tell Claude. It reads these at the start of every chat.", "What Claude wrote down for itself while working in this project.",
                               "Summaries of finished chats, so that the next one can carry on."};
  static const int gcol[] = {2, 4, 1};
  int g = -1;
  float rw = ImGui::GetContentRegionAvail().x - S(6);
  for (auto& f : files) {
    if (f.group != g) {
      if (g >= 0) ImGui::Dummy(ImVec2(0, S(6)));
      g = f.group;
      ui::heading(gname[g], ui::tint(gcol[g]), gicon[g]);
      ui::info(gtip[g]);
    }
    bool ex = f.group > 0 || util::exists(f.path);
    ui::Row r{.icon = ex ? f.icon : IC_PLUS, .col = ex ? ui::tint(f.col) : faint, .sel = open_path_ == f.path, .sub = f.sub.empty() ? nullptr : f.sub.c_str(), .w = rw};
    if (ui::row(f.path.c_str(), f.label.c_str(), r) && open_path_ != f.path) {
      if (dirty) toast("Save or undo your changes first", warn);
      else open_path_ = f.path;
    }
    if (ImGui::IsItemHovered()) ui::tooltip((util::tilde(f.path) + (ex ? "" : "\nNot there yet: click to write it")).c_str());
  }
  ImGui::EndChild();
  ImGui::SameLine(0, S(14));
  ImGui::BeginChild("##memed");
  ui::vscroll_only();
  if (open_path_.empty()) {
    ui::empty(IC_BRAIN, "Pick a file on the left", "These files are what Claude remembers about you and this project. It reads them at the start of each chat.", ui::tint(4));
  } else {
    if (loaded_for != open_path_) {
      buf = util::read_file(open_path_).value_or("");
      loaded_for = open_path_;
      dirty = false;
    }
    const MemFile* cur = nullptr;
    for (auto& f : files)
      if (f.path == open_path_) cur = &f;
    float fh = ImGui::GetFrameHeight(), t = fh + S(4), g8 = S(8), aw = ImGui::GetContentRegionAvail().x, bs = S(96), bu = S(84);
    ImVec2 p = ImGui::GetCursorScreenPos();
    auto* dl = ImGui::GetWindowDrawList();
    ui::tile_at(dl, p, t, cur ? cur->icon : IC_FILE, cur ? ui::tint(cur->col) : dim);
    float tx = p.x + t + S(10), right = p.x + aw - bs - g8 - bu - g8 - fh - g8;
    ui::dtext(dl, ImVec2(tx, p.y + t * 0.29f), cur ? cur->label.c_str() : util::basename(open_path_).c_str(), F.semi, ts, text, right - tx);
    ui::dtext(dl, ImVec2(tx, p.y + t * 0.77f), dirty ? "Unsaved changes" : util::tilde(open_path_).c_str(), F.ui, ts * 0.78f, dirty ? warn : faint, right - tx);
    ImGui::SetCursorScreenPos(ImVec2(p.x + aw - bs - g8 - bu - g8 - fh, p.y + S(2)));
    if (ui::icon_button("op", IC_EXTERNAL, "Open it in your editor", false, ts * 0.9f)) open_path(open_path_);
    ImGui::SetCursorScreenPos(ImVec2(p.x + aw - bs - g8 - bu, p.y + S(2)));
    if (ui::button("Undo", ImVec2(bu, 0), false, dirty)) loaded_for.clear();
    if (dirty && ImGui::IsItemHovered()) ui::tooltip("Go back to the saved file");
    ImGui::SetCursorScreenPos(ImVec2(p.x + aw - bs, p.y + S(2)));
    if (ui::button(IC_SAVE "  Save", ImVec2(bs, 0), true, dirty)) {
      util::mkdirs(util::dirname(open_path_));
      util::write_file(open_path_, buf);
      dirty = false;
      toast("Saved", ok);
      for (auto& s : sessions)
        if (s->alive && s->cwd == proj) s->request("reload_skills");
    }
    ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + t + S(10)));
    ImGui::PushFont(F.mono, ts * 0.88f);
    if (ui::input_area("##mem", "Empty. Write what Claude should always know.", &buf, ImVec2(-1, ImGui::GetContentRegionAvail().y))) dirty = true;
    ImGui::PopFont();
  }
  ImGui::EndChild();
}

namespace {
std::vector<std::string> vars_of(const std::string& t) {
  std::vector<std::string> v;
  static const std::regex rx(R"(\{\{\s*([A-Za-z0-9_ -]+?)\s*\}\})");
  for (auto it = std::sregex_iterator(t.begin(), t.end(), rx); it != std::sregex_iterator(); ++it) {
    std::string n = (*it)[1];
    if (std::find(v.begin(), v.end(), n) == v.end()) v.push_back(n);
  }
  return v;
}
}  // namespace

void App::seed_prompts() {
  if (store.cfg.contains("prompts")) return;
  json p = json::array();
  auto add = [&](const char* n, const char* t) { p.push_back({{"name", n}, {"text", t}}); };
  add("What's left?", "Give me a short progress report: what's done, what's in progress, what's left, and any blockers. Don't stop working on anything.");
  add("Save before switching accounts", "I'm about to switch accounts. Quickly save everything: make sure all files are written, and update the handoff (or write a short one in .claude/handoffs/) with exactly where we are and the next step.");
  add("Explain step by step", "Explain {{topic}} step by step in plain words, with one worked example.");
  add("Fix the build", "Run the build/tests, fix every error you find, and repeat until it's clean. Tell me what you changed.");
  add("Read before editing", "Before editing any file in this task, Read it first (the Edit tool fails on unread files).");
  add("Review my changes", "Review the uncommitted changes (git diff) for bugs, edge cases and anything I'd regret. Be concrete.");
  add("Commit this", "Commit the current changes with a good message. Don't push.");
  store.cfg["prompts"] = p;
}

void App::use_prompt(const std::string& text, Session* s) {
  auto v = vars_of(text);
  if (!v.empty()) {
    fill_prompt = text;
    fill_vals.assign(v.size(), "");
    fill_target = s ? s->id : "";
    fill_open = true;
    return;
  }
  if (!s) s = cur();
  if (!s) s = new_session(project);
  auto& c = composers[s];
  c.text += (c.text.empty() ? "" : "\n") + text;
  c.focus = true;
  select(s);
}

void App::draw_fill_modal() {
  if (fill_open) {
    ImGui::OpenPopup("##fill");
    fill_open = false;
  }
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSize(ImVec2(S(640), 0));
  if (!ui::begin_dialog("##fill", ImGuiWindowFlags_AlwaysAutoResize)) return;
  float ts = text_size();
  ui::dialog_head(IC_BOOKMARK, ui::tint(2), "Fill in the prompt");
  ImGui::Dummy(ImVec2(0, S(2)));
  auto v = vars_of(fill_prompt);
  fill_vals.resize(v.size());
  for (size_t i = 0; i < v.size(); i++) {
    ui::text(v[i].c_str(), F.medium, ts * 0.85f, dim);
    if (i == 0 && ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    ImGui::InputTextMultiline(("##v" + std::to_string(i)).c_str(), &fill_vals[i], ImVec2(-1, S(70)));
  }
  ImGui::Dummy(ImVec2(0, S(4)));
  bool insert = ui::button(IC_CHECK "  Insert", ImVec2(S(160), 0), true);
  ImGui::SameLine();
  if (ui::ghost_button("Cancel") || ui::esc()) ImGui::CloseCurrentPopup();
  if (insert) {
    std::string t = fill_prompt;
    for (size_t i = 0; i < v.size(); i++) t = std::regex_replace(t, std::regex("\\{\\{\\s*" + v[i] + "\\s*\\}\\}"), fill_vals[i]);
    ImGui::CloseCurrentPopup();
    Session* s = find(fill_target);
    fill_prompt.clear();
    use_prompt(t, s);
  }
  ImGui::EndPopup();
}

void App::merge_queued_prompts() {
  auto it = store.cfg.find("prompts_add");
  if (it == store.cfg.end()) return;
  json add = *it;
  store.cfg.erase("prompts_add");
  json& P = store.cfg["prompts"];
  if (!P.is_array()) P = json::array();
  if (add.is_array())
    for (auto& n : add) {
      if (!n.is_object()) continue;
      bool have = false;
      for (auto& p : P)
        if (p.is_object() && p.value("name", std::string()) == n.value("name", std::string())) {
          have = true;
          if (p.value("folder", std::string()).empty() && n.contains("folder")) p["folder"] = n["folder"];
        }
      if (!have) P.push_back(n);
    }
  save_config();
}

void App::run_check(Session* s, std::function<void(bool)> done) {
  json d = project_defaults(s->cwd);
  std::string cmd = d.value("check", std::string());
  if (cmd.empty()) cmd = default_check(s->cwd);
  if (cmd.empty()) {
    if (!done) toast("Set a check command in Projects > Settings first.", warn);
    return;
  }
  problems[s->cwd].clear();
  checking.insert(s->cwd);
  std::string cwd = s->cwd;
  run_cmd({"/bin/sh", "-c", cmd + " 2>&1"}, cwd, [this, cwd, done](int code, const std::string& out, const std::string&) {
    checking.erase(cwd);
    static const std::regex rx(R"(^([^\s:][^:]*):(\d+):(?:(\d+):)?\s*(error|warning|fatal error)[:\s]+(.*)$)");
    auto& v = problems[cwd];
    for (auto& l : util::split(out, '\n')) {
      std::smatch m;
      static const std::regex kt(R"(^([ew]): (?:file://)?(/[^:]+):(\d+):(\d+)\s+(.*)$)");
      if (l.size() > 2000) continue;  // huge template errors: std::regex would recurse too deep
      if (std::regex_match(l, m, rx)) v.push_back({m[1], atoi(m[2].str().c_str()), m[4], m[5]});
      else if (std::regex_match(l, m, kt)) v.push_back({m[2], atoi(m[3].str().c_str()), m[1] == "e" ? "error" : "warning", m[5]});
      if (v.size() > 200) break;
    }
    if (v.empty() && code != 0) {
      std::string o = out;
      size_t w = o.find("What went wrong:");
      v.push_back({"", 0, "error", util::ellipsize(util::trim(w != std::string::npos ? o.substr(w + 16) : o), 400)});
    }
    toast(code == 0 && v.empty() ? "Check passed" : std::to_string(v.size()) + " problems", code == 0 ? ok : warn);
    if (done) done(code == 0);
  });
}

void App::draw_problems(Session* s, float w) {
  float ts = text_size();
  json d = project_defaults(s->cwd);
  if (d.value("check", std::string()).empty() && default_check(s->cwd).empty()) return;
  ImGui::Dummy(ImVec2(0, S(8)));
  ui::text(IC_WARN "  Problems", F.semi, ts * 0.95f);
  bool busy = checking.count(s->cwd);
  if (ui::button(busy ? IC_SPINNER "  Checking…" : IC_STETHOSCOPE "  Run check", ImVec2(w, 0), false, !busy)) run_check(s);
  auto& v = problems[s->cwd];
  for (auto& p : v) {
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + w);
    ui::text((p.file.empty() ? "" : util::basename(p.file) + ":" + std::to_string(p.line) + "  ").c_str(), F.mono, ts * 0.74f,
             p.kind == "warning" ? warn : bad);
    if (!p.file.empty()) {
      if (ImGui::IsItemHovered()) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        ui::tooltip(("Open " + p.file + " at line " + std::to_string(p.line) + " in your editor").c_str());
      }
      if (ImGui::IsItemClicked()) open_in_editor(plat::is_abs(p.file) ? p.file : s->cwd + "/" + p.file, p.line);
    }
    ui::text(p.msg.c_str(), F.ui, ts * 0.78f, dim);
    ImGui::PopTextWrapPos();
  }
  if (!v.empty() && ui::button(IC_SEND "  Send problems to Claude", ImVec2(w, 0), true, s->alive)) {
    std::string msg = "The project check reports these problems. Fix them:\n";
    for (auto& p : v) msg += "- " + (p.file.empty() ? "" : p.file + ":" + std::to_string(p.line) + ": ") + p.kind + ": " + p.msg + "\n";
    s->send(msg, s->busy ? "later" : "");
  }
}

std::string whisper_setup_script() {
  if (plat::win)
    return "set -e; d=\"$HOME/.local/share/whisper.cpp\"; mkdir -p \"$d/build/bin\" \"$d/models\"; cd \"$d\"; "
           "u=$(curl -fsSL 'https://api.github.com/repos/ggml-org/whisper.cpp/releases?per_page=30' | "
           "grep -oE 'https://[^\"]*/whisper-bin-(win-cpu-)?x64\\.zip' | head -1); curl -fL -o w.zip \"$u\"; "
           "rm -rf zip; mkdir zip; \"$(cygpath -u \"$SYSTEMROOT\")/System32/tar.exe\" -xf w.zip -C zip; "
           "cp \"$(dirname \"$(find zip -name whisper-cli.exe | head -1)\")\"/* build/bin/; rm -rf zip w.zip; "
           "[ -f models/ggml-large-v3-turbo-q5_0.bin ] || { curl -fL -o models/part "
           "https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-large-v3-turbo-q5_0.bin; "
           "mv models/part models/ggml-large-v3-turbo-q5_0.bin; }; "
           "echo; echo 'Speech-to-text is ready.'";
  return "set -e; mkdir -p \"$HOME/.local/share\"; cd \"$HOME/.local/share\"; "
         "[ -d whisper.cpp ] || git clone --depth 1 https://github.com/ggml-org/whisper.cpp; cd whisper.cpp; "
         "cmake -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF -DWHISPER_BUILD_TESTS=OFF; "
         "cmake --build build -j \"$(nproc)\" --target whisper-cli; "
         "[ -f models/ggml-large-v3-turbo-q5_0.bin ] || sh ./models/download-ggml-model.sh large-v3-turbo-q5_0; "
         "echo; echo 'Speech-to-text is ready.'";
}

std::string App::whisper_bin() {
  for (auto n : {"whisper-cli", "whisper-cpp", "main"}) {
    std::string p = util::find_exe(n);
    if (!p.empty() && std::string(n) != "main") return p;
  }
  for (auto l : {"/.local/share/ccdesk/whisper/whisper-cli", "/.local/share/whisper.cpp/build/bin/whisper-cli",
                 "/.local/share/whisper.cpp/build/bin/whisper-cli.exe"})
    if (util::exists(util::home() + l)) return util::home() + l;
  return "";
}

std::string App::whisper_model() {
  std::string d = util::home() + "/.local/share/ccdesk/whisper";
  for (auto n : {"ggml-base.en.bin", "ggml-small.en.bin", "ggml-base.bin", "ggml-small.bin", "ggml-tiny.en.bin"})
    if (util::exists(d + "/" + n)) return d + "/" + n;
  std::string w = util::home() + "/.local/share/whisper.cpp/models/ggml-large-v3-turbo-q5_0.bin";
  return util::exists(w) ? w : "";
}

void App::toggle_voice(Session* s) {
  if (voice.rec) {
    voice.rec->terminate();
    voice.stopping = true;
    return;
  }
  std::string pr = plat::win ? plat::exe_path() : util::find_exe("parecord");
  if (pr.empty()) {
    toast("Voice input needs parecord (PulseAudio/PipeWire).", bad);
    return;
  }
  if (whisper_bin().empty() || whisper_model().empty()) {
    toast("Voice input needs whisper.cpp: Settings > Voice input sets it up once.", warn);
    return;
  }
  voice.wav = util::home() + "/.cache/ccdesk/voice.wav";
  util::mkdirs(util::dirname(voice.wav));
  voice.rec = std::make_unique<Proc>();
  std::string err;
  std::vector<std::string> cmd = {pr, "--rate=16000", "--channels=1", "--format=s16le", "--file-format=wav", voice.wav};
  if (plat::win) cmd = {pr, "--record", voice.wav};
  if (!voice.rec->start(cmd, {}, util::home(), &err)) {
    voice.rec.reset();
    toast("Couldn't start recording: " + err, bad);
    return;
  }
  voice.session = s ? s->id : "";
  voice.started = util::now();
  voice.stopping = false;
}

void App::pump_voice() {
  if (!voice.rec || !voice.rec->exited()) return;
  voice.rec.reset();
  std::string sid = voice.session, lang = store.cfg.value("voice_lang", std::string("auto"));
  auto put = [this, sid](const std::string& heard) {
    std::string t = util::trim(heard);
    Session* s = find(sid);
    if (!s) s = cur();
    if (!s || t.empty()) return;
    auto& c = composers[s];
    c.text += (c.text.empty() || c.text.ends_with(" ") ? "" : " ") + t;
    c.focus = true;
  };
  auto whisper = [this, lang, put] {
    int threads = std::max(4, (int)std::thread::hardware_concurrency() / 2);  // whisper's own 4 take twice as long
    // without timestamps whisper.cpp skips whole sentences
    run_cmd({whisper_bin(), "-m", whisper_model(), "-f", voice.wav, "-np", "-t", std::to_string(threads), "-l", lang}, util::home(),
            [this, put](int code, const std::string& out, const std::string& err) {
              if (code != 0) return toast("Transcription failed: " + util::ellipsize(err, 120), bad);
              std::string all;
              for (auto& l : util::split(out, '\n')) {
                std::string x = util::trim(l);
                if (size_t at = x.find(']'); x.starts_with("[") && x.find("-->") < at && at != std::string::npos) x = util::trim(x.substr(at + 1));
                if (!x.empty()) all += (all.empty() ? "" : " ") + x;
              }
              put(all);
            });
  };
  whisper();
}
