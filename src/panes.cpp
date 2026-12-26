#include <filesystem>
#include <regex>

#include "app.h"
#include "images.h"
#include "imgui_stdlib.h"
#include "markdown.h"

using namespace theme;
namespace fs = std::filesystem;

std::vector<std::string> terminal_cmd(const std::string& title, const std::string& script);

namespace {
std::string browser() { return plat::browser(); }
std::set<int> listening_ports() { return plat::listening_ports(); }

struct Preview {
  std::string target, png, err;
  std::string edit, shown;
  int ver = 0, auto_s = 0;
  bool busy = false;
  double at = 0, src_mtime = 0, started = 0;
};
std::map<std::string, Preview> PV;

bool is_url(const std::string& t) { return t.rfind("http://", 0) == 0 || t.rfind("https://", 0) == 0 || t.rfind("file://", 0) == 0; }

}  // namespace

void App::preview_render(Session* s) {
  auto& p = PV[s->id];
  if (p.busy || p.target.empty()) return;
  std::string br = browser();
  if (br.empty()) {
    p.err = "No Chromium-based browser found (Chrome, Chromium, Edge or Brave) to render the page.";
    return;
  }
  std::string t = util::trim(p.target);
  std::string url = is_url(t) ? t : plat::file_url(util::expand(t));
  if (!is_url(t) && !util::exists(util::expand(t))) {
    p.err = "File not found: " + t;
    return;
  }
  if (!is_url(t)) p.src_mtime = util::mtime(util::expand(t));
  std::string dir = util::home() + "/.cache/ccdesk/preview";
  util::mkdirs(dir);
  std::string out = dir + "/" + s->id.substr(0, 8) + "-" + std::to_string(++p.ver) + ".png";
  p.busy = true;
  p.started = util::now();
  // swiftshader: WebGL pages draw without a GPU
  std::string sid = s->id;
  run_cmd({"/bin/sh", "-c",
           "p=$(mktemp -d) || exit 1; timeout 40 \"$1\" --headless=new --hide-scrollbars --mute-audio --use-angle=swiftshader "
           "--enable-unsafe-swiftshader --user-data-dir=\"$p\" --window-size=1440,900 --virtual-time-budget=5000 "
           "--screenshot=\"$3\" \"$2\" >/dev/null 2>&1; rm -rf \"$p\"; [ -s \"$3\" ]",
           "sh", br, url, out},
          util::home(), [sid, out](int code, const std::string&, const std::string&) {
            auto& q = PV[sid];
            q.busy = false;
            q.at = util::now();
            if (code == 0 && util::exists(out)) {
              std::error_code ec;
              if (!q.png.empty() && q.png != out) fs::remove(q.png, ec);
              q.png = out;
              q.err.clear();
            } else {
              q.err = "Couldn't render it (is the page up?). Try Refresh, or Open in browser.";
            }
          });
}

void App::pump_preview() {
  for (auto& [id, p] : PV) {
    Session* s = find(id);
    if (!s || p.busy || p.target.empty()) continue;
    double now = util::now();
    bool due = p.auto_s > 0 && now - p.at > p.auto_s;
    // a local file: re-render when it changes (Claude edited it)
    if (!is_url(p.target) && now - p.at > 1.5) {
      double mt = util::mtime(util::expand(util::trim(p.target)));
      if (mt > 0 && mt != p.src_mtime) due = true;
    }
    if (due) preview_render(s);
  }
}

static void show_claude(App& app, Session* s, Preview& p) {
  // the preview file is replaced on the next render
  std::string keep = util::home() + "/.cache/ccdesk/preview/sent-" + std::to_string((long long)util::now()) + ".png";
  std::error_code ec;
  fs::copy_file(p.png, keep, fs::copy_options::overwrite_existing, ec);
  auto& c = app.composers[s];
  c.attachments.push_back(keep);
  if (util::trim(c.text).empty()) c.text = "This is a screenshot of " + p.target + " right now. Check it looks right and fix anything that's off.";
  c.focus = true;
}

static void preview_controls(App& app, Session* s, float w, bool wide) {
  auto& p = PV[s->id];
  if (p.shown != p.target) p.shown = p.target, p.edit = util::tilde(p.target);
  float g = S(6), fw = wide ? w - S(536) : w;
  bool below = wide && fw < S(160);
  if (below) fw = w;
  bool go = ui::icon_input("pvt", IC_GLOBE, "Address or file", &p.edit, fw, true);
  if (p.target.empty() && ImGui::IsItemHovered()) ui::tooltip("Type an address like localhost:8081, or a file like ~/page.html, then press Enter");
  if (go && !util::trim(p.edit).empty()) {
    std::string t = util::trim(p.edit);
    if (t.starts_with("localhost") || t.starts_with("127.0.0.1")) t = "http://" + t;
    p.target = p.shown = p.edit = t, p.png.clear(), p.err.clear();
    app.preview_render(s);
  } else if (p.edit.empty() && !p.target.empty() && !p.busy) {
    p.target.clear(), p.shown.clear(), p.png.clear(), p.err.clear();
  }
  bool open = !p.target.empty(), pic = open && !p.png.empty();
  auto tip = [&](const char* t, bool on) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ui::tooltip(on ? t : (std::string(t) + ".\nOpen a page first.").c_str());
  };
  float bw = below ? (w - 3 * g) * 0.21f : wide ? S(105) : (w - 2 * g) / 3;
  if (wide && !below) ImGui::SameLine(0, S(10));
  if (ui::button(IC_REFRESH "  Refresh", ImVec2(bw, 0), false, open && !p.busy)) app.preview_render(s);
  tip("Load the page again", open);
  ImGui::SameLine(0, g);
  if (ui::button(IC_EXTERNAL "  Browser", ImVec2(bw, 0), false, open)) util::open_url(is_url(p.target) ? p.target : util::expand(util::trim(p.target)));
  tip("Open the page in your browser", open);
  if (!wide) {
    ImGui::SameLine(0, g);
    if (ui::button(IC_EXPAND "  Wide", ImVec2(bw, 0), false, open)) app.preview_wide = true;
    tip("Show the page in a big window", open);
  } else ImGui::SameLine(0, g);
  float half = below ? (w - 3 * g) * 0.29f : wide ? S(149) : (w - g) * 0.5f;
  const char* au[] = {"Manual", "Every 5 s", "Every 15 s", "Every 60 s"};
  int ai = p.auto_s == 5 ? 1 : p.auto_s == 15 ? 2 : p.auto_s == 60 ? 3 : 0;
  ImGui::SetNextItemWidth(half);
  if (ImGui::Combo("##pva", &ai, au, 4)) p.auto_s = ai == 1 ? 5 : ai == 2 ? 15 : ai == 3 ? 60 : 0;
  if (ImGui::IsItemHovered()) ui::tooltip("How often it refreshes. Local files also refresh whenever they change.");
  ImGui::SameLine(0, g);
  if (ui::button(IC_CAMERA "  Show Claude", ImVec2(half, 0), false, pic)) show_claude(app, s, p);
  tip("Puts a picture of the page in your next message", pic);
}

