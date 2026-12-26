#include <algorithm>
#include <atomic>
#include <fstream>
#include <mutex>
#include <thread>

#include "app.h"
#include "imgui_internal.h"
#include "imgui_stdlib.h"
#include "util.h"

using namespace theme;
void wake_ui();
std::string ago_text(double t);
void find_in_chat(const Session* s, const std::string& q, double ts);

namespace {
struct Line {
  std::string text;
  bool you = false;
  double ts = 0;
};
struct Group {
  SessionInfo si;
  std::vector<Line> lines;
  int total = 0;
};
constexpr int kKeep = 30;

struct SearchState {
  std::mutex mu;
  std::vector<Group> groups;
  std::atomic<bool> running{false}, cancel{false};
  std::atomic<int> scanned{0};
  int files = 0;
  std::thread th;
  std::string query;
  std::vector<std::string> words;
  void stop() {
    cancel = true;
    if (th.joinable()) th.join();
    cancel = false;
  }
  ~SearchState() { stop(); }
} G;

std::string one_line(const std::string& s) {
  std::string o;
  for (char c : s) {
    if (c == '\n' || c == '\t' || c == '\r') c = ' ';
    if (c == ' ' && !o.empty() && o.back() == ' ') continue;
    o += c;
  }
  return o;
}

// "exact words" stay together
std::vector<std::string> words_of(const std::string& q) {
  std::vector<std::string> v;
  std::string t = util::lower(util::trim(q));
  if (t.size() > 2 && t.front() == '"' && t.back() == '"') return {t.substr(1, t.size() - 2)};
  for (auto& w : util::split(t, ' '))
    if (!w.empty()) v.push_back(w);
  return v;
}

void scan_file(Group& g, const std::vector<std::string>& words, const std::string& phrase) {
  std::ifstream f(g.si.path);
  std::string line;
  while (std::getline(f, line)) {
    if (G.cancel) return;
    if (line.find("\"type\":\"user\"") == std::string::npos && line.find("\"type\":\"assistant\"") == std::string::npos) continue;
    std::string low = util::lower(line);
    bool all = true;
    for (auto& w : words) all = all && low.find(w) != std::string::npos;
    if (!all && words.size()) {  // é can be written as \u00e9 in the file
      if (low.find("\\u00") == std::string::npos) continue;
    }
    json j = json::parse(line, nullptr, false);
    if (!j.is_object()) continue;
    std::string type = j.value("type", std::string());
    if ((type != "user" && type != "assistant") || j.value("isSidechain", false) || j.value("isMeta", false)) continue;
    if (!j.contains("message") || !j["message"].is_object() || !j["message"].contains("content")) continue;
    auto& c = j["message"]["content"];
    std::string text;
    if (c.is_string()) text = c;
    else if (c.is_array())
      for (auto& b : c)
        if (b.is_object() && b.value("type", std::string()) == "text") text += b.value("text", std::string()) + " ";
    if (text.empty() || (type == "user" && text.starts_with("<"))) continue;
    text = one_line(text);
    std::string lt = util::lower(text);
    all = true;
    for (auto& w : words) all = all && lt.find(w) != std::string::npos;
    if (!all) continue;
    g.total++;
    size_t pos = lt.find(phrase);
    if (pos == std::string::npos) pos = lt.find(words[0]);
    size_t a = pos > 70 ? util::utf8_start(text, pos - 70) : 0;
    if (a > 0)
      if (size_t sp = text.find(' ', a); sp != std::string::npos && sp < pos) a = sp + 1;
    std::string sn = text.substr(a, 420);
    if (a + 420 < text.size()) sn.resize(util::utf8_len(sn, sn.size() - 1));
    Line l{(a > 0 ? "…" : "") + sn, type == "user", util::parse_iso(j.value("timestamp", std::string()))};
    g.lines.insert(g.lines.begin(), l);
    if ((int)g.lines.size() > kKeep) g.lines.pop_back();
  }
}

void run_search(App& a, const std::string& q) {
  G.stop();
  G.groups.clear();
  G.scanned = 0;
  G.query = util::trim(q);
  G.words = words_of(q);
  std::vector<SessionInfo> files;
  for (auto& p : a.store.projects)
    for (auto& si : a.store.sessions_for(p.path)) files.push_back(si);
  std::sort(files.begin(), files.end(), [](auto& x, auto& y) { return x.mtime > y.mtime; });
  G.files = (int)files.size();
  G.running = true;
  G.th = std::thread([files, words = G.words] {
    std::string phrase;
    for (auto& w : words) phrase += (phrase.empty() ? "" : " ") + w;
    std::atomic<size_t> next{0};
    auto work = [&] {
      for (size_t i; !G.cancel && (i = next++) < files.size();) {
        Group g{files[i], {}, 0};
        scan_file(g, words, phrase);
        G.scanned++;
        if (g.total && !G.cancel) {
          std::lock_guard lk(G.mu);
          G.groups.push_back(std::move(g));
        }
        if (G.scanned % 4 == 0) wake_ui();
      }
    };
    std::vector<std::thread> ts;
    for (int i = 0; i < 3; i++) ts.emplace_back(work);
    work();
    for (auto& t : ts) t.join();
    G.running = false;
    wake_ui();
  });
  json& R = a.store.cfg["search_recent"];
  json n = json::array({G.query});
  if (R.is_array())
    for (auto& r : R)
      if (r.is_string() && util::lower(r.get<std::string>()) != util::lower(G.query) && n.size() < 10) n.push_back(r);
  R = n;
  a.save_config();
}

void marked(const std::string& s, const std::vector<std::string>& words, float w, float size, int max_lines, ImU32 col) {
  auto* dl = ImGui::GetWindowDrawList();
  ImVec2 p = ImGui::GetCursorScreenPos();
  std::string low = util::lower(s);
  const char *b = s.c_str(), *e = b + s.size(), *l = b;
  float y = p.y, lh = size * 1.38f;
  for (int n = 0; n < max_lines && l < e; n++) {
    const char* le = F.ui->CalcWordWrapPosition(size, l, e, w);
    if (le == l) le++;
    size_t a0 = l - b, a1 = le - b;
    for (auto& k : words)
      for (size_t at = low.find(k, a0); at != std::string::npos && at < a1; at = low.find(k, at + k.size())) {
        size_t z = std::min(at + k.size(), a1);
        float x0 = F.ui->CalcTextSizeA(size, FLT_MAX, 0, l, b + at).x, x1 = F.ui->CalcTextSizeA(size, FLT_MAX, 0, l, b + z).x;
        dl->AddRectFilled(ImVec2(p.x + x0 - S(1), y - S(1)), ImVec2(p.x + x1 + S(1), y + size + S(2)), alpha(warn, 0.32f), S(3));
      }
    dl->AddText(F.ui, size, ImVec2(p.x, y), col, l, le);
    y += lh;
    l = le;
    while (l < e && *l == ' ') l++;
  }
  ImGui::Dummy(ImVec2(w, y - p.y));
}

std::string title_of(const SessionInfo& si) {
  std::string t = si.title.empty() ? si.first_prompt : si.title;
  return t.empty() ? "Untitled chat" : util::first_line(t, 160);
}
}  // namespace

