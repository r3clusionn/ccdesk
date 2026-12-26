#include <algorithm>

#include "app.h"
#include "highlight.h"
#include "images.h"
#include "imgui_stdlib.h"
#include "markdown.h"

using namespace theme;

namespace {
json& pmeta(App& app, const std::string& path) {
  auto& cfg = app.store.cfg;
  if (!cfg.contains("project_meta") || !cfg["project_meta"].is_object()) cfg["project_meta"] = json::object();
  auto& m = cfg["project_meta"][path];
  if (!m.is_object()) m = json::object();
  return m;
}

std::string git_branch(const std::string& dir) {
  auto head = util::read_file(dir + "/.git/HEAD");
  if (!head) return "";
  std::string h = util::trim(*head);
  if (h.starts_with("ref: refs/heads/")) return h.substr(16);
  return h.substr(0, 8);
}

bool skip_dir(const std::string& n) {
  static const char* skip[] = {".git", "node_modules", "__pycache__", ".cache", ".venv", "venv", "target",
                               ".idea", ".vscode", ".gradle", ".next", "dist", ".mypy_cache"};
  for (auto s : skip)
    if (n == s) return true;
  return false;
}

std::string rel_time(double t) {
  double age = util::now() - t;
  if (age < 3600) return std::to_string(std::max(1, (int)(age / 60))) + "m ago";
  if (age < 86400) return std::to_string((int)(age / 3600)) + "h ago";
  if (age < 7 * 86400) return std::to_string((int)(age / 86400)) + "d ago";
  return util::fmt_date(t, "%b %d");
}

struct FileView {
  std::string path;
  std::string text;
  std::string lang;
  bool binary = false, too_big = false, image = false, markdown = false;
  double mtime = 0;
  std::shared_ptr<void> cache;
};

void load_file(FileView& fv, const std::string& path) {
  fv = FileView{};
  fv.path = path;
  fv.mtime = util::mtime(path);
  std::string l = util::lower(path);
  for (auto ext : {".png", ".jpg", ".jpeg", ".gif", ".bmp", ".svg", ".webp"})
    if (util::ends_with(l, ext)) fv.image = true;
  if (fv.image) return;
  int64_t sz = util::fsize(path);
  if (sz > 2 * 1024 * 1024) {
    fv.too_big = true;
    return;
  }
  fv.text = util::read_file(path).value_or("");
  size_t probe = std::min<size_t>(fv.text.size(), 8000);
  for (size_t i = 0; i < probe; i++)
    if (fv.text[i] == 0) {
      fv.binary = true;
      fv.text.clear();
      return;
    }
  fv.markdown = util::ends_with(l, ".md") || util::ends_with(l, ".markdown");
  std::string base = util::lower(util::basename(path));
  fv.lang = base == "makefile" ? "make" : base == "dockerfile" ? "sh" : hl::normalize_lang(base);
}

}  // namespace