static bool preview_pages(App& app, Session* s, float w, bool boxed) {
  auto& p = PV[s->id];
  struct Page {
    std::string target, name, right;
    const char* icon;
    ImU32 col;
  };
  std::vector<Page> run, chat, proj;
  auto have = [&](const std::string& t) {
    for (auto* v : {&run, &chat, &proj})
      for (auto& x : *v)
        if (x.target == t) return true;
    return false;
  };
  auto add = [&](std::vector<Page>& v, const std::string& path) {
    std::string t = util::tilde(path), l = util::lower(path);
    bool pdf = util::ends_with(l, ".pdf");
    if (!have(t)) v.push_back({t, util::basename(path), "", pdf ? IC_FILE_PDF : IC_FILE_CODE, pdf ? ui::tint(7) : ui::tint(1)});
  };
  for (int port : listening_ports())
    if ((port >= 3000 && port <= 3010) || port == 4173 || port == 4321 || port == 5000 || port == 5173 || port == 5500 || (port >= 8000 && port <= 8090) || port == 8888 || port == 9000)
      run.push_back({"http://localhost:" + std::to_string(port), "localhost:" + std::to_string(port), "", IC_GLOBE, ui::tint(3)});
  for (size_t i = s->artifacts.size(); i-- > 0 && chat.size() < 6;)
    if ((s->artifacts[i].kind == "html" || s->artifacts[i].kind == "pdf") && !s->artifacts[i].path.empty()) add(chat, s->artifacts[i].path);
  for (auto& pg : app.project_pages(s->cwd))
    if (proj.size() < 6) add(proj, pg);
  if (run.empty() && chat.empty() && proj.empty()) return false;
  auto list = [&](const char* id, const char* icon, ImU32 col, const char* title, const char* tip, std::vector<Page>& v) {
    if (v.empty()) return;
    if (boxed) ui::box_begin(id, w), ui::box_title(icon, col, title, nullptr, 0, tip);
    else ui::heading(title, 0, icon);
    ImGui::PushID(id);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, S(2)));
    for (auto& x : v) {
      if (ui::row(x.target.c_str(), x.name.c_str(), {.icon = x.icon, .col = x.col, .sel = x.target == p.target})) p.target = x.target, p.png.clear(), p.err.clear(), app.preview_render(s);
      if (ImGui::IsItemHovered()) ui::tooltip(x.target.c_str());
    }
    ImGui::PopStyleVar();
    ImGui::PopID();
    if (boxed) ui::box_end(), ui::box_gap();
  };
  list("run", IC_BOLT, ui::tint(3), "Running now", "Web servers that are running on this computer", run);
  list("chat", IC_COMMENT, ui::tint(2), "Made in this chat", "Pages and PDFs that Claude made in this chat", chat);
  list("proj", IC_FOLDER, ui::tint(0), "In this project", "The newest pages and PDFs in the project's folder", proj);
  return true;
}

static void preview_image(App& app, Session* s, float w, float max_h) {
  float ts = text_size();
  auto& p = PV[s->id];
  if (!p.err.empty()) {
    ui::box_begin("pverr", w);
    ui::box_title(IC_WARN, warn, "Couldn't open it");
    ImGui::PushTextWrapPos(0);
    ui::text(p.err.c_str(), F.ui, ts * 0.84f, dim);
    ImGui::PopTextWrapPos();
    ui::box_end();
    ui::box_gap();
  }
  if (p.png.empty()) {
    if (p.busy) ui::empty(IC_HOURGLASS, "Loading the page", nullptr, ui::tint(5));
    return;
  }
  if (auto* t = images::file(p.png); t && t->w > 0) {
    float iw = w, ih = t->h * iw / t->w;
    if (max_h > 0 && ih > max_h) ih = max_h, iw = t->w * ih / t->h;
    ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + iw, a.y + ih);
    if (ImGui::InvisibleButton("##pvimg", ImVec2(iw, ih))) app.view_img = p.png;
    bool hv = ImGui::IsItemHovered();
    if (hv) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand), ui::tooltip("Click to enlarge");
    auto* dl = ImGui::GetWindowDrawList();
    dl->AddImageRounded((ImTextureID)t->imid(), a, b, ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, S(9));
    dl->AddRect(a, b, hv ? alpha(accent, 0.7f) : border, S(9), 0, S(1));
    std::string when = (p.busy ? std::string("Reloading") : "Loaded at " + util::fmt_clock(p.at));
    ui::text(when.c_str(), F.ui, ts * 0.78f, faint);
  }
}

