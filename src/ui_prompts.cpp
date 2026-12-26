#include <algorithm>

#include "app.h"
#include "imgui_internal.h"
#include "imgui_stdlib.h"
#include "util.h"

using namespace theme;
std::vector<std::string> wrap_lines(std::string s, ImFont* f, float size, float w, int lines);
std::string ago_text(double t);

namespace {
std::string str(const json& j, const char* k) {
  auto it = j.find(k);
  return it != j.end() && it->is_string() ? it->get<std::string>() : "";
}

const char* folder_icon(const std::string& name) {
  static const std::pair<const char*, const char*> m[] = {
      {"code", IC_CODE},      {"debug", IC_WRENCH},  {"fix", IC_WRENCH},     {"doc", IC_FILE},       {"agent", IC_ROBOT},
      {"game", IC_ROCKET},   {"pc", IC_DESKTOP},     {"linux", IC_TERMINAL},
      {"research", IC_GLOBE}, {"review", IC_EYE},    {"learn", IC_BOOK},     {"session", IC_COMMENTS},
      {"chat", IC_COMMENTS},  {"writ", IC_PENCIL},   {"math", IC_FLASK},     {"design", IC_PALETTE}, {"cad", IC_CUBE},
      {"git", IC_GIT},        {"test", IC_CHECK},    {"plan", IC_TASKS},     {"web", IC_GLOBE},      {"music", IC_BELL}};
  std::string l = util::lower(name);
  for (auto& [k, ic] : m)
    if (l.find(k) != std::string::npos) return ic;
  return IC_FOLDER;
}

struct Lib {
  std::string folder = "*";
  std::string filter, new_folder, rename, rename_to;
  int sel = -1;
  bool jump = false;
  double del_at = 0;
  bool focus_name = false, focus_rename = false;
  int tab = 0;
} L;
}  // namespace

static ImU32 folder_color(App& a, const std::string& f, const std::vector<std::string>& all) {
  if (f.empty()) return dim;
  auto& c = a.store.cfg["prompt_folders"];
  if (c.is_object() && c.contains(f) && c[f].is_number_integer()) return ui::tint(c[f].get<int>());
  int i = (int)(std::find(all.begin(), all.end(), f) - all.begin());
  return ui::tint(i);
}

