#include <algorithm>
#include <filesystem>
#include <map>
#include <set>

#include "plat.h"
#include "app.h"
#include "imgui_internal.h"
#include "imgui_stdlib.h"

using namespace theme;

namespace {
const char* kCols[] = {"To do", "In progress", "Done"};
const char* kColIcon[] = {IC_LIST, IC_BOLT, IC_CHECK_CIRCLE};
const int kColTint[] = {0, 1, 3};

struct Editor {
  bool open = false, focus_prompt = false;
  std::string id, title, prompt, project;
  int col = 0, wt = -1;
  bool has_chat = false;
} ed;

json undo_cards;
double undo_until = 0;
std::string undo_text, filter, show_card;
std::set<std::string> starting;

std::string str(const json& c, const char* k) {
  auto it = c.find(k);
  return it != c.end() && it->is_string() ? it->get<std::string>() : "";
}
int col_of(const json& c) {
  auto it = c.find("col");
  return it != c.end() && it->is_number() ? std::clamp(it->get<int>(), 0, 2) : 0;
}
}  // namespace

std::string ago_text(double t) {
  double a = util::now() - t;
  if (t <= 0) return "";
  if (a < 60) return "just now";
  if (a < 3600) return std::to_string((int)(a / 60)) + " min ago";
  if (a < 86400) return std::to_string((int)(a / 3600)) + " h ago";
  if (a < 7 * 86400) return std::to_string((int)(a / 86400)) + " d ago";
  return util::fmt_date(t, "%b %d");
}

std::vector<std::string> wrap_lines(std::string s, ImFont* f, float size, float w, int lines) {
  std::vector<std::string> out;
  s = util::ellipsize(util::trim(util::replace_all(util::replace_all(s, "\r", ""), "\n", " ")), 400);
  const char *p = s.c_str(), *end = p + s.size();
  while (p < end && (int)out.size() < lines) {
    const char* q = f->CalcWordWrapPosition(size, p, end, w);
    if (q <= p) q = p + std::max<size_t>(1, util::utf8_start(s, p - s.c_str() + 1) - (p - s.c_str()));
    if (q < end && (int)out.size() == lines - 1) {
      std::string l(p, q);
      while (!l.empty() && ui::text_w((l + "…").c_str(), f, size) > w) l.resize(util::utf8_len(l, l.size() - 1));
      out.push_back(util::trim(l) + "…");
      break;
    }
    out.push_back(std::string(p, q));
    for (p = q; p < end && *p == ' ';) p++;
  }
  return out;
}

json& App::board() {
  json& c = store.cfg;
  static bool checked = false;
  if (!checked || !c.contains("task_cards") || c.contains("board")) {
    checked = true;
    json out = json::array();
    std::set<std::string> ids;
    auto take = [&](json t) {
      if (!t.is_object()) return;
      std::string id = str(t, "id");
      if (id.empty() || !ids.insert(id).second) id = util::uuid4().substr(0, 8), ids.insert(id);
      t["id"] = id, t["col"] = col_of(t);
      out.push_back(std::move(t));
    };
    if (c.contains("task_cards") && c["task_cards"].is_array())
      for (auto& t : c["task_cards"]) take(t);
    if (c.contains("board") && c["board"].is_object())
      for (auto& [proj, cards] : c["board"].items()) {
        if (!cards.is_array()) continue;
        for (auto& o : cards) {
          if (!o.is_object()) continue;
          std::string t = str(o, "text"), line = util::trim(util::first_line(t, 80));
          take({{"project", proj}, {"title", line}, {"prompt", util::trim(t) == line ? "" : t}, {"col", col_of(o)}, {"sid", str(o, "sid")},
                {"cwd", proj}, {"at", 0}, {"wt", c.value("board_worktree", true)}});
        }
      }
    c.erase("board");
    c["task_cards"] = std::move(out);
  }
  return c["task_cards"];
}

json* App::board_card(const std::string& id) {
  for (auto& c : board())
    if (str(c, "id") == id) return &c;
  return nullptr;
}

json* App::board_card_of(const std::string& sid) {
  for (auto& c : board())
    if (!sid.empty() && str(c, "sid") == sid) return &c;
  return nullptr;
}

std::string App::board_add(const std::string& proj, const std::string& title, const std::string& prompt, bool wt) {
  std::string t = util::trim(title), p = util::trim(prompt), id = util::uuid4().substr(0, 8);
  if (t.empty()) t = util::first_line(p, 60);
  if (t.empty()) return "";
  board().push_back({{"id", id}, {"project", proj}, {"title", t}, {"prompt", p}, {"col", 0}, {"at", util::now()}, {"wt", wt}, {"sid", ""}, {"cwd", ""}});
  save_config();
  return id;
}