void App::preview_open(Session* s, const std::string& target) {
  PV[s->id].target = target;
  right_panel = true, right_tab = 7;
  preview_render(s);
}

void App::draw_preview_tab(Session* s, float w) {
  auto& p = PV[s->id];
  preview_controls(*this, s, w, false);
  ImGui::Dummy(ImVec2(0, S(2)));
  if (p.target.empty()) {
    if (!preview_pages(*this, s, w, true))
      ui::empty(IC_GLOBE, "Nothing open yet", "Type an address or a file above. The page shows here and follows changes, so you can watch what Claude builds.", ui::tint(5));
    return;
  }
  preview_image(*this, s, w, 0);
  ImGui::Dummy(ImVec2(0, S(2)));
  if (ui::fold("pvmore", "Other pages", -1, false, 0, w)) preview_pages(*this, s, w, true);
}

void App::draw_preview_window() {
  Session* s = cur();
  if (!preview_wide || !s) return;
  ImVec2 vs = ImGui::GetMainViewport()->Size;
  ImGui::SetNextWindowSize(ImVec2(vs.x * 0.7f, vs.y * 0.8f), ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
  ImGui::PushStyleColor(ImGuiCol_WindowBg, panel);
  if (ImGui::Begin(IC_GLOBE "  Web###pvwide", &preview_wide, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
    float bw = ImGui::GetContentRegionAvail().x;
    preview_controls(*this, s, bw, true);
    if (PV[s->id].target.empty()) preview_pages(*this, s, bw, false);
    ImVec2 av = ImGui::GetContentRegionAvail();
    preview_image(*this, s, av.x, av.y - text_size() * 1.5f);
  }
  ImGui::End();
  ImGui::PopStyleColor();
}

void App::draw_split_menu(Session* s) {
  if (!ImGui::BeginPopup("##splitmenu")) return;
  ui::text("Show beside this chat", F.semi, text_size() * 0.8f, dim);
  int n = 0;
  for (auto& sp : sessions)
    if (sp.get() != s) {
      n++;
      std::string l = util::ellipsize(sp->title.empty() ? "New session" : sp->title, 50) + "   " + util::tilde(sp->cwd);
      if (ui::menu_item((l + "##" + sp->id).c_str())) split_a = s->id, split_b = sp->id, split_on = true;
    }
  if (!n) ImGui::TextDisabled("No other open sessions");
  ImGui::Separator();
  if (ui::menu_item(IC_PLUS "  New session beside it")) {
    std::string a = s->id;
    Session* b = new_session(s->cwd);
    if (b) split_a = a, split_b = b->id, split_on = true;
  }
  if (split_on && ui::menu_item(IC_TIMES "  Back to one chat")) split_on = false;
  ImGui::EndPopup();
}

bool App::draw_split(float w, float h) {
  if (!split_on) return false;
  Session* a = find(split_a);
  Session* b = find(split_b);
  Session* c = cur();
  if (!a || !b || a == b || (c != a && c != b)) return false;
  float ts = text_size();
  float gap = S(6), pw = std::floor((w - gap) / 2), head = ts * 1.9f;
  ImVec2 o = ImGui::GetCursorPos();
  Session* pick = nullptr;
  for (int i = 0; i < 2; i++) {
    Session* s = i ? b : a;
    float x = o.x + i * (pw + gap);
    ImGui::SetCursorPos(ImVec2(x, o.y));
    ImVec2 sp = ImGui::GetCursorScreenPos();
    auto* dl = ImGui::GetWindowDrawList();
    bool focused = s == c;
    dl->AddRectFilled(sp, ImVec2(sp.x + pw, sp.y + head), focused ? alpha(accent, 0.10f) : panel);
    dl->AddRectFilled(ImVec2(sp.x, sp.y + head - S(2)), ImVec2(sp.x + pw, sp.y + head), focused ? accent : border);
    dl->PushClipRect(sp, ImVec2(sp.x + pw - S(40), sp.y + head), true);
    std::string t = (s->busy ? IC_SPINNER "  " : "") + (s->title.empty() ? std::string("New session") : s->title) + "   " +
                    util::tilde(s->cwd);
    dl->AddText(F.medium, ts * 0.85f, ImVec2(sp.x + S(12), sp.y + (head - ts * 0.85f) * 0.5f), focused ? text : dim, t.c_str());
    dl->PopClipRect();
    ImGui::PushID(s->id.c_str());
    ImGui::SetCursorScreenPos(ImVec2(sp.x + pw - S(34), sp.y + (head - S(28)) * 0.5f));
    if (ui::icon_button("x", IC_TIMES, "Close this pane (the session stays open)")) {
      split_on = false;
      select(i ? a : b);
      ImGui::PopID();
      return true;
    }
    ImGui::SetCursorPos(ImVec2(x, o.y + head));
    draw_chat(s, pw, h - head);
    ImGui::PopID();
    ImVec2 mn = sp, mx = ImVec2(sp.x + pw, sp.y + h);
    if (!focused && ImGui::IsMouseClicked(0) && ImGui::IsMouseHoveringRect(mn, mx) && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId))
      pick = s;
  }
  ImVec2 so = ImGui::GetWindowPos();
  ImGui::GetWindowDrawList()->AddLine(ImVec2(so.x + o.x + pw + gap * 0.5f, so.y + o.y), ImVec2(so.x + o.x + pw + gap * 0.5f, so.y + o.y + h),
                                      border, S(2));
  if (pick) select(pick);
  return true;
}

namespace {
struct Pr {
  bool has = false, loading = false;
  int number = 0, total = 0, failed = 0, pending = 0;
  std::string state, title, url, merge_state;
  std::vector<std::string> failed_names;
  double at = -1000;
  int last_pending = -1;
};
std::map<std::string, Pr> PRS;
std::string merge_cwd;
int merge_method = 0;
bool merge_delete = true, merge_busy = false;
}  // namespace

void App::pump_pr() {
  static double last = 0;
  if (util::now() - last < 2) return;
  last = util::now();
  static bool gh = !util::find_exe("gh").empty();
  if (!gh || !store.cfg.value("pr_status", true) && store.cfg.value("chip_pr", true)) return;
  std::set<std::string> dirs;
  if (cur()) dirs.insert(cur()->cwd);
  if (split_on)
    for (auto& id : {split_a, split_b})
      if (Session* s = find(id)) dirs.insert(s->cwd);
  for (auto& d : dirs) {
    auto& gi = git_info[d];
    if (gi.checked == 0 || (util::now() - gi.checked > 300 && !gi.loading)) {
      refresh_git(d);
      continue;
    }
    if (!gi.is_repo || gi.remote.find("github.com") == std::string::npos) continue;
    auto& p = PRS[d];
    double every = p.has && p.pending > 0 ? 30 : 120;
    if (p.loading || util::now() - p.at < every) continue;
    p.loading = true;
    run_cmd({"gh", "pr", "view", "--json", "number,title,state,url,mergeStateStatus,statusCheckRollup"}, d,
            [this, d](int code, const std::string& out, const std::string&) {
              auto& p = PRS[d];
              p.loading = false;
              p.at = util::now();
              json j = json::parse(out, nullptr, false);
              if (code != 0 || !j.is_object()) {
                p.has = false;
                return;
              }
              p.has = true;
              p.number = j.value("number", 0);
              p.title = j.value("title", std::string());
              p.state = j.value("state", std::string());
              p.url = j.value("url", std::string());
              p.merge_state = j.value("mergeStateStatus", std::string());
              p.total = p.failed = p.pending = 0;
              p.failed_names.clear();
              if (j.contains("statusCheckRollup") && j["statusCheckRollup"].is_array())
                for (auto& c : j["statusCheckRollup"]) {
                  if (!c.is_object()) continue;
                  p.total++;
                  std::string name = c.value("name", c.value("context", std::string("check")));
                  std::string st = c.value("status", std::string()), concl = c.value("conclusion", std::string()),
                              state = c.value("state", std::string());
                  bool pending = (!st.empty() && st != "COMPLETED") || state == "PENDING" || state == "EXPECTED";
                  bool bad = concl == "FAILURE" || concl == "TIMED_OUT" || concl == "CANCELLED" || concl == "ACTION_REQUIRED" ||
                             state == "FAILURE" || state == "ERROR";
                  if (pending) p.pending++;
                  else if (bad) p.failed++, p.failed_names.push_back(name);
                }
              if (p.last_pending > 0 && p.pending == 0 && p.total > 0)
                notify(p.failed ? "Checks failed on PR #" + std::to_string(p.number) : "Checks passed on PR #" + std::to_string(p.number),
                       p.title, cur());
              p.last_pending = p.pending;
            });
  }
}

bool App::pr_chip(Session* s, std::string& label, ImU32& col, std::string& tip) {
  auto it = PRS.find(s->cwd);
  if (it == PRS.end() || !it->second.has) return false;
  auto& p = it->second;
  label = IC_GITHUB "  #" + std::to_string(p.number);
  if (p.state == "MERGED") label += " merged", col = ok;
  else if (p.state == "CLOSED") label += " closed", col = dim;
  else if (p.failed) label += "  " IC_TIMES " " + std::to_string(p.failed) + " failing", col = bad;
  else if (p.pending) label += "  checks running", col = warn;
  else if (p.total) label += "  " IC_CHECK " checks", col = ok;
  else col = dim;
  tip = "Pull request #" + std::to_string(p.number) + ": " + p.title + "\n" + std::to_string(p.total) + " checks, " +
        std::to_string(p.failed) + " failing, " + std::to_string(p.pending) + " running.\nClick for actions.";
  return true;
}

void App::draw_pr_menu(Session* s) {
  if (!ImGui::BeginPopup("##prmenu")) return;
  auto& p = PRS[s->cwd];
  ui::text(("#" + std::to_string(p.number) + "  " + util::ellipsize(p.title, 60)).c_str(), F.semi, text_size() * 0.85f);
  for (auto& n : p.failed_names) ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(bad), "  %s  %s", IC_TIMES, n.c_str());
  ImGui::Separator();
  if (ui::menu_item(IC_EXTERNAL "  Open on GitHub")) util::open_url(p.url);
  if (ui::menu_item(IC_REFRESH "  Refresh")) p.at = -1000;
  if (ui::menu_item(IC_WRENCH "  Fix failing checks", nullptr, false, p.failed > 0 && s->alive))
    s->send("The CI checks on pull request #" + std::to_string(p.number) + " are failing (" + util::join(p.failed_names, ", ") +
                "). Run `gh pr checks " + std::to_string(p.number) + "` and `gh run view --log-failed` to see why, fix the "
                "cause, run the relevant tests locally, then commit and push to the same branch.",
            s->busy ? "later" : "");
  if (ui::menu_item(IC_MERGE "  Merge…", nullptr, false, p.state == "OPEN")) merge_cwd = s->cwd;
  ImGui::EndPopup();
}