static void prompts_page(App& a, float W, float H) {
  float ts = text_size();
  json& P = a.store.cfg["prompts"];
  if (!P.is_array()) P = json::array();
  json& FC = a.store.cfg["prompt_folders"];
  if (!FC.is_object()) FC = json::object();
  std::vector<std::string> folders;
  bool loose = false;
  for (auto& p : P) {
    std::string f = str(p, "folder");
    if (f.empty()) loose = true;
    else if (std::find(folders.begin(), folders.end(), f) == folders.end()) folders.push_back(f);
  }
  std::sort(folders.begin(), folders.end(), [](auto& x, auto& y) { return util::lower(x) < util::lower(y); });
  if (L.folder != "*" && L.folder[0] != '+' && !L.folder.empty() && std::find(folders.begin(), folders.end(), L.folder) == folders.end()) L.folder = "*";
  if (L.sel >= (int)P.size()) L.sel = -1;
  auto color = [&](const std::string& f) { return folder_color(a, f, folders); };
  auto use = [&](int i) {
    P[i]["used"] = util::now();
    a.save_config();
    Session* t = a.library_pick ? a.library_pick : a.cur();
    a.library_pick = nullptr;
    a.use_prompt(str(P[i], "text"), t);
  };
  auto drop_here = [&](const std::string& f) {
    if (!ImGui::BeginDragDropTarget()) return;
    if (auto* pl = ImGui::AcceptDragDropPayload("PROMPT")) {
      int i = *(const int*)pl->Data;
      if (i >= 0 && i < (int)P.size()) P[i]["folder"] = f, a.save_config();
    }
    ImGui::EndDragDropTarget();
  };

  bool side = W > S(780);
  float fw = side ? S(196) : 0, gap = S(16);
  if (side) {
    ImGui::BeginChild("##folders", ImVec2(fw, H));
    ui::vscroll_only();
    auto nav = [&](const char* key, const char* icon, ImU32 col, const char* name) {
      if (ui::row(key, name, {.icon = icon, .col = col, .sel = L.folder == key})) L.folder = key;
    };
    nav("*", IC_LIST, accent, "All prompts");
    nav("+star", IC_STAR, ui::tint(6), "Starred");
    nav("+recent", IC_HISTORY, ui::tint(5), "Recently used");
    ui::heading("Folders");
    std::string del;
    for (auto& f : folders) {
      ImU32 c = color(f);
      if (L.rename == f) {
        ImGui::SetNextItemWidth(-1);
        if (L.focus_rename) ImGui::SetKeyboardFocusHere(), L.focus_rename = false;
        bool ent = ImGui::InputText("##rn", &L.rename_to, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
        if (ent || ImGui::IsItemDeactivated()) {
          std::string to = util::trim(L.rename_to);
          if (!to.empty() && to != f) {
            for (auto& p : P)
              if (str(p, "folder") == f) p["folder"] = to;
            if (FC.contains(f)) FC[to] = FC[f], FC.erase(f);
            if (L.folder == f) L.folder = to;
            a.save_config();
          }
          L.rename.clear();
        }
        continue;
      }
      ImGui::PushID(f.c_str());
      if (ui::row("f", f.c_str(), {.icon = folder_icon(f), .col = c, .sel = L.folder == f})) L.folder = f;
      drop_here(f);
      if (ImGui::BeginPopupContextItem("fm")) {
        if (ui::menu_item(IC_PENCIL "  Rename…")) L.rename = L.rename_to = f, L.focus_rename = true;
        if (ui::begin_menu(IC_PALETTE "  Colour")) {
          ImU32 cc[10];
          for (int i = 0; i < 10; i++) cc[i] = ui::tint(i);
          if (int i = ui::swatches(cc, 10, FC.contains(f) && FC[f].is_number() ? FC[f].get<int>() : -1); i >= 0) FC[f] = i, a.save_config(), ImGui::CloseCurrentPopup();
          ui::end_menu();
        }
        ImGui::Separator();
        if (ui::menu_item(IC_TIMES "  Remove folder, keep its prompts")) del = f;
        ImGui::EndPopup();
      }
      ImGui::PopID();
    }
    if (!del.empty()) {
      for (auto& p : P)
        if (str(p, "folder") == del) p.erase("folder");
      FC.erase(del);
      a.save_config();
    }
    if (loose) {
      if (ui::row("none", "Not in a folder", {.icon = IC_INBOX, .col = dim, .sel = L.folder.empty()})) L.folder = "";
      drop_here("");
    }
    ImGui::EndChild();
    ImGui::SameLine(0, gap);
  }

  bool has = L.sel >= 0 && L.sel < (int)P.size();
  float rest = W - fw - (side ? gap : 0);
  bool both = rest > S(640);
  float dw = has ? (both ? std::max(S(330), rest * 0.52f) : rest) : 0;
  float lw = has ? (both ? rest - dw - gap : 0) : rest;

  if (lw > 0) {
    ImGui::BeginChild("##plist", ImVec2(lw, H));
    ui::vscroll_only();
    std::vector<int> show;
    for (int i = 0; i < (int)P.size(); i++) {
      std::string f = str(P[i], "folder");
      if (!L.filter.empty()) {
        if (!util::icontains(str(P[i], "name"), L.filter) && !util::icontains(f, L.filter) && !util::icontains(str(P[i], "text"), L.filter)) continue;
      } else if (L.folder == "+star") {
        if (!P[i].value("star", false)) continue;
      } else if (L.folder == "+recent") {
        if (P[i].value("used", 0.0) <= 0) continue;
      } else if (L.folder != "*" && f != L.folder) continue;
      show.push_back(i);
    }
    bool grouped = L.filter.empty() && L.folder == "*";
    if (L.folder == "+recent" && L.filter.empty())
      std::stable_sort(show.begin(), show.end(), [&](int x, int y) { return P[x].value("used", 0.0) > P[y].value("used", 0.0); });
    else
      std::stable_sort(show.begin(), show.end(), [&](int x, int y) {
        std::string fx = util::lower(str(P[x], "folder")), fy = util::lower(str(P[y], "folder"));
        if (grouped && fx != fy) return fx.empty() ? false : fy.empty() ? true : fx < fy;
        return P[x].value("star", false) > P[y].value("star", false);
      });
    float iw = ImGui::GetContentRegionAvail().x;
    if (!side && L.filter.empty()) {
      if (ui::chip("*", "All", L.folder == "*")) L.folder = "*";
      ui::chip_line("Starred");
      if (ui::chip("st", "Starred", L.folder == "+star", ui::tint(6))) L.folder = "+star";
      for (auto& f : folders) {
        ui::chip_line(f.c_str());
        if (ui::chip(f.c_str(), f.c_str(), L.folder == f, color(f))) L.folder = f;
      }
      ImGui::Dummy(ImVec2(0, S(4)));
    }
    if (show.empty()) {
      if (!L.filter.empty()) ui::empty(IC_SEARCH, "No prompt matches", "It looks in names, folders and the text itself.");
      else if (L.folder == "+star") ui::empty(IC_STAR, "No starred prompts yet", "Point at a prompt and click its star to keep it here.");
      else if (L.folder == "+recent") ui::empty(IC_HISTORY, "Nothing used yet", "Prompts you use from now on show up here, the last one first.");
      else ui::empty(IC_BOOKMARK, "No prompts here", "Use New prompt to write one.");
    }
    int cols = std::max(1, (int)((iw + S(10)) / S(290)));
    float cw = (iw - S(10) * (cols - 1)) / cols, ch = ts * 5.0f;
    int k = 0, jump = L.jump ? L.sel : -1;
    L.jump = false;
    std::string group = "\x01";
    for (int i : show) {
      std::string f = str(P[i], "folder"), name = str(P[i], "name");
      ImU32 c = color(f);
      if (grouped && f != group) {
        group = f, k = 0;
        ui::heading(f.empty() ? "Not in a folder" : f.c_str(), c, f.empty() ? IC_INBOX : folder_icon(f));
      }
      if (k++ % cols) ImGui::SameLine(0, S(10));
      ImGui::PushID(i);
      ImVec2 p = ImGui::GetCursorScreenPos(), q(p.x + cw, p.y + ch);
      ImGui::SetNextItemAllowOverlap();
      if (ImGui::InvisibleButton("card", ImVec2(cw, ch))) L.jump = L.sel != i, L.sel = i, L.del_at = 0;
      if (i == jump) ImGui::SetScrollHereY(0.3f);
      bool on = L.sel == i, hov = ImGui::IsMouseHoveringRect(p, q) && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
      if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) use(i);
      if (ImGui::BeginDragDropSource()) {
        ImGui::SetDragDropPayload("PROMPT", &i, sizeof i);
        ui::text((std::string(IC_BOOKMARK "  ") + name).c_str());
        ImGui::EndDragDropSource();
      }
      auto* dl = ImGui::GetWindowDrawList();
      dl->AddRectFilled(p, q, on ? mix(panel, c, 0.13f) : hov ? raised : panel, S(10));
      dl->AddRect(p, q, on ? alpha(c, 0.75f) : hov ? alpha(c, 0.45f) : border, S(10), 0, S(1));
      float tz = ts * 1.75f, ty = p.y + S(10);
      ui::tile_at(dl, ImVec2(p.x + S(10), ty), tz, folder_icon(f), c);
      bool star = P[i].value("star", false);
      float tx = p.x + S(10) + tz + S(10), tr = q.x - S(12) - (star || hov ? S(20) : 0);
      ui::dtext(dl, ImVec2(tx, ty + tz * 0.5f), name.empty() ? "Untitled" : name.c_str(), F.semi, ts * 0.93f, text, tr - tx);
      float y = ty + tz + S(6);
      for (auto& l : wrap_lines(util::trim(str(P[i], "text")), F.ui, ts * 0.79f, cw - S(24), 2)) {
        dl->AddText(F.ui, ts * 0.79f, ImVec2(p.x + S(12), y), dim, l.c_str());
        y += ts * 1.02f;
      }
      if (star || hov) {
        ImVec2 sp(q.x - S(32), ty - S(1));
        ImGui::SetCursorScreenPos(sp);
        if (ImGui::InvisibleButton("star", ImVec2(S(26), tz))) P[i]["star"] = !star, a.save_config();
        bool sh = ImGui::IsItemHovered();
        if (sh) ui::tooltip(star ? "Remove the star" : "Star it");
        ui::dtext(dl, ImVec2(sp.x + S(6), ty + tz * 0.5f), IC_STAR, F.ui, ts * 0.85f, star ? ui::tint(6) : sh ? text : faint);
        ImGui::SetCursorScreenPos(p);
        ImGui::Dummy(ImVec2(cw, ch));
      }
      ImGui::PopID();
    }
    ImGui::Dummy(ImVec2(0, S(20)));
    ImGui::EndChild();
    if (has) ImGui::SameLine(0, gap);
  }

  if (!has) return;
  int i = L.sel;
  std::string f = str(P[i], "folder"), t = str(P[i], "text"), name = str(P[i], "name");
  ImU32 c = color(f);
  ui::card_begin("##open", ImVec2(dw, H), panel);
  {
    float iw = ImGui::GetContentRegionAvail().x, fh = ImGui::GetFrameHeight();
    ui::tile(folder_icon(f), c, fh);
    ImGui::SameLine(0, S(8));
    ImGui::SetNextItemWidth(iw - fh * 3 - S(8) * 3);
    ImGui::PushFont(F.semi, ts * 1.02f);
    if (L.focus_name) ImGui::SetKeyboardFocusHere(), L.focus_name = false;
    if (ui::input_hint("##pn", "Name", &name, ImGuiInputTextFlags_AutoSelectAll)) P[i]["name"] = name, a.save_config();
    ImGui::PopFont();
    ImGui::SameLine(0, S(8));
    bool star = P[i].value("star", false);
    ImGui::PushStyleColor(ImGuiCol_Text, star ? ui::tint(6) : dim);
    if (ui::icon_button("st", IC_STAR, star ? "Remove the star" : "Star it", star)) P[i]["star"] = !star, a.save_config();
    ImGui::PopStyleColor();
    ImGui::SameLine(0, S(8));
    if (ui::icon_button("cl", IC_TIMES, "Close")) L.sel = -1;
    ImGui::Dummy(ImVec2(0, S(2)));

    ui::text("Folder", F.medium, ts * 0.85f, dim);
    ImGui::SameLine(0, S(10));
    ImGui::SetNextItemWidth(S(220));
    if (ImGui::BeginCombo("##fold", f.empty() ? "No folder" : f.c_str())) {
      if (ImGui::Selectable(IC_INBOX "  No folder", f.empty())) P[i].erase("folder"), a.save_config();
      for (auto& x : folders) {
        ImGui::PushStyleColor(ImGuiCol_Text, color(x));
        bool pick = ImGui::Selectable((std::string(folder_icon(x)) + "  " + x).c_str(), x == f);
        ImGui::PopStyleColor();
        if (pick) P[i]["folder"] = x, a.save_config();
      }
      ImGui::Separator();
      ImGui::SetNextItemWidth(S(200));
      if (ui::input_hint("##nf", IC_PLUS "  New folder, then Enter", &L.new_folder, ImGuiInputTextFlags_EnterReturnsTrue) &&
          !util::trim(L.new_folder).empty()) {
        P[i]["folder"] = util::trim(L.new_folder);
        L.new_folder.clear();
        a.save_config();
        ImGui::CloseCurrentPopup();
      }
      ImGui::EndCombo();
    }
    ImGui::Dummy(ImVec2(0, S(2)));
    float foot = fh + S(14) + ts * 1.5f;
    if (ImGui::InputTextMultiline("##pt", &t, ImVec2(-1, std::max(S(80), ImGui::GetContentRegionAvail().y - foot)), ImGuiInputTextFlags_WordWrap))
      P[i]["text"] = t, a.save_config();
    std::string blanks;
    for (size_t at = t.find("{{"); at != std::string::npos; at = t.find("{{", at + 2)) {
      size_t e = t.find("}}", at);
      if (e == std::string::npos) break;
      std::string b = util::trim(t.substr(at + 2, e - at - 2));
      if (blanks.find(b) == std::string::npos) blanks += (blanks.empty() ? "" : ", ") + b;
    }
    ui::text(("Asks you for: " + (blanks.empty() ? std::string("nothing") : blanks)).c_str(), F.ui, ts * 0.82f, blanks.empty() ? faint : c);
    ui::info("Write {{topic}} in the text for a blank. You fill it in each time you use the prompt.");
    ImGui::Dummy(ImVec2(0, S(2)));
    if (L.sel >= 0) {
      if (ui::button(IC_SEND "  Use in chat", ImVec2(S(150), 0), true, !util::trim(t).empty())) use(i);
      ImGui::SameLine();
      if (ui::button(IC_CLOCK "  Schedule")) {
        json& Q = a.store.cfg["schedules"];
        if (!Q.is_array()) Q = json::array();
        Q.push_back({{"prompt", t}, {"kind", "once"}, {"at", util::now() + 3600}, {"project", a.project}, {"enabled", true}});
        a.save_config();
        L.tab = 1;
      }
      bool sure = util::now() - L.del_at < 4;
      const char* dl_l = sure ? IC_TRASH_O "  Really delete" : IC_TRASH_O;
      float bw = ui::text_w(dl_l, F.medium, ts) + S(22), cp = ui::text_w(IC_COPY, F.medium, ts) + S(22);
      ImGui::SameLine(std::max(S(280), iw - bw - cp - S(6) + ImGui::GetStyle().WindowPadding.x));
      if (ui::button(IC_COPY "##dup")) {
        json n = P[i];
        n["name"] = name + " (copy)";
        n.erase("used");
        P.push_back(n);
        L.sel = (int)P.size() - 1, L.jump = true;
        a.save_config();
      }
      if (ImGui::IsItemHovered()) ui::tooltip("Make a copy");
      ImGui::SameLine(0, S(6));
      ImGui::PushStyleColor(ImGuiCol_Text, sure ? bad : dim);
      if (ImGui::Button((std::string(dl_l) + "##del").c_str())) {
        if (sure) P.erase(P.begin() + i), L.sel = -1, L.del_at = 0, a.save_config();
        else L.del_at = util::now();
      }
      ImGui::PopStyleColor();
      if (!sure && ImGui::IsItemHovered()) ui::tooltip("Delete this prompt");
    }
  }
  ui::card_end();
}