void App::board_move(const std::string& id, int col, std::string before) {
  json& B = board();
  auto at = [&](const std::string& x) {
    for (int i = 0; i < (int)B.size(); i++)
      if (str(B[i], "id") == x) return i;
    return -1;
  };
  int i = at(id);
  if (i < 0 || before == id) return;
  if (before == "top") {
    before.clear();
    for (auto& c : B)
      if (col_of(c) == col && str(c, "id") != id) {
        before = str(c, "id");
        break;
      }
  }
  json card = B[i];
  if (col_of(card) != col) card["at"] = util::now();
  card["col"] = std::clamp(col, 0, 2);
  B.erase(i);
  int to = before.empty() ? -1 : at(before);
  B.insert(to < 0 ? B.end() : B.begin() + to, std::move(card));
  save_config();
}

void App::pump_board_inbox() {
  static double next = 0;
  if (util::now() < next) return;
  next = util::now() + 0.5;
  std::string dir = util::home() + "/.config/ccdesk/board-inbox";
  if (!util::is_dir(dir)) return;
  auto files = util::list_dir(dir);
  std::sort(files.begin(), files.end());
  int added = 0, changed = 0;
  std::vector<std::string> gone;
  std::string one;
  for (auto& f : files) {
    if (!util::ends_with(f, ".json")) continue;
    std::string path = dir + "/" + f;
    auto in = util::read_json(path);
    if (!in || !(in->is_object() || in->is_array())) {  // may still be being written
      if (util::now() - util::mtime(path) < 5) continue;
      std::error_code ec;
      std::filesystem::rename(path, path + ".bad", ec);
      if (ec) std::filesystem::remove(path, ec);
      toast("Couldn't read a file with new tasks: " + util::tilde(path) + ".bad", warn);
      continue;
    }
    std::error_code ec;
    if (!std::filesystem::remove(path, ec) || ec) continue;  // can't be removed: it would be added again every time
    json list = in->is_array() ? *in : json::array({*in});
    for (auto& t : list) {
      if (!t.is_object()) continue;
      std::string id = str(t, "id"), proj = str(t, "project");
      if (!proj.empty()) proj = plat::norm(util::expand(proj));
      while (proj.size() > 1 && proj.back() == '/') proj.pop_back();
      json* c = id.empty() ? nullptr : board_card(id);
      if (c && t.contains("delete") && t["delete"] == true) {
        gone.push_back(id);
        continue;
      }
      if (!id.empty() && !c) continue;  // deleted meanwhile: don't bring it back
      if (!c) {
        id = board_add(proj.empty() ? project : proj, str(t, "title"), str(t, "prompt"), false);
        if (id.empty()) continue;
        c = board_card(id), added++, one = str(*c, "title"), show_card = id;
      } else {
        changed++, one = str(*c, "title");
        if (!util::trim(str(t, "title")).empty()) (*c)["title"] = one = util::trim(str(t, "title"));
        if (t.contains("prompt") && t["prompt"].is_string()) (*c)["prompt"] = util::trim(str(t, "prompt"));
        if (!proj.empty()) (*c)["project"] = proj;
      }
      if (t.contains("wt") && t["wt"].is_boolean()) (*c)["wt"] = t["wt"];
      if (t.contains("col") && t["col"].is_number() && col_of(t) != col_of(*c)) board_move(id, col_of(t), "");
    }
  }
  if (!gone.empty()) board_delete(gone);
  if (!added && !changed && gone.empty()) return;
  save_config();
  std::string what;
  auto say = [&](int n, const char* did) {
    if (n) what += (what.empty() ? "" : ", ") + std::to_string(n) + " " + did;
  };
  say(added, "added"), say(changed, "changed"), say((int)gone.size(), "deleted");
  toast("Task board: " + (added + changed == 1 && gone.empty() ? (added ? "added \"" : "changed \"") + util::ellipsize(one, 50) + "\"" : what), ok);
}

void App::board_follow(const std::string& from, Session* to) {
  if (!to || from.empty()) return;
  for (auto& c : board())
    if (str(c, "sid") == from) c["sid"] = to->id, c["cwd"] = to->cwd;
}

void App::board_open(const std::string& id) {
  json* c = board_card(id);
  if (!c) return;
  std::string sid = str(*c, "sid"), dir = str(*c, "cwd").empty() ? str(*c, "project") : str(*c, "cwd");
  if (Session* s = find(sid)) {
    select(s);
    return;
  }
  for (auto& si : store.sessions_for(dir))
    if (si.id == sid) {
      open_session(si);
      return;
    }
  toast("That chat isn't on this computer any more.", warn);
  (*c)["sid"] = "";
  save_config();
}