void App::draw_pr_merge_modal() {
  if (merge_cwd.empty()) return;
  if (!ImGui::IsPopupOpen("##prmerge")) ImGui::OpenPopup("##prmerge");
  float ts = text_size();
  ImGui::SetNextWindowSize(ImVec2(S(560), 0), ImGuiCond_Always);
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  if (!ui::begin_dialog("##prmerge", ImGuiWindowFlags_AlwaysAutoResize)) return;
  auto& p = PRS[merge_cwd];
  ui::dialog_head(IC_MERGE, ui::tint(2), ("Merge pull request #" + std::to_string(p.number)).c_str());
  ImGui::PushTextWrapPos(S(530));
  ui::text(p.title.c_str(), F.ui, ts * 0.85f, dim);
  if (p.failed || p.pending)
    ui::text((std::to_string(p.failed) + " checks failing, " + std::to_string(p.pending) + " still running.").c_str(), F.ui,
             ts * 0.85f, warn);
  if (p.merge_state == "BLOCKED" || p.merge_state == "DIRTY")
    ui::text(p.merge_state == "DIRTY" ? "GitHub reports merge conflicts." : "GitHub says merging is blocked (reviews or required checks).",
             F.ui, ts * 0.85f, warn);
  ImGui::PopTextWrapPos();
  const char* m[] = {"Squash", "Merge commit", "Rebase"};
  ui::segmented("##mm", &merge_method, m, 3, S(420));
  ui::check("Delete the branch after merging", &merge_delete);
  bool close = false;
  if (ui::button(merge_busy ? IC_SPINNER "  Merging…" : IC_MERGE "  Merge on GitHub", ImVec2(S(200), 0), true, !merge_busy)) {
    merge_busy = true;
    std::vector<std::string> argv = {"gh", "pr", "merge", std::to_string(p.number),
                                     merge_method == 0 ? "--squash" : merge_method == 1 ? "--merge" : "--rebase"};
    if (merge_delete) argv.push_back("--delete-branch");
    std::string d = merge_cwd;
    run_cmd(argv, d, [this, d](int code, const std::string&, const std::string& err) {
      merge_busy = false;
      if (code == 0) {
        toast("Merged.", ok);
        PRS[d].at = -1000;
        merge_cwd.clear();
      } else {
        toast("GitHub didn't merge it: " + util::ellipsize(util::trim(err), 160), bad);
      }
    });
  }
  ImGui::SameLine();
  if (ui::ghost_button("Cancel") || ui::esc()) close = true;
  if (close) {
    merge_cwd.clear();
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
}

void App::worktree_setup(Session* s, const std::string& root) {
  json d = project_defaults(root);
  std::string copy = d.value("wt_copy", std::string()), setup = d.value("wt_setup", std::string());
  int copied = 0;
  for (auto& raw : util::split(copy, ' ')) {
    for (auto& f : util::split(raw, '\n')) {
      std::string rel = util::trim(f);
      if (rel.empty() || rel.find("..") != std::string::npos || plat::is_abs(rel)) continue;
      std::error_code ec;
      if (!fs::exists(root + "/" + rel, ec)) continue;
      fs::create_directories(fs::path(s->cwd + "/" + rel).parent_path(), ec);
      fs::copy(root + "/" + rel, s->cwd + "/" + rel, fs::copy_options::overwrite_existing | fs::copy_options::recursive, ec);
      copied += !ec;
    }
  }
  if (copied) s->add_note(std::string(IC_COPY "  Copied ") + std::to_string(copied) + " local file(s) into the worktree: " + copy);
  if (!util::trim(setup).empty()) {
    s->add_note(std::string(IC_PLAY "  Running the worktree setup: ") + setup);
    run_action(s, {{"name", "Worktree setup"}, {"cmd", setup}});
  }
}

namespace {
struct DRow {
  int la = -1, lb = -1;
  std::string a, b;
  char ka = ' ', kb = ' ';
  bool hunk = false;
};
std::vector<DRow> parse_split(const std::string& diff) {
  std::vector<DRow> rows;
  std::vector<std::pair<int, std::string>> dels, adds;
  int la = 0, lb = 0;
  auto tabs = [](std::string t) {
    std::string o;
    for (char c : t) o += c == '\t' ? std::string("    ") : std::string(1, c);
    return o;
  };
  auto flush = [&] {
    size_t n = std::max(dels.size(), adds.size());
    for (size_t i = 0; i < n; i++) {
      DRow r;
      if (i < dels.size()) r.la = dels[i].first, r.a = dels[i].second, r.ka = '-';
      if (i < adds.size()) r.lb = adds[i].first, r.b = adds[i].second, r.kb = '+';
      rows.push_back(r);
    }
    dels.clear(), adds.clear();
  };
  for (auto& l : util::split(diff, '\n')) {
    if (l.rfind("@@", 0) == 0) {
      flush();
      int a = 0, b = 0;
      sscanf(l.c_str(), "@@ -%d%*[^+]+%d", &a, &b);
      la = a, lb = b;
      DRow r;
      r.hunk = true;
      r.a = l;
      rows.push_back(r);
    } else if (l.rfind("diff --git", 0) == 0 || l.rfind("index ", 0) == 0 || l.rfind("--- ", 0) == 0 || l.rfind("+++ ", 0) == 0 ||
               l.rfind("new file", 0) == 0 || l.rfind("deleted file", 0) == 0 || l.rfind("similarity", 0) == 0 ||
               l.rfind("rename ", 0) == 0 || l.rfind("\\", 0) == 0) {
      continue;
    } else if (!l.empty() && l[0] == '-') {
      dels.push_back({la++, tabs(l.substr(1))});
    } else if (!l.empty() && l[0] == '+') {
      adds.push_back({lb++, tabs(l.substr(1))});
    } else {
      flush();
      DRow r;
      r.la = la++, r.lb = lb++;
      r.a = r.b = tabs(l.empty() ? "" : l.substr(1));
      rows.push_back(r);
    }
    if (rows.size() > 20000) break;
  }
  flush();
  return rows;
}

void draw_split_diff(const std::string& diff, bool split) {
  static std::map<size_t, std::vector<DRow>> cache;
  size_t key = std::hash<std::string>{}(diff);
  if (cache.size() > 30) cache.clear();
  if (!cache.count(key)) cache[key] = parse_split(diff);
  auto& rows = cache[key];
  float ts = text_size(), fs = ts * 0.82f;
  ImGui::PushFont(F.mono, fs);
  ImU32 del_bg = alpha(bad, 0.16f), add_bg = alpha(ok, 0.16f);
  int cols = split ? 4 : 3;
  if (ImGui::BeginTable("##sd", cols, ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV)) {
    float lnw = ImGui::CalcTextSize("00000").x;
    ImGui::TableSetupScrollFreeze(0, 0);
    if (split) {
      ImGui::TableSetupColumn("a#", ImGuiTableColumnFlags_WidthFixed, lnw);
      ImGui::TableSetupColumn("a", ImGuiTableColumnFlags_WidthStretch);
      ImGui::TableSetupColumn("b#", ImGuiTableColumnFlags_WidthFixed, lnw);
      ImGui::TableSetupColumn("b", ImGuiTableColumnFlags_WidthStretch);
    } else {
      ImGui::TableSetupColumn("a#", ImGuiTableColumnFlags_WidthFixed, lnw);
      ImGui::TableSetupColumn("b#", ImGuiTableColumnFlags_WidthFixed, lnw);
      ImGui::TableSetupColumn("t", ImGuiTableColumnFlags_WidthStretch);
    }
    struct U {
      int la, lb;
      const std::string* t;
      char k;
      bool hunk;
    };
    static std::vector<U> urows;
    static size_t ukey = 0;
    if (!split && ukey != key) {
      urows.clear();
      for (auto& r : rows) {
        if (r.hunk) urows.push_back({-1, -1, &r.a, ' ', true});
        else if (r.ka == ' ' && r.kb == ' ') urows.push_back({r.la, r.lb, &r.a, ' ', false});
      }
      urows.clear();
      std::vector<U> adds;
      for (auto& r : rows) {
        if (r.hunk || (r.ka == ' ' && r.kb == ' ')) {
          for (auto& a : adds) urows.push_back(a);
          adds.clear();
          urows.push_back(r.hunk ? U{-1, -1, &r.a, ' ', true} : U{r.la, r.lb, &r.a, ' ', false});
          continue;
        }
        if (r.ka == '-') urows.push_back({r.la, -1, &r.a, '-', false});
        if (r.kb == '+') adds.push_back({-1, r.lb, &r.b, '+', false});
      }
      for (auto& a : adds) urows.push_back(a);
      ukey = key;
    }
    int n = split ? (int)rows.size() : (int)urows.size();
    ImGuiListClipper clip;
    clip.Begin(n);
    char buf[16];
    while (clip.Step())
      for (int i = clip.DisplayStart; i < clip.DisplayEnd; i++) {
        ImGui::TableNextRow();
        if (split) {
          auto& r = rows[i];
          if (r.hunk) {
            ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, alpha(accent, 0.08f));
            ImGui::TableSetColumnIndex(1);
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(faint), "%s", r.a.c_str());
            continue;
          }
          ImGui::TableSetColumnIndex(0);
          if (r.la >= 0) snprintf(buf, sizeof buf, "%d", r.la), ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(faint), "%s", buf);
          ImGui::TableSetColumnIndex(1);
          if (r.ka == '-') ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg, del_bg);
          if (r.la >= 0) ImGui::TextUnformatted(r.a.c_str());
          ImGui::TableSetColumnIndex(2);
          if (r.lb >= 0) snprintf(buf, sizeof buf, "%d", r.lb), ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(faint), "%s", buf);
          ImGui::TableSetColumnIndex(3);
          if (r.kb == '+') ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg, add_bg);
          if (r.lb >= 0) ImGui::TextUnformatted(r.b.c_str());
        } else {
          auto& u = urows[i];
          if (u.hunk) {
            ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, alpha(accent, 0.08f));
            ImGui::TableSetColumnIndex(2);
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(faint), "%s", u.t->c_str());
            continue;
          }
          if (u.k == '-') ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, del_bg);
          if (u.k == '+') ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, add_bg);
          ImGui::TableSetColumnIndex(0);
          if (u.la >= 0) snprintf(buf, sizeof buf, "%d", u.la), ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(faint), "%s", buf);
          ImGui::TableSetColumnIndex(1);
          if (u.lb >= 0) snprintf(buf, sizeof buf, "%d", u.lb), ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(faint), "%s", buf);
          ImGui::TableSetColumnIndex(2);
          ImGui::Text("%c %s", u.k, u.t->c_str());
        }
      }
    ImGui::EndTable();
  }
  ImGui::PopFont();
}
}  // namespace