static void schedules_page(App& a, float W) {
  float ts = text_size();
  json& S2 = a.store.cfg["schedules"];
  if (!S2.is_array()) S2 = json::array();
  if (S2.empty()) {
    ui::empty(IC_CLOCK, "Nothing scheduled",
              "A scheduled prompt starts on its own while CCDesk is open: once at a time you pick, every day, or the moment an account's 5-hour limit resets.");
    return;
  }
  int del = -1;
  float w = std::min(W, S(860));
  for (int i = 0; i < (int)S2.size(); i++) {
    auto& j = S2[i];
    ImGui::PushID(i);
    ui::card_begin("##sc", ImVec2(w, 0), panel);
    float iw = ImGui::GetContentRegionAvail().x;
    const char* kinds[] = {"Once", "Every day", "When the limit resets"};
    const char* kv[] = {"once", "daily", "reset"};
    const char* icons[] = {IC_CLOCK, IC_CALENDAR, IC_REFRESH};
    int k = 0;
    for (int q = 0; q < 3; q++)
      if (str(j, "kind") == kv[q]) k = q;
    bool en = j.value("enabled", true);
    ui::tile(icons[k], en ? ui::tint(k == 0 ? 0 : k == 1 ? 3 : 1) : faint);
    ImGui::SameLine(0, S(10));
    if (ui::segmented("k", &k, kinds, 3, S(360))) {
      j["kind"] = kv[k];
      if (k == 0 && !j.contains("at")) j["at"] = util::now() + 3600;
      a.save_config();
    }
    ImGui::SameLine(0, S(12));
    if (k == 0 || k == 1) {
      double at = j.value("at", util::now());
      time_t tt = (time_t)at;
      struct tm lt;
      localtime_r(&tt, &lt);
      int hh = k == 0 ? lt.tm_hour : j.value("hour", 9), mm = k == 0 ? lt.tm_min : j.value("minute", 0);
      ui::text("at", F.ui, ts * 0.88f, dim);
      bool ch = false;
      ImGui::SameLine(0, S(8));
      ImGui::SetNextItemWidth(S(40));
      ch |= ImGui::InputInt("##h", &hh, 0, 0);
      ImGui::SameLine(0, S(4));
      ui::text(":", F.semi, ts);
      ImGui::SameLine(0, S(4));
      ImGui::SetNextItemWidth(S(40));
      ch |= ImGui::InputScalar("##m", ImGuiDataType_S32, &mm, nullptr, nullptr, "%02d");
      if (ch) {
        hh = std::clamp(hh, 0, 23), mm = std::clamp(mm, 0, 59);
        if (k == 0) {
          lt.tm_hour = hh, lt.tm_min = mm;
          double nt = (double)mktime(&lt);
          if (nt < util::now()) nt += 86400;
          j["at"] = nt;
        } else j["hour"] = hh, j["minute"] = mm;
        a.save_config();
      }
      if (k == 0) {
        ImGui::SameLine(0, S(8));
        ui::text(util::fmt_date(j.value("at", 0.0), "%A").c_str(), F.ui, ts * 0.85f, dim);
      }
    } else if (a.multi()) {
      int ac = std::clamp(j.value("account", 0), 0, (int)a.acc.list.size() - 1);
      ImGui::SetNextItemWidth(S(150));
      if (ImGui::BeginCombo("##acct", a.acc.list[ac].name.c_str())) {
        for (int q = 0; q < (int)a.acc.list.size(); q++)
          if (ImGui::Selectable(a.acc.list[q].name.c_str(), q == ac)) j["account"] = q, a.save_config();
        ImGui::EndCombo();
      }
    }
    float pad = ImGui::GetStyle().WindowPadding.x, fh = ImGui::GetFrameHeight();
    ImGui::SameLine(iw + pad - fh - ts * 2.4f - S(8));
    if (ui::toggle("en", &en)) j["enabled"] = en, a.save_config();
    if (ImGui::IsItemHovered()) ui::tooltip(en ? "On" : "Off");
    ImGui::SameLine(iw + pad - fh);
    if (ui::icon_button("del", IC_TRASH_O, "Delete")) del = i;
    std::string pr = str(j, "prompt");
    ImGui::Dummy(ImVec2(0, S(2)));
    if (ImGui::InputTextMultiline("##p", &pr, ImVec2(-1, S(74)), ImGuiInputTextFlags_WordWrap)) j["prompt"] = pr, a.save_config();
    if (pr.empty() && !ImGui::IsItemActive()) {
      ImVec2 r = ImGui::GetItemRectMin();
      ImGui::GetWindowDrawList()->AddText(F.ui, ts, ImVec2(r.x + S(10), r.y + S(6)), faint, "What should Claude do?");
    }
    std::string proj = j.value("project", a.project), sid = str(j, "session");
    ui::dot(a.project_color(proj));
    ImGui::SameLine(0, S(7));
    std::string where = sid.empty() ? "New chat in " + a.project_label(proj) : "Continues a chat in " + a.project_label(proj);
    if (j.value("last_run", 0.0) > 0) where += "  ·  last ran " + ago_text(j.value("last_run", 0.0));
    ui::text(where.c_str(), F.ui, ts * 0.82f, dim);
    if (a.cur() && sid != a.cur()->id) {
      ImGui::SameLine(0, S(8));
      if (ui::ghost_button("Use the open chat instead")) j["session"] = a.cur()->id, j["project"] = a.cur()->cwd, a.save_config();
    } else if (!sid.empty()) {
      ImGui::SameLine(0, S(8));
      if (ui::ghost_button("Use a new chat instead")) j.erase("session"), a.save_config();
    }
    ui::card_end();
    ImGui::Dummy(ImVec2(0, S(4)));
    ImGui::PopID();
  }
  if (del >= 0) S2.erase(S2.begin() + del), a.save_config();
}