void App::draw_projects(float W, float H) {
  float ts = text_size();
  static std::string filter;
  static std::string renaming;
  static char rename_buf[128];

  float lw = std::clamp(W * 0.24f, S(200), S(320));
  ImGui::PushStyleColor(ImGuiCol_ChildBg, panel);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(14), S(14)));
  ImGui::BeginChild("##plist", ImVec2(lw, H), ImGuiChildFlags_AlwaysUseWindowPadding);
  ui::vscroll_only();
  float aw = ImGui::GetContentRegionAvail().x;
  if (ui::button(IC_PLUS "  New", ImVec2((aw - S(8)) / 2, 0), true)) show_new_project = true;
  ImGui::SameLine(0, S(8));
  bool narrow_l = (aw - S(8)) / 2 < ui::text_w(IC_FOLDER_OPEN "  Open folder", F.medium, text_size()) + S(24);
  if (ui::button(narrow_l ? IC_FOLDER_OPEN "  Open" : IC_FOLDER_OPEN "  Open folder", ImVec2(-1, 0))) show_open_folder = true;
  if (ImGui::IsItemHovered()) ui::tooltip("Open a folder as a project");
  ImGui::Dummy(ImVec2(0, S(4)));
  ui::search_box("pf", "Find a project", &filter, -1);
  ImGui::Dummy(ImVec2(0, S(6)));

  std::vector<ProjectInfo*> pinned, rest;
  for (auto& p : store.projects) {
    std::string disp = pmeta(*this, p.path).value("name", std::string());
    if (!util::icontains(p.path, filter) && !util::icontains(disp, filter)) continue;
    (pmeta(*this, p.path).value("pinned", false) ? pinned : rest).push_back(&p);
  }
  auto row = [&](ProjectInfo* p) {
    json& m = pmeta(*this, p->path);
    std::string disp = m.value("name", std::string());
    if (disp.empty()) disp = p->name;
    int color = m.value("color", -1);
    ImGui::PushID(p->path.c_str());
    ImU32 c = project_color(p->path);
    std::string when = p->last_used > 0 ? rel_time(p->last_used) : "";
    if (m.value("pinned", false)) when += when.empty() ? IC_PIN : "  " IC_PIN;
    if (ui::row("r", disp.c_str(), {.icon = IC_FOLDER, .col = c, .sel = p->path == project, .right = when.c_str(), .w = aw, .h = ts * 2.45f})) set_project(p->path);
    if (ImGui::IsItemHovered()) ui::tooltip(util::tilde(p->path).c_str());
    if (ImGui::BeginPopupContextItem("ctx")) {
      bool pin = m.value("pinned", false);
      if (ui::menu_item(pin ? IC_PIN "  Unpin" : IC_PIN "  Pin to top")) m["pinned"] = !pin;
      if (ui::menu_item(IC_PENCIL "  Rename…")) {
        renaming = p->path;
        snprintf(rename_buf, sizeof rename_buf, "%s", disp.c_str());
      }
      if (ui::begin_menu(IC_PALETTE "  Colour")) {
        int tint = m.value("tint", -1);
        if (ui::menu_item("Automatic", nullptr, color < 0 && tint < 0)) m.erase("color"), m.erase("tint");
        ImU32 cc[10];
        for (int ci = 0; ci < 10; ci++) cc[ci] = ui::tint(ci);
        if (int ci = ui::swatches(cc, 10, tint); ci >= 0) m["tint"] = ci, m.erase("color"), save_config(), ImGui::CloseCurrentPopup();
        ui::end_menu();
      }
      ImGui::Separator();
      if (ui::menu_item(IC_TIMES "  Hide from list")) store.remove_project(p->path);
      ImGui::EndPopup();
      save_config();
    }
    ImGui::PopID();
  };
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, S(3)));
  if (!pinned.empty()) {
    ui::heading("Pinned", accent, IC_PIN);
    for (auto* p : pinned) row(p);
    ui::heading("Others", 0, IC_FOLDER);
  }
  for (auto* p : rest) row(p);
  if (pinned.empty() && rest.empty()) ui::text("No project with that name", F.ui, ts * 0.88f, dim);
  ImGui::PopStyleVar();
  ImGui::EndChild();
  ImGui::PopStyleVar();
  ImGui::PopStyleColor();

  if (!renaming.empty()) {
    ImGui::OpenPopup("Rename project");
  }
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  if (ui::begin_dialog("Rename project", ImGuiWindowFlags_AlwaysAutoResize)) {
    ui::dialog_head(IC_PENCIL, ui::tint(0), "Rename project");
    ui::text("Display name", F.ui, ts * 0.85f, dim);
    ui::info("The folder is not renamed.");
    ImGui::SetNextItemWidth(S(360));
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    bool enter = ImGui::InputText("##rn", rename_buf, sizeof rename_buf, ImGuiInputTextFlags_EnterReturnsTrue);
    if (ui::button("Save", ImVec2(S(100), 0), true) || enter) {
      if (util::trim(rename_buf).empty()) pmeta(*this, renaming).erase("name");
      else pmeta(*this, renaming)["name"] = util::trim(rename_buf);
      save_config();
      renaming.clear();
      ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ui::ghost_button("Cancel") || ui::esc()) {
      renaming.clear();
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
  }

  ImGui::SameLine(0, 0);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(26), S(18)));
  ImGui::BeginChild("##phome", ImVec2(W - lw, H), ImGuiChildFlags_AlwaysUseWindowPadding,
                    ImGuiWindowFlags_NoScrollbar);
  float cw = ImGui::GetContentRegionAvail().x;
  json& m = pmeta(*this, project);
  std::string disp = m.value("name", std::string());
  if (disp.empty()) disp = project == util::home() ? "Home" : util::basename(project);
  std::string branch = git_branch(project);
  ImU32 pc = project_color(project);
  auto sessions_here = store.sessions_of(project);
  bool can_pick = !sessions_here.empty();
  {
    auto* dl = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetCursorScreenPos();
    float t = ts * 2.7f, fh = ImGui::GetFrameHeight(), g = S(6), ib = fh + S(4);
    float b1 = ui::text_w(IC_PLUS "  New chat", F.medium, ts) + S(30), b2 = ui::text_w(IC_FORWARD "  Pick up", F.medium, ts) + S(30), bw = b1 + b2 + 3 * ib + 4 * g;
    bool below = cw < bw + S(260);
    ui::tile_at(dl, p, t, IC_FOLDER, pc);
    float x = p.x + t + S(13), room = cw - t - S(13) - (below ? 0 : bw + S(16));
    ui::dtext(dl, ImVec2(x, p.y + t * 0.29f), disp.c_str(), F.bold, ts * 1.35f, text, room);
    std::string sub = util::tilde(project) + (branch.empty() ? "" : "    " IC_BRANCH "  " + branch);
    ui::dtext(dl, ImVec2(x, p.y + t * 0.8f), sub.c_str(), F.ui, ts * 0.84f, dim, room);
    ImGui::SetCursorScreenPos(below ? ImVec2(p.x, p.y + t + S(10)) : ImVec2(p.x + cw - bw, p.y + (t - fh) * 0.5f));
    if (ui::button(IC_PLUS "  New chat", ImVec2(b1, 0), true)) new_session(project);
    ImGui::SameLine(0, g);
    if (ui::button(IC_FORWARD "  Pick up", ImVec2(b2, 0), false, can_pick)) pick_up(sessions_here[0]);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
      ui::tooltip(can_pick ? ("A fresh chat that goes on where the last one stopped, with a handoff:\n" +
                              util::ellipsize(sessions_here[0].title.empty() ? sessions_here[0].first_prompt : sessions_here[0].title, 60)).c_str()
                           : "No chats in this project yet");
    ImGui::SameLine(0, g);
    ImGui::BeginDisabled(!can_pick);
    if (ui::icon_button("pk", IC_CHEV_DOWN, "Pick up another chat", false, ts * 0.9f)) ImGui::OpenPopup("pickfrom");
    ImGui::EndDisabled();
    ImGui::SameLine(0, g);
    if (ui::icon_button("term", IC_TERMINAL, "Open a terminal here", false, ts * 0.95f)) plat::open_terminal(project);
    ImGui::SameLine(0, g);
    if (ui::icon_button("dir", IC_FOLDER_OPEN, "Open the folder", false, ts * 0.95f)) util::open_url(project);
    ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + t + (below ? S(10) + fh : 0)));
    ImGui::Dummy(ImVec2(1, S(6)));
  }
  if (ImGui::BeginPopup("pickfrom")) {
    ui::text("Pick up which chat?", F.semi, ts * 0.85f, dim);
    int n = 0;
    for (auto& si : sessions_here) {
      if (n++ > 25) break;
      std::string t = (si.title.empty() ? si.first_prompt : si.title);
      std::string lbl = util::ellipsize(t, 60) + "   ·   " + rel_time(si.mtime);
      if (ui::menu_item(lbl.c_str())) pick_up(si);
    }
    ImGui::EndPopup();
  }

  static int tab = 0;
  if (store.cfg.contains("projects_tab")) {
    tab = store.cfg["projects_tab"];
    store.cfg.erase("projects_tab");
  }
  const char* tabs[] = {"Chats", "Files", "CLAUDE.md", "Memory", "Settings"};
  ui::segmented("ptabs", &tab, tabs, 5, std::min(cw, S(720)));
  ImGui::Dummy(ImVec2(0, S(4)));

  if (tab == 0) {
    static std::string sf;
    ui::search_box("sf", "Find a chat", &sf, std::min(cw, S(360)));
    ImGui::BeginChild("##sess");
    ui::vscroll_only();
    float rw = ImGui::GetContentRegionAvail().x - S(8);
    std::string group;
    std::string today = util::fmt_date(util::now(), "%Y-%j"), yday = util::fmt_date(util::now() - 86400, "%Y-%j");
    int shown = 0;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, S(5)));
    for (auto& si : sessions_here) {
      std::string title = !si.title.empty() ? si.title : si.first_prompt;
      if (!sf.empty() && !util::icontains(title, sf) && !util::icontains(si.first_prompt, sf)) continue;
      shown++;
      std::string day = util::fmt_date(si.mtime, "%Y-%j");
      std::string gr = day == today ? "Today" : day == yday ? "Yesterday" : util::now() - si.mtime < 7 * 86400 ? "This week" : util::fmt_date(si.mtime, "%B %Y");
      if (gr != group) ui::heading(gr.c_str(), 0, IC_CLOCK), group = gr;
      Session* live = find(si.id);
      auto& meta = store.session_meta(si.id);
      std::string sub = util::fmt_date(si.mtime, day == today || day == yday ? "%H:%M" : "%a %b %d, %H:%M") + "  ·  " + util::fmt_size((double)si.size);
      if (multi() && meta.account >= 0 && meta.account < (int)acc.list.size()) sub += "  ·  " + acc.list[meta.account].name;
      if (meta.handoff) sub += "  ·  handoff";
      std::string state = !live ? "" : !live->perms.empty() ? "needs you" : live->busy ? "working" : "open";
      ImGui::PushID(si.id.c_str());
      ImVec2 r0 = ImGui::GetCursorScreenPos();
      float rh = ts * 3.1f, ib = ts * 1.9f;
      bool click = ui::row("r", title.c_str(), {.icon = live ? IC_COMMENTS : IC_COMMENT, .col = pc, .card = true, .sub = sub.c_str(), .right = state.c_str(),
                                                .right_col = state == "needs you" ? warn : state == "working" ? accent : ok, .w = rw, .h = rh, .keep = ib + S(4), .busy = live && live->busy && live->perms.empty()});
      if (ImGui::BeginPopupContextItem("ctx")) {
        if (ui::menu_item(IC_COMMENTS "  Open")) click = true;
        if (ui::menu_item(IC_FORWARD "  Pick up in a fresh chat")) pick_up(si);
        if (ui::menu_item(IC_PENCIL "  Rename…")) {
          rename_target_id = si.id;
          snprintf(this->rename_buf, sizeof this->rename_buf, "%s", title.c_str());
          show_rename = true;
        }
        if (ui::menu_item(IC_COPY "  Copy session id")) util::set_clipboard(si.id);
        ImGui::EndPopup();
      }
      ImVec2 back = ImGui::GetCursorScreenPos();
      ImGui::SetCursorScreenPos(ImVec2(r0.x + rw - ib - S(8), r0.y + (rh - ib) * 0.5f));
      if (ui::icon_button("pick", IC_FORWARD, "Pick it up in a fresh chat with an empty context", false, ts * 0.9f)) pick_up(si), click = false;
      ImGui::SetCursorScreenPos(back);
      ImGui::Dummy(ImVec2(0, 0));
      if (click) open_session(si);
      ImGui::PopID();
    }
    ImGui::PopStyleVar();
    if (!shown) {
      if (sessions_here.empty()) ui::empty(IC_COMMENTS, "No chats yet", "Chats in this project show here, newest first.", pc);
      else ui::empty(IC_SEARCH, "No chat with that name", "The Search page also looks inside the chats.");
    }
    ImGui::EndChild();
  } else if (tab == 1) {
    static std::string root_for;
    static FileView fv;
    static std::string ffilter;
    static std::map<std::string, bool> open_dirs;
    if (root_for != project) {
      root_for = project;
      fv = FileView{};
      open_dirs.clear();
    }
    float tree_w = std::min(S(360), cw * 0.36f);
    ImGui::BeginGroup();
    ui::search_box("ff", "Find a file", &ffilter, tree_w);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, panel);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(8), S(8)));
    ImGui::BeginChild("##tree", ImVec2(tree_w, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    ui::vscroll_only();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 0));
    auto line = [&](const std::string& p, const std::string& name, int depth, bool dir, bool open) {
      ImGui::SetCursorPosX(ImGui::GetCursorPosX() + depth * S(14));
      auto lk = file_look(p, dir);
      return ui::row("l", name.c_str(), {.icon = dir && open ? IC_FOLDER_OPEN : lk.icon, .col = lk.col, .tile = false, .sel = !dir && fv.path == p, .h = ts * 1.75f, .font = F.ui});
    };
    std::function<void(const std::string&, int)> walk = [&](const std::string& dir, int depth) {
      auto names = util::list_dir(dir);
      std::vector<std::string> dirs, files;
      for (auto& n : names) {
        if (n.starts_with(".") && n != ".claude" && n != ".github") continue;
        (util::is_dir(dir + "/" + n) ? dirs : files).push_back(n);
      }
      for (auto& d : dirs) {
        if (skip_dir(d)) continue;
        std::string p = dir + "/" + d;
        ImGui::PushID(p.c_str());
        bool& o = open_dirs[p];
        if (!ffilter.empty()) o = true;
        if (line(p, d, depth, true, o)) o = !o;
        ImGui::PopID();
        if (o && depth < 12) walk(p, depth + 1);
      }
      for (auto& f : files) {
        if (!ffilter.empty() && !util::icontains(f, ffilter)) continue;
        std::string p = dir + "/" + f;
        ImGui::PushID(p.c_str());
        if (line(p, f, depth, false, false)) load_file(fv, p);
        if (ImGui::BeginPopupContextItem("fctx")) {
          if (ui::menu_item(IC_COPY "  Copy path")) util::set_clipboard(p);
          if (Session* s = cur(); s && ui::menu_item(IC_COMMENT "  Mention in chat (@)")) {
            composers[s].text += "@" + p + " ";
            composers[s].focus = true;
            view = View::Chat;
          }
          if (ui::menu_item(IC_EXTERNAL "  Open with system app")) util::open_url(p);
          ImGui::EndPopup();
        }
        ImGui::PopID();
      }
    };
    walk(project, 0);
    ImGui::PopStyleVar();
    ImGui::EndChild();
    ImGui::EndGroup();
    ImGui::SameLine(0, S(12));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, panel);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(14), S(12)));
    ImGui::BeginChild("##preview", ImVec2(0, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    md::sel_begin();
    if (fv.path.empty()) {
      ui::empty(IC_FILE, "No file open", "Pick one on the left to look at it here.", ui::tint(0));
    } else {
      if (util::mtime(fv.path) != fv.mtime) load_file(fv, fv.path);
      std::string rel = fv.path.starts_with(project + "/") ? fv.path.substr(project.size() + 1) : fv.path;
      float pw = ImGui::GetContentRegionAvail().x;
      {
        auto lk = file_look(fv.path);
        ImVec2 p = ImGui::GetCursorScreenPos();
        float t = ts * 2.2f, ib = ts * 1.9f, g = S(4), bw = 3 * ib + 2 * g, x = p.x + t + S(11);
        auto* dl = ImGui::GetWindowDrawList();
        ui::tile_at(dl, p, t, lk.icon, lk.col);
        ui::dtext(dl, ImVec2(x, p.y + t * 0.28f), rel.c_str(), F.semi, ts * 0.95f, text, pw - t - bw - S(24));
        ui::dtext(dl, ImVec2(x, p.y + t * 0.8f), (util::fmt_date(fv.mtime, "%b %d, %H:%M") + "  ·  " + util::fmt_size((double)util::fsize(fv.path))).c_str(), F.ui, ts * 0.79f, dim);
        ImGui::SetCursorScreenPos(ImVec2(p.x + pw - bw, p.y + (t - ib) * 0.5f));
        Session* s = cur();
        ImGui::BeginDisabled(!s);
        if (ui::icon_button("men", IC_COMMENT, "Mention it in the open chat", false, ts * 0.9f) && s) composers[s].text += "@" + fv.path + " ", composers[s].focus = true, view = View::Chat;
        ImGui::EndDisabled();
        ImGui::SameLine(0, g);
        if (ui::icon_button("cp", IC_COPY, "Copy the path", false, ts * 0.9f)) util::set_clipboard(fv.path);
        ImGui::SameLine(0, g);
        if (ui::icon_button("op", IC_EXTERNAL, "Open it", false, ts * 0.9f)) open_path(fv.path);
        ImGui::SetCursorScreenPos(p);
        ImGui::Dummy(ImVec2(pw, t + S(4)));
      }
      if (is_model_file(fv.path)) {
        draw_model(fv.path, pw, std::max(S(300), ImGui::GetContentRegionAvail().y - S(10)));
      } else if (fv.image) {
        const Tex* t = images::file(fv.path);
        if (t && !t->failed) {
          float iw = std::min(pw, (float)t->w);
          ImGui::Image((ImTextureID)t->imid(), ImVec2(iw, t->h * iw / t->w));
          if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand), ui::tooltip("Click to enlarge");
          if (ImGui::IsItemClicked()) view_img = fv.path;
        } else {
          ui::text("Can't display this image.", F.ui, ts * 0.9f, dim);
        }
      } else if (fv.binary) {
        ui::text("This file has no text to show. Open it with the button at the top right.", F.ui, ts * 0.9f, dim);
      } else if (fv.too_big) {
        ui::text("This file is larger than 2 MB. Open it with the button at the top right.", F.ui, ts * 0.9f, dim);
      } else if (fv.markdown) {
        md::render(fv.text, (int)fv.mtime, fv.cache, pw - S(8));
      } else {
        md::code_block(fv.text, fv.lang, pw - S(8), fv.cache, (int)fv.mtime);
      }
    }
    md::sel_end();
    ImGui::EndChild();
  } else if (tab == 2) {
    static std::string loaded_for, buf;
    static double mt = 0;
    std::string path = project + "/CLAUDE.md";
    if (loaded_for != project || (util::mtime(path) != mt && !ImGui::IsAnyItemActive())) {
      buf = util::read_file(path).value_or("");
      loaded_for = project;
      mt = util::mtime(path);
    }
    float fh = ImGui::GetFrameHeight();
    ImGui::AlignTextToFramePadding();
    ui::text(IC_BOOK "  CLAUDE.md", F.semi, ts, ui::tint(2));
    ui::info("Instructions Claude reads at the start of every chat in this project.");
    bool changed = buf != util::read_file(path).value_or("");
    float b1 = S(90), b2 = ui::text_w(IC_MAGIC "  Let Claude write it", F.medium, ts) + S(28);
    ImGui::SameLine(std::max(S(150), ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x - b1 - b2 - S(6)));
    if (ui::button(IC_MAGIC "  Let Claude write it", ImVec2(b2, 0))) new_session(project, "/init");
    if (ImGui::IsItemHovered()) ui::tooltip("Starts a chat with /init: Claude looks through the project and writes this file");
    ImGui::SameLine(0, S(6));
    if (ui::button("Save", ImVec2(b1, 0), true, changed)) {
      util::write_file(path, buf);
      mt = util::mtime(path);
      toast("Saved CLAUDE.md", ok);
    }
    (void)fh;
    ImGui::PushFont(F.mono, ts * 0.88f);
    ui::input_area("##cmd", "This project has no CLAUDE.md yet. Write what Claude should always know here, or let Claude write it.", &buf, ImVec2(-1, ImGui::GetContentRegionAvail().y));
    ImGui::PopFont();
  } else if (tab == 3) {
    draw_memory_editor(project);
  } else if (tab == 4) {
    ImGui::BeginChild("##defs");
    ui::vscroll_only();
    draw_project_defaults(project);
    ImGui::EndChild();
  }
  ImGui::EndChild();
  ImGui::PopStyleVar();
}