namespace {
struct RepoDiffs {
  std::vector<FileDiff> files;
  double at = -100;
  bool loading = false;
};
std::map<std::string, RepoDiffs> RD;
}  // namespace

static void load_repo_diffs(App& app, const std::string& cwd) {
  auto& r = RD[cwd];
  if (r.loading || util::now() - r.at < 5) return;
  r.loading = true;
  app.run_cmd({"git", "diff", "HEAD", "--numstat"}, cwd, [cwd](int code, const std::string& out, const std::string&) {
    auto& r = RD[cwd];
    r.loading = false;
    r.at = util::now();
    std::vector<FileDiff> v;
    if (code == 0)
      for (auto& l : util::split(out, '\n')) {
        auto parts = util::split(l, '\t');
        if (parts.size() < 3) continue;
        FileDiff d;
        d.add = parts[0] == "-" ? -1 : atoi(parts[0].c_str());
        d.del = parts[1] == "-" ? -1 : atoi(parts[1].c_str());
        d.path = parts[2];
        for (auto& old : r.files)
          if (old.path == d.path && old.add == d.add && old.del == d.del) d = old;
        v.push_back(d);
      }
    r.files = v;
  });
}

void App::draw_diff_window() {
  Session* s = cur();
  if (!show_diff_window || !s) return;
  ImVec2 vs = ImGui::GetMainViewport()->Size;
  ImGui::SetNextWindowSize(ImVec2(vs.x * 0.85f, vs.y * 0.85f), ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
  ImGui::PushStyleColor(ImGuiCol_WindowBg, panel);
  if (ImGui::Begin(IC_BRANCH "  Review changes###diffwin", &show_diff_window, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
    float ts = text_size();
    bool repo_mode = s->snap_base.empty();
    if (repo_mode) load_repo_diffs(*this, s->cwd);
    auto& v = repo_mode ? RD[s->cwd].files : diffs[s];
    static std::string sel;
    int split = store.cfg.value("diff_split", 1);
    const char* lay[] = {"Unified", "Side by side"};
    float top = ImGui::GetCursorScreenPos().y;
    if (ui::segmented("##dl", &split, lay, 2, S(260))) store.cfg["diff_split"] = split, save_config();
    float bar = ImGui::GetItemRectSize().y;
    ImGui::SameLine();
    ui::info(repo_mode ? "Everything in this project that isn't committed yet, compared with the last commit."
                       : "Everything that changed since this chat's first message.");
    int add = 0, del = 0;
    for (auto& d : v) add += std::max(0, d.add), del += std::max(0, d.del);
    if (!v.empty()) {
      auto* dl = ImGui::GetWindowDrawList();
      float x = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x, y = top + bar * 0.5f;
      std::string dt = "−" + std::to_string(del), at = "+" + std::to_string(add), ft = std::to_string(v.size()) + (v.size() == 1 ? " file" : " files");
      for (auto& [t, c] : {std::pair{&dt, bad}, std::pair{&at, ok}, std::pair{&ft, dim}}) {
        x -= ui::text_w(t->c_str(), F.semi, ts * 0.85f);
        ui::dtext(dl, ImVec2(x, y), t->c_str(), F.semi, ts * 0.85f, c);
        x -= S(12);
      }
    }
    ImGui::Dummy(ImVec2(0, S(2)));
    if (v.empty()) {
      ui::empty(IC_BRANCH, "No changes yet", "Files that Claude changes show up here.", ok);
    } else {
      if (std::none_of(v.begin(), v.end(), [&](auto& d) { return d.path == sel; })) sel = v[0].path;
      float lw = std::clamp(ImGui::GetContentRegionAvail().x * 0.24f, S(190), S(360));
      ImGui::PushStyleColor(ImGuiCol_ChildBg, bg);
      ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(6), S(6)));
      ImGui::BeginChild("##dfiles", ImVec2(lw, 0), ImGuiChildFlags_Borders);
      ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(S(6), S(2)));
      for (auto& d : v) {
        std::string st = d.add < 0 ? "binary" : "+" + std::to_string(d.add) + " −" + std::to_string(d.del);
        auto lk = file_look(d.path);
        if (ui::row(d.path.c_str(), util::basename(d.path).c_str(), {.icon = lk.icon, .col = lk.col, .tile = false, .sel = sel == d.path, .right = st.c_str(), .h = ts * 1.9f, .font = F.ui})) sel = d.path;
        if (ImGui::IsItemHovered()) ui::tooltip(d.path.c_str());
      }
      ImGui::PopStyleVar();
      ImGui::EndChild();
      ImGui::SameLine(0, S(12));
      ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(12), S(10)));
      ImGui::BeginChild("##dbody", ImVec2(0, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding);
      ImGui::PopStyleVar();
      for (auto& d : v)
        if (d.path == sel) {
          auto lk = file_look(d.path);
          ImVec2 p = ImGui::GetCursorScreenPos();
          float w = ImGui::GetContentRegionAvail().x, h = ImGui::GetFrameHeight(), t = ts * 1.9f;
          const char *edit = IC_EXTERNAL "  Open in editor", *undo = IC_UNDO "  Revert this file";
          float eb = ui::text_w(edit, F.medium, ts) + S(26), ub = repo_mode ? 0 : ui::text_w(undo, F.medium, ts) + S(26), bw = eb + (ub > 0 ? ub + S(8) : 0);
          auto* dl = ImGui::GetWindowDrawList();
          ui::tile_at(dl, ImVec2(p.x, p.y + (h - t) * 0.5f), t, lk.icon, lk.col);
          ui::dtext(dl, ImVec2(p.x + t + S(10), p.y + h * 0.5f), d.path.c_str(), F.semi, ts * 0.95f, text, w - t - bw - S(24));
          ImGui::SetCursorScreenPos(ImVec2(p.x + w - bw, p.y));
          if (ub > 0) {
            if (ui::button(undo, ImVec2(ub, 0))) revert_file(s, d.path);
            ImGui::SameLine(0, S(8));
          }
          if (ui::button(edit, ImVec2(eb, 0))) open_in_editor(s->cwd + "/" + d.path, 0);
          ImGui::Dummy(ImVec2(0, S(2)));
          if (!d.loaded && !d.loading) {
            d.loading = true;
            if (!repo_mode) load_file_diff(s, d.path);
            else {
              std::string cwd = s->cwd, path = d.path;
              run_cmd({"git", "diff", "HEAD", "--", path}, cwd, [cwd, path](int, const std::string& out, const std::string&) {
                for (auto& f : RD[cwd].files)
                  if (f.path == path) f.diff = out, f.loaded = true;
              });
            }
          }
          if (d.loaded) draw_split_diff(d.diff, split == 1);
          else ui::text(IC_SPINNER "  Loading…", F.ui, ts * 0.85f, faint);
          break;
        }
      ImGui::EndChild();
      ImGui::PopStyleVar();
      ImGui::PopStyleColor();
    }
  }
  ImGui::End();
  ImGui::PopStyleColor();
}