void App::board_start(const std::string& id) {
  json* c = board_card(id);
  if (!c || starting.count(id)) return;
  std::string proj = str(*c, "project"), title = str(*c, "title"), prompt = str(*c, "prompt");
  bool wt = c->value("wt", false);
  if (!util::is_dir(proj)) {
    toast("This task's folder is gone: " + util::tilde(proj), bad);
    return;
  }
  if (prompt.empty()) prompt = title;
  board_move(id, 1, "top");
  starting.insert(id);
  auto begun = [this, id, title](Session* s) {
    starting.erase(id);
    if (json* k = board_card(id); k && s) (*k)["sid"] = s->id, (*k)["cwd"] = s->cwd;
    save_config();
    if (s) toast("Started: " + util::ellipsize(title, 50), ok);
  };
  auto here = [this, id, proj, title, prompt, begun] {
    next_name = title, next_behind = true, next_card = id;
    begun(new_session(proj, prompt));
  };
  if (!wt) {
    here();
    return;
  }
  run_cmd({"git", "rev-parse", "--show-toplevel"}, proj, [=, this](int code, const std::string& out, const std::string&) {
    if (code != 0) {
      here();
      return;
    }
    git_info[proj].root = util::trim(out);
    std::string name;
    for (char ch : util::lower(title)) {
      bool good = (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9');
      if (good) name += ch;
      else if (!name.empty() && name.back() != '-') name += '-';
      if (name.size() >= 28) break;
    }
    if (name.empty() || name.back() != '-') name += '-';
    new_worktree_session(proj, name + id.substr(0, 4) + util::fmt_date(util::now(), "-%H%M%S"), prompt, begun, title, [this, id] {
      starting.erase(id);
      board_move(id, 0, "top");
    }, id);
  });
}

void App::board_delete(const std::vector<std::string>& ids) {
  json& B = board();
  json keep = json::array();
  std::string first;
  for (auto& c : B) {
    if (std::find(ids.begin(), ids.end(), str(c, "id")) == ids.end()) keep.push_back(c);
    else if (first.empty()) first = str(c, "title");
  }
  if (keep.size() == B.size()) return;
  undo_text = ids.size() == 1 ? "Deleted \"" + util::ellipsize(first, 32) + "\"" : "Deleted " + std::to_string(B.size() - keep.size()) + " tasks";
  undo_cards = B, undo_until = util::now() + 15;
  B = std::move(keep);
  save_config();
}

bool App::board_undo() {
  if (!undo_cards.is_array() || util::now() > undo_until) return false;
  json& B = board();
  json now = B;
  B = undo_cards;
  for (auto& c : now) {
    bool there = false;
    for (auto& o : B)
      if (str(o, "id") == str(c, "id")) o = c, there = true;
    if (!there) B.push_back(c);
  }
  undo_cards = json(), undo_until = 0;
  save_config();
  return true;
}

std::string App::project_label(const std::string& path) {
  if (auto pm = store.cfg.find("project_meta"); pm != store.cfg.end() && pm->is_object())
    if (auto m = pm->find(path); m != pm->end() && m->is_object())
      if (std::string n = str(*m, "name"); !n.empty()) return n;
  if (path == util::home()) return "Home";
  std::string n = util::basename(path);
  for (auto& p : store.projects)
    if (p.path != path && util::basename(p.path) == n) return util::basename(util::dirname(path)) + "/" + n;
  return n;
}

ImU32 App::project_color(const std::string& path) {
  const ImU32 cs[] = {ui::tint(1), ui::tint(0), ui::tint(3), ui::tint(6), ui::tint(2), ui::tint(7)};
  if (auto pm = store.cfg.find("project_meta"); pm != store.cfg.end() && pm->is_object())
    if (auto m = pm->find(path); m != pm->end() && m->is_object()) {
      if (int c = m->value("tint", -1); c >= 0) return ui::tint(c);
      if (int c = m->value("color", -1); c >= 0) return cs[c % 6];
    }
  if (path.empty()) return faint;
  json& t = store.cfg["project_tints"];
  if (!t.is_object()) t = json::object();
  if (auto it = t.find(path); it != t.end() && it->is_number_integer()) return ui::tint(it->get<int>());
  bool listed = false;
  for (auto& p : store.projects) listed |= p.path == path;
  if (!listed) return ui::tint_for(path);
  std::vector<const ProjectInfo*> l;
  for (auto& p : store.projects)
    if (!t.contains(p.path)) l.push_back(&p);
  std::stable_sort(l.begin(), l.end(), [](auto* a, auto* b) { return a->last_used > b->last_used; });
  int used[10] = {};
  for (auto& [k, v] : t.items())
    if (v.is_number_integer()) used[((v.get<int>() % 10) + 10) % 10]++;
  for (auto* p : l) {
    int best = 0;
    for (int i = 1; i < 10; i++)
      if (used[i] < used[best]) best = i;
    used[best]++, t[p->path] = best;
  }
  save_config();
  return ui::tint(t[path].get<int>());
}

void App::board_edit(const std::string& id, const std::string& proj) {
  ed = Editor();
  ed.open = true, ed.id = id, ed.project = proj;
  if (json* c = id.empty() ? nullptr : board_card(id)) {
    ed.title = str(*c, "title"), ed.prompt = str(*c, "prompt"), ed.project = str(*c, "project"), ed.col = col_of(*c);
    ed.wt = c->value("wt", false), ed.has_chat = !str(*c, "sid").empty();
  }
}

static void draw_editor(App& a, const std::vector<std::string>& projects) {
  float ts = text_size();
  if (ed.open) ImGui::OpenPopup("##task");
  bool first = ed.open;
  ed.open = false;
  ImGui::SetNextWindowSize(ImVec2(std::min(S(640), ImGui::GetMainViewport()->Size.x - S(40)), 0));
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(22), S(18)));
  if (ImGui::BeginPopupModal("##task", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoTitleBar)) {
    ui::dialog_head(ed.id.empty() ? IC_PLUS : IC_PENCIL, ui::tint(1), ed.id.empty() ? "New task" : "Edit task");
    ui::text("Title", F.medium, ts * 0.85f, dim);
    ImGui::SetNextItemWidth(-1);
    if (first) ImGui::SetKeyboardFocusHere();
    if (ui::input_hint("##title", "What it's about, in a few words", &ed.title, ImGuiInputTextFlags_EnterReturnsTrue)) ed.focus_prompt = true;
    ui::text("Prompt", F.medium, ts * 0.85f, dim);
    ui::info("What Claude is told when you press Start. Leave it empty to send the title.");
    if (ed.focus_prompt) ImGui::SetKeyboardFocusHere(), ed.focus_prompt = false;
    ui::input_area("##prompt", "Everything Claude needs to know to do it", &ed.prompt, ImVec2(-1, ts * 11));
    ui::text("Project", F.medium, ts * 0.85f, dim);
    ImGui::SetNextItemWidth(-1);
    ImGui::BeginDisabled(ed.has_chat);
    if (ImGui::BeginCombo("##proj", (a.project_label(ed.project) + "   " + util::tilde(ed.project)).c_str(), ImGuiComboFlags_HeightLarge)) {
      for (auto& p : projects)
        if (ImGui::Selectable((a.project_label(p) + "   " + util::tilde(p)).c_str(), p == ed.project)) ed.project = p;
      ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    if (ed.has_chat && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ui::tooltip("Its chat runs in this project. Duplicate the task to do it somewhere else.");
    bool known = util::is_dir(ed.project);
    if (known && a.git_info[ed.project].checked == 0 && !a.git_info[ed.project].loading) a.refresh_git(ed.project);
    auto& gi = a.git_info[ed.project];
    bool wt = ed.wt >= 0 ? ed.wt == 1 : gi.is_repo && gi.files.empty() && a.store.cfg.value("board_worktree", true);
    if (gi.is_repo) {
      if (ui::toggle("wt", &wt)) ed.wt = wt;
      ImGui::SameLine(0, S(10));
      ImGui::AlignTextToFramePadding();
      ui::text("Work in a separate copy of the repo", F.ui, ts * 0.92f);
      ui::info("Its own folder and branch (a git worktree), so it can't get in the way of other chats. Merge it back from the chat's Changes tab.");
      if (wt && !gi.files.empty()) {
        ImGui::PushTextWrapPos(0);
        ui::text((IC_WARN "  The copy starts from the last commit, so it won't have the " + std::to_string(gi.files.size()) +
                  (gi.files.size() == 1 ? " changed file" : " changed files") + " you haven't committed.").c_str(), F.ui, ts * 0.8f, warn);
        ImGui::PopTextWrapPos();
      }
    }
    ImGui::Dummy(ImVec2(0, S(8)));
    bool good = !util::trim(ed.title).empty() || !util::trim(ed.prompt).empty(), start = false, save = false;
    bool ctrl_enter = ImGui::GetIO().KeyCtrl && (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false));
    save = ui::button(ed.id.empty() ? IC_PLUS "  Add task" : IC_CHECK "  Save", ImVec2(0, 0), true, good) || (ctrl_enter && good);
    if (ImGui::IsItemHovered()) ui::tooltip("Ctrl+Enter");
    if (ed.col == 0) {
      ImGui::SameLine();
      start = ui::button(ed.id.empty() ? IC_PLAY "  Add and start" : IC_PLAY "  Save and start", ImVec2(0, 0), false, good && known);
    }
    ImGui::SameLine();
    if (ui::ghost_button("Cancel") || ui::esc()) ImGui::CloseCurrentPopup();
    if ((save || start) && good) {
      std::string id = ed.id;
      if (json* c = id.empty() ? nullptr : a.board_card(id)) {
        std::string t = util::trim(ed.title), p = util::trim(ed.prompt);
        (*c)["title"] = t.empty() ? util::first_line(p, 60) : t, (*c)["prompt"] = p, (*c)["project"] = ed.project, (*c)["wt"] = wt;
        a.save_config();
      } else {
        id = show_card = a.board_add(ed.project, ed.title, ed.prompt, wt);
        a.store.cfg["board_last"] = ed.project;
        filter.clear();
      }
      if (start) a.board_start(id);
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
  }
  ImGui::PopStyleVar();
}

std::pair<std::string, ImU32> App::board_status(const json& c) {
  if (starting.count(str(c, "id"))) return {IC_SPINNER "  starting", dim};
  std::string sid = str(c, "sid");
  if (sid.empty()) return {"", 0};
  Session* s = find(sid);
  if (!s) return {col_of(c) == 1 ? "chat closed" : "", faint};
  if (!s->perms.empty()) return {IC_WARN "  needs you", accent};
  if (s->busy) return {IC_SPINNER "  working", dim};
  if (s->limited_until > util::now()) return {IC_CLOCK "  waiting for the limit, " + util::fmt_clock(s->limited_until), warn};
  if (col_of(c) == 2) return {"", 0};
  if (s->unread) return {IC_CHECK "  finished, have a look", ok};
  return {"waiting for your message", faint};
}

void App::draw_board(float W, float H) {
  float ts = text_size();
  ImGui::BeginChild("##board", ImVec2(W, H), ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  json& B = board();

  std::vector<std::string> projects;
  for (auto& p : store.projects)
    if (p.exists) projects.push_back(p.path);
  for (auto& c : B)
    if (std::string p = str(c, "project"); !p.empty() && std::find(projects.begin(), projects.end(), p) == projects.end()) projects.push_back(p);
  std::map<std::string, std::string> labels;
  for (auto& p : projects) labels[p] = project_label(p);
  auto label = [&](const std::string& p) -> const std::string& { return labels.try_emplace(p, p.empty() ? "" : "?").first->second; };
  std::sort(projects.begin(), projects.end(), [&](auto& a, auto& b) { return util::lower(labels[a]) < util::lower(labels[b]); });
  std::string tab = store.cfg.value("board_tab", std::string());
  if (!tab.empty() && std::find(projects.begin(), projects.end(), tab) == projects.end()) tab.clear();

  std::function<void()> act;
  auto new_task = [&] {
    std::string p = !tab.empty() ? tab : store.cfg.value("board_last", std::string());
    if (std::find(projects.begin(), projects.end(), p) == projects.end()) p = projects.empty() ? util::home() : projects[0];
    board_edit("", p);
  };
  if (ui::button(IC_PLUS "  New task", ImVec2(0, 0), true)) act = new_task;
  ImGui::SameLine();
  ui::search_box("find", "Find a task", &filter, std::min(S(320), ImGui::GetContentRegionAvail().x));
  if (util::now() < undo_until) {
    ImGui::SameLine(0, S(16));
    ImGui::AlignTextToFramePadding();
    ui::text(undo_text.c_str(), F.ui, ts * 0.85f, dim);
    ImGui::SameLine();
    if (ui::ghost_button(IC_UNDO "  Undo")) act = [this] { board_undo(); };
  }
  ImGui::Dummy(ImVec2(0, S(2)));

  {
    auto* dl = ImGui::GetWindowDrawList();
    float x0 = ImGui::GetCursorScreenPos().x, y = ImGui::GetCursorScreenPos().y, x = x0, right = x0 + ImGui::GetContentRegionAvail().x, h = ts * 2.0f, fs = ts * 0.86f;
    for (int i = -1; i < (int)projects.size(); i++) {
      std::string path = i < 0 ? "" : projects[i], name = i < 0 ? "All" : util::ellipsize(label(path), 28);
      ImU32 pc = i < 0 ? 0 : project_color(path);
      bool dot = i >= 0 && pc != faint;
      float w = ui::text_w(name.c_str(), F.medium, fs) + S(28) + (dot ? S(14) : 0);
      if (x > x0 && x + w > right) x = x0, y += h + S(6);
      ImGui::SetCursorScreenPos(ImVec2(x, y));
      ImGui::PushID(path.c_str());
      if (ImGui::InvisibleButton("tab", ImVec2(w, h))) act = [this, path] { store.cfg["board_tab"] = path, save_config(); };
      bool hov = ImGui::IsItemHovered(), on = path == tab;
      if (hov && i >= 0) ui::tooltip(util::tilde(path).c_str());
      ImGui::PopID();
      ImVec2 q(x + w, y + h);
      ImU32 c0 = dot ? pc : accent;
      dl->AddRectFilled(ImVec2(x, y), q, on ? alpha(c0, 0.2f) : hov ? hover : raised, h * 0.5f);
      if (on) dl->AddRect(ImVec2(x, y), q, alpha(c0, 0.6f), h * 0.5f, 0, S(1));
      if (dot) dl->AddCircleFilled(ImVec2(x + S(17), y + h * 0.5f), S(4), pc);
      dl->AddText(F.medium, fs, ImVec2(x + S(14) + (dot ? S(14) : 0), y + (h - fs) * 0.5f), on ? text : dim, name.c_str());
      x += w + S(6);
    }
    ImGui::SetCursorScreenPos(ImVec2(x0, y));
    ImGui::Dummy(ImVec2(1, h + S(4)));
  }

  float gap = S(12), cw = (ImGui::GetContentRegionAvail().x - 2 * gap) / 3, ch = ImGui::GetContentRegionAvail().y;
  std::string find_text = util::trim(filter);
  for (int c = 0; c < 3; c++) {
    if (c) ImGui::SameLine(0, gap);
    ImGui::PushID(c);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, panel);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, S(12));
    ImGui::BeginChild("##col", ImVec2(cw, ch), ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    std::vector<json*> cards;
    for (auto& k : B) {
      if (col_of(k) != c || (!tab.empty() && str(k, "project") != tab)) continue;
      if (!find_text.empty() && !util::icontains(str(k, "title"), find_text) && !util::icontains(str(k, "prompt"), find_text) &&
          !util::icontains(label(str(k, "project")), find_text))
        continue;
      cards.push_back(&k);
    }
    {
      float t = ImGui::GetFrameHeight();
      ImVec2 p = ImGui::GetCursorScreenPos();
      auto* dl = ImGui::GetWindowDrawList();
      ui::tile_at(dl, p, t, kColIcon[c], ui::tint(kColTint[c]));
      ui::dtext(dl, ImVec2(p.x + t + S(10), p.y + t * 0.5f), kCols[c], F.semi, ts * 0.98f, text);
      ImGui::Dummy(ImVec2(t + S(10) + ui::text_w(kCols[c], F.semi, ts * 0.98f), t));
    }
    if (c == 2 && !cards.empty()) {
      const char* l = IC_TRASH "  Clear";
      ImGui::SameLine(std::max(S(80), ImGui::GetWindowWidth() - ui::text_w(l, F.ui, ts) - S(34)));
      if (ui::ghost_button(l)) {
        std::vector<std::string> ids;
        for (auto* k : cards) ids.push_back(str(*k, "id"));
        act = [this, ids] { board_delete(ids); };
      }
      if (ImGui::IsItemHovered()) ui::tooltip(tab.empty() && find_text.empty() ? "Delete every done task" : "Delete the done tasks shown here");
    }
    ImGui::BeginChild("##list", ImVec2(0, 0));
    ui::vscroll_only();
    ImRect area(ImGui::GetWindowPos(), ImVec2(ImGui::GetWindowPos().x + ImGui::GetWindowWidth(), ImGui::GetWindowPos().y + ImGui::GetWindowHeight()));
    float w = ImGui::GetContentRegionAvail().x, pad = S(12), iw = w - 2 * pad;
    std::vector<std::pair<std::string, ImVec2>> spots;
    if (cards.empty()) {
      static const char* none[] = {"Nothing to do", "Nothing running", "Nothing done yet"};
      static const char* hint[] = {"Add a task with New task.", "Press Start on a task, or drag one here.", "Finished tasks collect here."};
      if (find_text.empty()) ui::empty(kColIcon[c], none[c], hint[c], ui::tint(kColTint[c]));
      else ui::empty(IC_SEARCH, "No match", nullptr, dim);
    }
    for (json* k : cards) {
      std::string id = str(*k, "id"), sid = str(*k, "sid"), proj = str(*k, "project");
      auto title = wrap_lines(str(*k, "title"), F.medium, ts * 0.92f, iw, 3);
      auto prompt = wrap_lines(str(*k, "prompt"), F.ui, ts * 0.8f, iw, 2);
      auto [st, sc] = board_status(*k);
      std::string when = c ? ago_text(k->value("at", 0.0)) : "";
      float lt = ts * 1.22f, lp = ts * 1.1f, ls = ts * 1.15f, fh = ts * 1.75f;
      float h = pad + (tab.empty() ? ls + S(4) : 0) + title.size() * lt + (prompt.empty() ? 0 : S(3) + prompt.size() * lp) +
                (st.empty() && when.empty() ? 0 : S(5) + ls) + S(6) + fh + S(7);
      ImVec2 p = ImGui::GetCursorScreenPos();
      spots.push_back({id, ImVec2(p.y, p.y + h)});
      if (const ImGuiPayload* pl = ImGui::GetDragDropPayload(); show_card != id && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel) && !pl &&
          (p.y > area.Max.y + S(60) || p.y + h < area.Min.y - S(60))) {
        ImGui::Dummy(ImVec2(w, h));
        ImGui::Dummy(ImVec2(w, S(2)));
        continue;
      }
      ImGui::PushID(id.c_str());
      ImGui::SetNextItemAllowOverlap();
      if (ImGui::InvisibleButton("card", ImVec2(w, h))) act = [this, id] { board_edit(id, ""); };
      if (show_card == id) ImGui::SetScrollHereY(0.5f), show_card.clear();
      bool dragged = false;
      if (ImGui::BeginDragDropSource()) {
        ImGui::SetDragDropPayload("TASK", id.c_str(), id.size() + 1);
        ui::text(util::ellipsize(str(*k, "title"), 40).c_str(), F.medium, ts * 0.88f);
        ImGui::EndDragDropSource();
        dragged = true;
      }
      if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) ImGui::OpenPopup("##more");
      ImVec2 after = ImGui::GetCursorScreenPos();
      auto* dl = ImGui::GetWindowDrawList();
      bool hov = !dragged && ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(p, ImVec2(p.x + w, p.y + h)), needs = sc == accent && !st.empty();
      dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), dragged ? alpha(raised, 0.4f) : hov ? mix(raised, hover, 0.5f) : raised, S(10));
      if (needs || hov) dl->AddRect(p, ImVec2(p.x + w, p.y + h), needs ? accent : border, S(10), 0, S(needs ? 1.5f : 1.0f));
      float x = p.x + pad, y = p.y + pad;
      if (tab.empty()) {
        ImU32 pc = project_color(proj);
        std::string pl = ui::fit(label(proj).c_str(), F.medium, ts * 0.76f, iw - S(28));
        float lw = ui::text_w(pl.c_str(), F.medium, ts * 0.76f), lh = ls + S(2), ly = y - S(4);
        dl->AddRectFilled(ImVec2(x - S(2), ly), ImVec2(x + lw + S(24), ly + lh), alpha(pc, 0.14f), lh * 0.5f);
        dl->AddCircleFilled(ImVec2(x + S(8), ly + lh * 0.5f), S(3.5f), pc);
        ui::dtext(dl, ImVec2(x + S(16), ly + lh * 0.5f), pl.c_str(), F.medium, ts * 0.76f, mix(pc, text, 0.35f));
        y += ls + S(4);
      }
      for (auto& l : title) dl->AddText(F.medium, ts * 0.92f, ImVec2(x, y), c == 2 ? mix(text, dim, 0.5f) : text, l.c_str()), y += lt;
      if (!prompt.empty()) y += S(3);
      for (auto& l : prompt) dl->AddText(F.ui, ts * 0.8f, ImVec2(x, y), faint, l.c_str()), y += lp;
      if (!st.empty() || !when.empty()) {
        y += S(5);
        float tw = when.empty() ? 0 : ui::text_w(when.c_str(), F.ui, ts * 0.76f);
        dl->PushClipRect(ImVec2(x, y), ImVec2(x + iw - (tw > 0 ? tw + S(8) : 0), y + ls), true);
        dl->AddText(F.ui, ts * 0.8f, ImVec2(x, y), sc ? sc : dim, st.c_str());
        dl->PopClipRect();
        if (tw > 0) dl->AddText(F.ui, ts * 0.76f, ImVec2(st.empty() ? x : x + iw - tw, y + ts * 0.02f), faint, when.c_str());
      }
      float by = p.y + h - fh - S(7), bx = p.x + S(4), ib = ts * 0.82f, id_w = ib * 2.0f;
      auto btn = [&](const char* label, ImU32 col) {
        float bw = ui::text_w(label, F.medium, ts * 0.85f) + S(18);
        if (bx + bw > p.x + w - S(6) - 3 * id_w) return false;
        ImGui::SetCursorScreenPos(ImVec2(bx, by));
        ImGui::PushID(label);
        bool r = ImGui::InvisibleButton("b", ImVec2(bw, fh)), bh = ImGui::IsItemHovered();
        ImGui::PopID();
        if (bh) dl->AddRectFilled(ImVec2(bx, by), ImVec2(bx + bw, by + fh), hover, S(7));
        dl->AddText(F.medium, ts * 0.85f, ImVec2(bx + S(9), by + (fh - ts * 0.85f) * 0.5f), bh ? text : col, label);
        bx += bw + S(2);
        return r;
      };
      bool busy_start = starting.count(id);
      if ((c == 0 || (c == 1 && sid.empty())) && !busy_start && btn(IC_PLAY "  Start", accent)) act = [this, id] { board_start(id); };
      if (!sid.empty() && btn(IC_COMMENTS "  Open chat", dim)) act = [this, id] { board_open(id); };
      bx = p.x + w - S(6) - (c == 1 ? 3 : 2) * id_w;
      float iy = by + (fh - id_w) * 0.5f;
      if (c > 0) {
        ImGui::SetCursorScreenPos(ImVec2(bx, iy));
        if (ui::icon_button("back", IC_CHEV_LEFT, (std::string("Back to ") + kCols[c - 1]).c_str(), false, ib)) act = [this, id, c] { board_move(id, c - 1, "top"); };
        bx += id_w;
      }
      if (c < 2) {
        ImGui::SetCursorScreenPos(ImVec2(bx, iy));
        if (ui::icon_button("fwd", IC_CHEV_RIGHT, c ? "Move to Done" : "Move to In progress (Start also opens a chat)", false, ib))
          act = [this, id, c] { board_move(id, c + 1, "top"); };
        bx += id_w;
      }
      ImGui::SetCursorScreenPos(ImVec2(bx, iy));
      if (ui::icon_button("more", IC_ELLIPSIS, "More", false, ib)) ImGui::OpenPopup("##more");
      ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(10), S(8)));
      if (ImGui::BeginPopup("##more")) {
        if (ui::menu_item(IC_PENCIL "  Edit")) act = [this, id] { board_edit(id, ""); };
        if (!busy_start && ui::menu_item(sid.empty() ? IC_PLAY "  Start" : IC_PLAY "  Start again in a new chat")) act = [this, id] { board_start(id); };
        if (!sid.empty() && ui::menu_item(IC_COMMENTS "  Open chat")) act = [this, id] { board_open(id); };
        ImGui::Separator();
        for (int t = 0; t < 3; t++)
          if (t != c && ui::menu_item(((t < c ? IC_CHEV_LEFT "  Back to " : IC_CHEV_RIGHT "  Move to ") + std::string(kCols[t])).c_str()))
            act = [this, id, t] { board_move(id, t, "top"); };
        ImGui::Separator();
        if (ui::menu_item(IC_COPY "  Duplicate")) {
          json copy = *k;
          act = [this, copy] { show_card = board_add(str(copy, "project"), str(copy, "title"), str(copy, "prompt"), copy.value("wt", false)); };
        }
        if (ui::menu_item(IC_TRASH "  Delete")) act = [this, id] { board_delete({id}); };
        ImGui::EndPopup();
      }
      ImGui::PopStyleVar();
      ImGui::SetCursorScreenPos(ImVec2(p.x, after.y));
      ImGui::Dummy(ImVec2(w, S(2)));
      ImGui::PopID();
    }
    if (ImGui::BeginDragDropTargetCustom(area, ImGui::GetID("##drop"))) {
      if (auto* pl = ImGui::AcceptDragDropPayload("TASK", ImGuiDragDropFlags_AcceptBeforeDelivery | ImGuiDragDropFlags_AcceptNoDrawDefaultRect)) {
        std::string id((const char*)pl->Data), before;
        float my = ImGui::GetIO().MousePos.y, ly = area.Min.y + S(3);
        for (auto& [k, s] : spots) {
          if (my < (s.x + s.y) * 0.5f) {
            before = k, ly = s.x - S(4);
            break;
          }
          ly = s.y + S(4);
        }
        ImGui::GetWindowDrawList()->AddLine(ImVec2(area.Min.x, ly), ImVec2(area.Min.x + w, ly), accent, S(2.5f));
        if (pl->IsDelivery()) act = [this, id, c, before] { board_move(id, c, before); };
      }
      ImGui::EndDragDropTarget();
    }
    ImGui::EndChild();
    ImGui::EndChild();
    ImGui::PopID();
  }
  if (act) act();
  draw_editor(*this, projects);
  ImGui::EndChild();
}