void App::draw_search(float w, float h) {
  float ts = text_size();
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(22), S(16)));
  ImGui::BeginChild("##search", ImVec2(w, h), ImGuiChildFlags_AlwaysUseWindowPadding);
  ui::vscroll_only();
  static std::string q, done;
  static int who = 0, when = 0, order = 0;
  static std::string proj;
  static std::set<std::string> open_all;
  float W = std::min(ImGui::GetContentRegionAvail().x - S(14), S(1040));
  if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(S(10), S(9)));
  bool go = ui::search_box("q", "Search what you and Claude said in any chat", &q, W - S(118), true);
  ImGui::SameLine(0, S(8));
  go |= ui::button("Search", ImVec2(S(110), 0), true, util::trim(q).size() >= 2);
  ImGui::PopStyleVar();
  std::string tq = util::trim(q);
  if (go && tq.size() >= 2) done = tq, proj.clear(), open_all.clear(), run_search(*this, tq);
  if (tq.empty()) done.clear();

  static std::vector<SessionInfo> chats;
  static double at = 0;
  if (util::now() - at > 5 || ImGui::IsWindowAppearing()) {
    at = util::now();
    chats.clear();
    for (auto& p : store.projects)
      for (auto& si : store.sessions_for(p.path)) chats.push_back(si);
    std::sort(chats.begin(), chats.end(), [](auto& a, auto& b) { return a.mtime > b.mtime; });
  }
  auto open = [&](const SessionInfo& si, const Line* l = nullptr) {
    project = si.cwd;
    Session* s = open_session(si);
    if (!s || !l) return;
    std::string phrase;
    for (auto& x : G.words) phrase += (phrase.empty() ? "" : " ") + x;
    bool whole = util::lower(l->text).find(phrase) != std::string::npos;
    find_in_chat(s, whole ? phrase : G.words[0], l->ts);
  };
  auto chat_row = [&](const SessionInfo& si) {
    std::string sub = project_label(si.cwd) + "  ·  " + ago_text(si.mtime);
    if (ui::row(si.id.c_str(), title_of(si).c_str(),
                {.icon = find(si.id) ? IC_COMMENTS : IC_COMMENT, .col = project_color(si.cwd), .card = true, .sub = sub.c_str(), .w = W}))
      open(si);
    ImGui::Dummy(ImVec2(0, 0));
  };

  if (done.empty() || tq != done) {
    ImGui::Dummy(ImVec2(0, S(4)));
    ImGui::BeginChild("##start");
    ui::vscroll_only();
    if (tq.empty()) {
      json& R = store.cfg["search_recent"];
      if (R.is_array() && !R.empty()) {
        ui::heading("Recent searches", 0, IC_HISTORY);
        std::string pick;
        for (size_t i = 0; i < R.size(); i++) {
          std::string r = R[i].is_string() ? R[i].get<std::string>() : "";
          if (i) ui::chip_line(r.c_str());
          if (ui::chip(("r" + std::to_string(i)).c_str(), r.c_str(), false)) pick = r;
        }
        ui::chip_line("Clear");
        if (ui::ghost_button("Clear")) R = json::array(), save_config();
        if (!pick.empty()) q = done = pick, proj.clear(), run_search(*this, pick);
      }
      ui::heading("Recent chats", 0, IC_COMMENTS);
      int n = 0;
      for (auto& si : chats)
        if (n++ < 12) chat_row(si);
      if (chats.empty()) ui::empty(IC_SEARCH, "No chats yet", "Once you've talked with Claude, every conversation can be found here.");
    } else {
      auto ws = words_of(tq);
      int n = 0;
      ImGui::BeginGroup();
      if (ui::row("full", ("Search inside every chat for “" + tq + "”").c_str(), {.icon = IC_SEARCH, .col = accent, .card = true, .right = "Enter", .w = W}))
        done = tq, proj.clear(), open_all.clear(), run_search(*this, tq);
      ImGui::EndGroup();
      ui::heading("Chats with this in the name", 0, IC_COMMENTS);
      for (auto& si : chats) {
        std::string l = util::lower(title_of(si) + " " + project_label(si.cwd));
        bool all = true;
        for (auto& x : ws) all = all && l.find(x) != std::string::npos;
        if (all && n++ < 30) chat_row(si);
      }
      if (!n) ui::text("None. Press Enter to look inside the conversations.", F.ui, ts * 0.88f, faint);
    }
    ImGui::Dummy(ImVec2(0, S(20)));
    ImGui::EndChild();
    ImGui::EndChild();
    ImGui::PopStyleVar();
    return;
  }

  std::vector<Group> all, show;
  {
    std::lock_guard lk(G.mu);
    all = G.groups;
  }
  double since = when == 1 ? util::now() - 86400 : when == 2 ? util::now() - 7 * 86400 : when == 3 ? util::now() - 30 * 86400 : 0;
  std::map<std::string, int> per_proj;
  for (auto& g : all) {
    std::erase_if(g.lines, [&](const Line& l) { return (who == 1 && !l.you) || (who == 2 && l.you) || l.ts < since; });
    if (g.lines.empty()) continue;
    per_proj[g.si.cwd]++;
    if (proj.empty() || proj == g.si.cwd) show.push_back(std::move(g));
  }
  std::sort(show.begin(), show.end(), [&](auto& a, auto& b) {
    if (order == 1 && a.total != b.total) return a.total > b.total;
    return a.lines[0].ts > b.lines[0].ts;
  });

  ImGui::Dummy(ImVec2(0, S(2)));
  const char* whos[] = {"Anyone", "You", "Claude"};
  const char* whens[] = {"Any time", "Today", "7 days", "30 days"};
  const char* orders[] = {"Newest", "Most matches"};
  ui::segmented("who", &who, whos, 3, S(210));
  ImGui::SameLine(0, S(10));
  ui::segmented("when", &when, whens, 4, S(300));
  ImGui::SameLine(0, S(10));
  ui::segmented("ord", &order, orders, 2, S(200));
  if (per_proj.size() > 1 || !proj.empty()) {
    if (ui::chip("allp", "All projects", proj.empty())) proj.clear();
    std::vector<std::pair<int, std::string>> ps;
    for (auto& [p, n] : per_proj) ps.push_back({-n, p});
    std::sort(ps.begin(), ps.end());
    for (auto& [n, p] : ps) {
      std::string l = project_label(p);
      ui::chip_line(l.c_str());
      if (ui::chip(p.c_str(), l.c_str(), proj == p, project_color(p))) proj = proj == p ? "" : p;
    }
  }
  if (G.running) {
    ui::spinner(ts * 0.42f, accent);
    ImGui::SameLine(0, S(8));
    ui::text(("Looking through your chats, " + std::to_string(G.files ? G.scanned.load() * 100 / G.files : 0) + "%").c_str(), F.ui, ts * 0.85f, dim);
    wake_ui();
  } else {
    ui::text((show.empty() ? std::string("No match") : "Found in " + std::to_string(show.size()) + (show.size() == 1 ? " chat" : " chats")).c_str(), F.ui, ts * 0.85f, dim);
  }
  ImGui::Dummy(ImVec2(0, S(2)));
  ImGui::BeginChild("##hits");
  ui::vscroll_only();
  if (show.empty() && !G.running)
    ui::empty(IC_SEARCH, "Nothing found",
              all.empty() ? "Every word has to be in the same message. Try fewer or shorter words." : "Nothing left with these filters. Try Anyone, Any time and All projects.");
  for (size_t gi = 0; gi < show.size() && gi < 80; gi++) {
    auto& g = show[gi];
    ImGui::PushID(g.si.id.c_str());
    ImU32 pc = project_color(g.si.cwd);
    ui::card_begin("g", ImVec2(W, 0), panel);
    float iw = ImGui::GetContentRegionAvail().x;
    std::string sub = project_label(g.si.cwd) + "  ·  " + ago_text(g.lines[0].ts) + "  ·  " + std::to_string(g.total) + (g.total == 1 ? " match" : " matches");
    if (ui::row("head", title_of(g.si).c_str(), {.icon = IC_COMMENTS, .col = pc, .sub = sub.c_str(), .right = "Open", .right_col = pc, .w = iw})) open(g.si, &g.lines[0]);
    ImGui::Dummy(ImVec2(0, S(1)));
    bool full = open_all.count(g.si.id);
    size_t max = full ? g.lines.size() : 3;
    for (size_t i = 0; i < g.lines.size() && i < max; i++) {
      auto& l = g.lines[i];
      ImGui::PushID((int)i);
      ImVec2 p = ImGui::GetCursorScreenPos();
      auto* dl = ImGui::GetWindowDrawList();
      ImDrawListSplitter sp;
      sp.Split(dl, 2);
      sp.SetCurrentChannel(dl, 1);
      float x = S(48);
      ImGui::BeginGroup();
      ImGui::Dummy(ImVec2(0, S(1)));
      ImGui::Dummy(ImVec2(S(10), 0));
      ImVec2 q0 = ImGui::GetCursorScreenPos();
      ui::dtext(dl, ImVec2(p.x + x, q0.y + ts * 0.42f), l.you ? "You" : "Claude", F.semi, ts * 0.76f, l.you ? accent : theme::link);
      ui::dtext(dl, ImVec2(p.x + x + S(54), q0.y + ts * 0.42f), util::fmt_date(l.ts, "%b %d, %H:%M").c_str(), F.ui, ts * 0.74f, faint);
      ImGui::SetCursorScreenPos(ImVec2(p.x + x, q0.y + ts * 1.1f));
      marked(l.text, G.words, iw - x - S(12), ts * 0.86f, full ? 4 : 2, mix(text, dim, 0.25f));
      ImGui::EndGroup();
      ImVec2 e(p.x + iw, ImGui::GetItemRectMax().y + S(4));
      sp.SetCurrentChannel(dl, 0);
      bool hov = ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(p, e);
      if (hov) {
        dl->AddRectFilled(ImVec2(p.x + x - S(12), p.y), e, alpha(hover, 0.7f), S(8));
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (ImGui::IsMouseReleased(0) && ImGui::GetIO().MouseDragMaxDistanceSqr[0] < S(4) * S(4)) open(g.si, &l);
      }
      dl->AddRectFilled(ImVec2(p.x + S(22), p.y + S(4)), ImVec2(p.x + S(24), e.y - S(4)), alpha(l.you ? accent : theme::link, 0.5f), S(1));
      sp.Merge(dl);
      ImGui::PopID();
    }
    if (g.lines.size() > 3) {
      ImGui::SetCursorPosX(ImGui::GetCursorPosX() + S(38));
      if (ui::ghost_button(full ? IC_CHEV_UP "  Show less" : (IC_CHEV_DOWN "  " + std::to_string(g.lines.size() - 3) + " more in this chat").c_str())) {
        if (full) open_all.erase(g.si.id);
        else open_all.insert(g.si.id);
      }
    }
    ui::card_end();
    ImGui::Dummy(ImVec2(0, S(3)));
    ImGui::PopID();
  }
  ImGui::Dummy(ImVec2(0, S(20)));
  ImGui::EndChild();
  ImGui::EndChild();
  ImGui::PopStyleVar();
}