namespace {
std::string cloud_id;
std::string cloud_text;
bool cloud_pushing = false;

// git refuses a commit without a message
template <class Files> std::string files_message(const Files& files) {
  std::string m = "Update " + std::to_string(files.size()) + (files.size() == 1 ? " file" : " files");
  size_t i = 0;
  for (auto& f : files) {
    if (i == 5) { m += ", …"; break; }
    m += (i++ ? ", " : ": ") + util::basename(util::trim(f.second));
  }
  return m;
}
}  // namespace

void App::open_cloud(Session* s) {
  cloud_id = s->id;
  cloud_text = "Continue this work from my local session \"" + (s->title.empty() ? std::string("session") : s->title) +
               "\".\n\n" + progress_text(s);
  refresh_git(s->cwd);
}

void App::claude_in_terminal(const std::string& cwd, int account, const std::vector<std::string>& args) {
  auto& a = acc.list[std::clamp(account, 0, (int)acc.list.size() - 1)];
  std::string script = "cd \"$1\" || exit 1; [ -n \"$2\" ] && export CLAUDE_CONFIG_DIR=\"$2\"; shift 2; claude \"$@\"; echo; "
                       "echo 'Done. Press Enter to close.'; read x";
  auto cmd = terminal_cmd("claude", script);
  if (cmd.empty()) {
    toast("No terminal found (st, alacritty, kitty, foot, xterm)", warn);
    return;
  }
  cmd.insert(cmd.end(), {"sh", cwd, a.dir});
  cmd.insert(cmd.end(), args.begin(), args.end());
  util::spawn_detached(cmd);
}