static void notifications_page(App& a, float W) {
  if (a.notifications.empty()) {
    ui::empty(IC_BELL, "No notifications yet", "When Claude finishes, needs you, or a limit is close, it's listed here. The list starts over when CCDesk does.");
    return;
  }
  std::string day;
  for (int i = (int)a.notifications.size() - 1; i >= 0; i--) {
    auto& n = a.notifications[i];
    std::string d = util::fmt_date(n.t, "%A %b %d");
    if (d != day) ui::heading(d == util::fmt_date(util::now(), "%A %b %d") ? "Today" : d.c_str()), day = d;
    std::string l = util::lower(n.title + " " + n.body);
    bool lim = l.find("limit") != std::string::npos, need = l.find("need") != std::string::npos || l.find("allow") != std::string::npos,
         err = l.find("fail") != std::string::npos || l.find("error") != std::string::npos;
    Session* s = a.find(n.session);
    ImGui::PushID(i);
    if (ui::row("n", n.title.c_str(), {.icon = err ? IC_WARN : lim ? IC_GAUGE : need ? IC_HAND : IC_CHECK,
                                       .col = err ? bad : lim ? warn : need ? ui::tint(0) : ok, .card = true,
                                       .sub = n.body.empty() ? nullptr : n.body.c_str(), .right = util::fmt_clock(n.t).c_str(),
                                       .w = std::min(W, S(860))}) && s)
      a.select(s);
    if (s && ImGui::IsItemHovered()) ui::tooltip("Open this chat");
    ImGui::PopID();
  }
}