void App::draw_cloud_modal() {
  if (cloud_id.empty()) return;
  Session* s = find(cloud_id);
  if (!s) {
    cloud_id.clear();
    return;
  }
  if (!ImGui::IsPopupOpen("##cloud")) ImGui::OpenPopup("##cloud");
  float ts = text_size();
  ImGui::SetNextWindowSize(ImVec2(S(720), 0), ImGuiCond_Always);
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  if (!ui::begin_dialog("##cloud", ImGuiWindowFlags_AlwaysAutoResize)) return;
  auto& gi = git_info[s->cwd];
  ui::dialog_head(IC_CLOUD, ui::tint(0), "Continue in the cloud");
  ui::info("Starts a Claude Code session on claude.ai/code that keeps working while your computer sleeps, on your plan's usage "
           "limits. Follow it on the web or in the Claude app; bring it back later with \"Bring a cloud session here\". It starts "
           "from GitHub when it can. Otherwise the terminal asks whether to upload your local copy of the repo (including "
           "uncommitted changes to tracked files) to Anthropic: that choice is yours there.");
  ImGui::Dummy(ImVec2(0, S(6)));
  ImGui::PushTextWrapPos(S(660));
  ui::card_begin("##cloudchk", ImVec2(ImGui::GetContentRegionAvail().x, 0), panel2);
  bool github = gi.is_repo && gi.remote.find("github.com") != std::string::npos;
  int dirty = (int)gi.files.size();
  bool unpushed = gi.is_repo && (!gi.upstream || gi.ahead > 0);
  auto line = [&](bool good, const std::string& t) {
    ui::text(((good ? IC_CHECK "  " : IC_WARN "  ") + t).c_str(), F.ui, ts * 0.85f, good ? ok : warn);
  };
  line(github, github ? "GitHub repo: " + gi.remote
                      : gi.is_repo ? "Not on GitHub: the terminal will offer to upload your local copy instead"
                                   : "Not a git repo: cloud sessions need one");
  if (github) {
    line(dirty == 0, dirty == 0 ? "No uncommitted changes" : std::to_string(dirty) + " uncommitted file(s): the cloud won't see them");
    line(!unpushed, !unpushed ? "Branch " + gi.branch + " is pushed" : "Branch " + gi.branch + " has commits GitHub doesn't have yet");
    if ((dirty || unpushed) &&
        ui::button(cloud_pushing ? IC_SPINNER "  Committing and pushing…" : IC_UPLOAD "  Commit & push first", ImVec2(0, 0), false, !cloud_pushing)) {
      cloud_pushing = true;
      std::string d = s->cwd;
      auto fin = [this, d](bool okd) {
        cloud_pushing = false;
        refresh_git(d);
        toast(okd ? "Pushed." : "Commit or push failed: see the Changes tab.", okd ? ok : bad);
      };
      if (dirty) git_commit(d, files_message(gi.files), true, false, fin);
      else git_push(d, false, fin);
    }
  }
  ui::card_end();
  ImGui::PopTextWrapPos();
  ImGui::Dummy(ImVec2(0, S(6)));
  ui::text("Task for the cloud session", F.medium, ts * 0.85f, dim);
  ui::info("Edit freely.");
  ImGui::InputTextMultiline("##ct", &cloud_text, ImVec2(-1, S(200)));
  bool close = false;
  if (ui::button(IC_CLOUD "  Start in the cloud", ImVec2(S(220), 0), true, gi.is_repo && !util::trim(cloud_text).empty())) {
    std::string task = cloud_text;
    if (!gi.branch.empty()) task = "Work on the branch " + gi.branch + ".\n\n" + task;
    claude_in_terminal(s->cwd, s->account, std::vector<std::string>{"--cloud", task});
    s->add_note(std::string(IC_CLOUD "  Sent to a cloud session (see the terminal for its link). Bring it back with More → Bring a cloud session here."));
    close = true;
  }
  ImGui::SameLine();
  if (ui::ghost_button(IC_DOWNLOAD "  Bring a cloud session here")) {
    claude_in_terminal(s->cwd, s->account, std::vector<std::string>{"--teleport"});
    close = true;
  }
  ImGui::SameLine();
  if (ui::ghost_button("Cancel") || ui::esc()) close = true;
  if (close) {
    cloud_id.clear();
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
}