void App::draw_library(float w, float h) {
  seed_prompts();
  merge_queued_prompts();
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(22), S(16)));
  ImGui::BeginChild("##lib", ImVec2(w, h), ImGuiChildFlags_AlwaysUseWindowPadding);
  ui::vscroll_only();
  int& tab = L.tab;
  const char* tabs[] = {"Prompts", "Scheduled", "Notifications"};
  float W = ImGui::GetContentRegionAvail().x;
  ui::segmented("libt", &tab, tabs, 3, std::min(S(380), W * 0.5f));
  float bw = S(150), sw = std::min(S(300), W - std::min(S(380), W * 0.5f) - bw - S(30));
  if (tab == 0) {
    if (sw > S(90)) {
      ImGui::SameLine(ImGui::GetStyle().WindowPadding.x + W - bw - sw - S(8));
      ui::search_box("pf", "Find a prompt", &L.filter, sw);
    }
    ImGui::SameLine(ImGui::GetStyle().WindowPadding.x + W - bw);
    if (ui::button(IC_PLUS "  New prompt", ImVec2(bw, 0), true)) {
      json n = {{"name", "New prompt"}, {"text", ""}};
      if (!L.folder.empty() && L.folder != "*" && L.folder[0] != '+') n["folder"] = L.folder;
      store.cfg["prompts"].push_back(n);
      L.filter.clear();
      L.sel = (int)store.cfg["prompts"].size() - 1, L.jump = L.focus_name = true;
      save_config();
    }
  } else if (tab == 1) {
    ImGui::SameLine(ImGui::GetStyle().WindowPadding.x + W - S(210));
    if (ui::button(IC_PLUS "  New scheduled prompt", ImVec2(S(210), 0), true)) {
      json& q = store.cfg["schedules"];
      if (!q.is_array()) q = json::array();
      q.push_back({{"prompt", ""}, {"kind", "reset"}, {"account", acc.active}, {"project", project}, {"enabled", true}});
      save_config();
    }
  }
  ImGui::Dummy(ImVec2(0, S(8)));
  float H = ImGui::GetContentRegionAvail().y;
  if (tab == 0 && L.sel >= 0 && !ImGui::IsAnyItemActive() && ui::esc()) L.sel = -1;
  if (tab == 0) prompts_page(*this, W, H);
  else {
    ImGui::BeginChild("##body", ImVec2(W, H));
    ui::vscroll_only();
    if (tab == 1) schedules_page(*this, W);
    else notifications_page(*this, W);
    ImGui::EndChild();
  }
  ImGui::EndChild();
  ImGui::PopStyleVar();
}
