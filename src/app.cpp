#include <cstring>
#include <chrono>
#include "app.h"
#include "remote.h"
#include "settings_ui.h"
#include <signal.h>

#include <GLFW/glfw3.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <filesystem>
#include <functional>

#include "imgui_internal.h"
#include "imgui_stdlib.h"
#include "markdown.h"
#include "mathtex.h"

using namespace theme;

App* g_app = nullptr;
extern GLFWwindow* g_window;

namespace ui {
void text(const char* s, ImFont* f, float size, ImU32 col) {
  if (size <= 0) size = text_size();
  auto& dc = ImGui::GetCurrentWindow()->DC;
  float base = dc.CurrLineTextBaseOffset, up = 0, lh = dc.CurrLineSize.y;
  bool at_top = !dc.IsSameLine || dc.CursorPos.y == dc.CursorPosPrevLine.y;
  if (at_top && lh > size && lh <= text_size() * 2.4f) up = std::max(-base, (lh - size) * 0.5f - base);
  dc.CurrLineTextBaseOffset = base + up;
  ImGui::PushFont(f ? f : F.ui, size);
  if (col) ImGui::PushStyleColor(ImGuiCol_Text, col);
  ImGui::TextUnformatted(s);
  if (col) ImGui::PopStyleColor();
  ImGui::PopFont();
  dc.PrevLineTextBaseOffset = base;
}

static void vcenter(float h) {
  auto& dc = ImGui::GetCurrentWindow()->DC;
  float lh = dc.CurrLineSize.y;
  bool at_top = dc.IsSameLine && dc.CursorPos.y == dc.CursorPosPrevLine.y;
  if (at_top && lh > h + 0.5f && lh <= text_size() * 2.4f) dc.CursorPos.y += (float)(int)((lh - h) * 0.5f);
}

void textf(ImFont* f, float size, ImU32 col, const char* fmt, ...) {
  char buf[2048];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  text(buf, f, size, col);
}

float text_w(const char* s, ImFont* f, float size) {
  return (f ? f : F.ui)->CalcTextSizeA(size > 0 ? size : text_size(), FLT_MAX, 0, s).x;
}

// ImGui doesn't close modals on Esc
bool esc() { return ImGui::IsKeyPressed(ImGuiKey_Escape, false) && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows); }

void vscroll_only() { ImGui::SetScrollX(0), ImGui::GetCurrentWindow()->ScrollMax.x = 0; }

bool icon_button(const char* id, const char* icon, const char* tip, bool active, float size) {
  float sz = size > 0 ? size : text_size();
  float d = size > 0 ? sz * 2.0f : ImGui::GetFrameHeight();
  vcenter(d);
  ImGui::PushID(id);
  ImVec2 p = ImGui::GetCursorScreenPos();
  bool clicked = ImGui::InvisibleButton("##ib", ImVec2(d, d));
  bool hov = ImGui::IsItemHovered();
  auto* dl = ImGui::GetWindowDrawList();
  if (active) dl->AddRectFilled(p, ImVec2(p.x + d, p.y + d), accent_soft, S(7));
  else if (hov) dl->AddRectFilled(p, ImVec2(p.x + d, p.y + d), hover, S(7));
  float tw = F.ui->CalcTextSizeA(sz, FLT_MAX, 0, icon).x;
  dl->AddText(F.ui, sz, ImVec2(p.x + (d - tw) * 0.5f, p.y + (d - sz) * 0.5f), active ? accent : hov ? theme::text : dim, icon);
  if (tip && hov) tooltip(tip);
  ImGui::PopID();
  return clicked;
}

static bool fit_button(const char* label, ImVec2 size, ImFont* f) {
  auto& st = ImGui::GetStyle();
  std::string shown(label, ImGui::FindRenderedTextEnd(label));
  float w = size.x > 0 ? size.x : size.x < 0 ? ImGui::GetContentRegionAvail().x + size.x : 0, fs = ImGui::GetFontSize(), room = w - S(8);
  bool cut = false;
  int pops = 0;
  if (w > 0 && text_w(shown.c_str(), f, fs) > w - st.FramePadding.x * 2) {
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(S(4), st.FramePadding.y)), pops++;
    if (text_w(shown.c_str(), f, fs) > room) {
      auto sp = shown.find("  ");
      if (sp != std::string::npos && sp <= 4 && (unsigned char)shown[0] >= 0xEF) shown = shown.substr(sp + 2);
      if (float o = text_w(shown.c_str(), f, fs) - room; o > 0) cut = true, shown = fit(shown.c_str(), f, fs, room);
    }
  }
  bool r = ImGui::Button((shown + "###" + label).c_str(), size);
  if (pops) ImGui::PopStyleVar(pops);
  if (cut && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) tooltip(std::string(label, ImGui::FindRenderedTextEnd(label)).c_str());
  return r;
}

bool button(const char* label, ImVec2 size, bool primary, bool enabled) {
  if (!enabled) ImGui::BeginDisabled();
  if (primary) {
    ImGui::PushStyleColor(ImGuiCol_Button, accent);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, mix(accent, IM_COL32_WHITE, 0.12f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, mix(accent, IM_COL32_BLACK, 0.1f));
    ImGui::PushStyleColor(ImGuiCol_Text, on_accent);
  }
  ImGui::PushFont(F.medium, 0);
  bool r = fit_button(label, size, F.medium);
  ImGui::PopFont();
  if (primary) ImGui::PopStyleColor(4);
  if (!enabled) ImGui::EndDisabled();
  return r && enabled;
}

bool ghost_button(const char* label, ImVec2 size) {
  ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(0, 0, 0, 0));
  ImGui::PushStyleColor(ImGuiCol_Text, dim);
  bool r = fit_button(label, size, nullptr);
  ImGui::PopStyleColor(2);
  return r;
}

void bar(float pct, ImU32 col, ImVec2 size, ImU32 bgc) {
  ImVec2 p = ImGui::GetCursorScreenPos();
  if (size.x <= 0) size.x = ImGui::GetContentRegionAvail().x;
  auto* dl = ImGui::GetWindowDrawList();
  float r = size.y * 0.5f;
  dl->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y), bgc ? bgc : alpha(theme::text, 0.08f), r);
  float f = std::clamp(pct / 100.0f, 0.0f, 1.0f);
  if (f > 0) dl->AddRectFilled(p, ImVec2(p.x + std::max(size.y, size.x * f), p.y + size.y), col, r);
  ImGui::Dummy(size);
}

void badge(const char* s, ImU32 col, ImFont* f) {
  float sz = text_size() * 0.78f;
  ImFont* font = f ? f : F.medium;
  float w = font->CalcTextSizeA(sz, FLT_MAX, 0, s).x + S(12);
  float h = sz + S(7);
  vcenter(h);
  ImVec2 p = ImGui::GetCursorScreenPos();
  auto* dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), alpha(col, 0.16f), h * 0.5f);
  dl->AddText(font, sz, ImVec2(p.x + S(6), p.y + S(3.5f)), col, s);
  ImGui::Dummy(ImVec2(w, h));
}

bool fold(const char* id, const char* label, int count, bool def_open, ImU32 col, float w) {
  float ts = text_size();
  ImGuiStorage* st = ImGui::GetStateStorage();
  ImGuiID key = ImGui::GetID(id);
  bool open = st->GetBool(key, def_open);
  if (w <= 0) w = ImGui::GetContentRegionAvail().x;
  float h = ts * 1.9f;
  ImVec2 p = ImGui::GetCursorScreenPos();
  ImGui::PushID(id);
  if (ImGui::InvisibleButton("##fold", ImVec2(w, h))) open = !open, st->SetBool(key, open);
  bool hv = ImGui::IsItemHovered();
  ImGui::PopID();
  auto* dl = ImGui::GetWindowDrawList();
  if (hv) dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), hover, S(7));
  float cy = p.y + h * 0.5f;
  dl->AddText(F.ui, ts * 0.7f, ImVec2(p.x + S(6), cy - ts * 0.36f), faint, open ? IC_CHEV_DOWN : IC_CHEV_RIGHT);
  float lx = p.x + S(26);
  dl->AddText(F.semi, ts * 0.88f, ImVec2(lx, cy - ts * 0.46f), col ? col : ::text, label);
  if (count >= 0) {
    std::string c = std::to_string(count);
    float fs = ts * 0.72f, cw = F.medium->CalcTextSizeA(fs, FLT_MAX, 0, c.c_str()).x + S(12), ch = fs + S(6);
    float bx = lx + ui::text_w(label, F.semi, ts * 0.88f) + S(8);
    dl->AddRectFilled(ImVec2(bx, cy - ch * 0.5f), ImVec2(bx + cw, cy + ch * 0.5f), alpha(col ? col : ::text, 0.1f), ch * 0.5f);
    dl->AddText(F.medium, fs, ImVec2(bx + S(6), cy - fs * 0.5f), col ? col : dim, c.c_str());
  }
  return open;
}

void spinner(float r, ImU32 col, float th) {
  ImVec2 p = ImGui::GetCursorScreenPos();
  ImGui::Dummy(ImVec2(r * 2, r * 2));
  auto* dl = ImGui::GetWindowDrawList();
  float t = (float)ImGui::GetTime() * 5.5f;
  ImVec2 c(p.x + r, p.y + r);
  dl->PathClear();
  int n = 24;
  for (int i = 0; i <= n; i++) {
    float a = t + (float)i / n * 4.2f;
    dl->PathLineTo(ImVec2(c.x + cosf(a) * r * 0.8f, c.y + sinf(a) * r * 0.8f));
  }
  dl->PathStroke(col, 0, th > 0 ? th : std::max(1.5f, r * 0.28f));
}

void wrap_tip(const char* s) {
  float sz = text_size() * 0.85f, w = std::min(text_w(s, F.ui, sz), S(320));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(10), S(8)));
  ImGui::BeginTooltip();
  ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + w + 1);
  text(s, F.ui, sz);
  ImGui::PopTextWrapPos();
  ImGui::EndTooltip();
  ImGui::PopStyleVar();
}

void info(const char* tip) {
  if (!tip || !*tip) return;
  ImGui::SameLine(0, S(6));
  text(IC_INFO, F.ui, text_size() * 0.8f, faint);
  if (ImGui::IsItemHovered()) wrap_tip(tip);
}

float info_at(ImDrawList* dl, ImVec2 m, const char* tip, float size) {
  if (!tip || !*tip) return 0;
  if (size <= 0) size = text_size() * 0.8f;
  float x = m.x + S(7), w = text_w(IC_INFO, F.ui, size), r = size * 0.85f;
  bool hv = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && ImGui::IsMouseHoveringRect(ImVec2(x - S(3), m.y - r), ImVec2(x + w + S(3), m.y + r));
  dtext(dl, ImVec2(x, m.y), IC_INFO, F.ui, size, hv ? ::text : faint);
  if (hv) wrap_tip(tip);
  return S(7) + w;
}

bool card_begin(const char* id, ImVec2 size, ImU32 bgc, float rounding) {
  ImGui::PushStyleColor(ImGuiCol_ChildBg, bgc ? bgc : panel);
  ImGui::PushStyleColor(ImGuiCol_Border, border);
  ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, rounding > 0 ? rounding : S(12));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(16), S(14)));
  bool r = ImGui::BeginChild(id, size, ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding |
                                           (size.y == 0 ? ImGuiChildFlags_AutoResizeY : 0));
  return r;
}

void card_end() {
  ImGui::EndChild();
  ImGui::PopStyleVar(2);
  ImGui::PopStyleColor(2);
}

void tooltip(const char* s) {
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(9), S(6)));
  ImGui::PushFont(F.ui, text_size() * 0.85f);
  ImGui::SetTooltip("%s", s);
  ImGui::PopFont();
  ImGui::PopStyleVar();
}

void dot(ImU32 col, float r) {
  if (r <= 0) r = S(4);
  auto& dc = ImGui::GetCurrentWindow()->DC;
  bool at_top = !dc.IsSameLine || dc.CursorPos.y == dc.CursorPosPrevLine.y;
  float h = at_top && dc.CurrLineSize.y <= text_size() * 2.4f ? std::max(text_size(), dc.CurrLineSize.y) : text_size();
  ImVec2 p = ImGui::GetCursorScreenPos();
  ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(p.x + r, p.y + h * 0.5f), r, col);
  ImGui::Dummy(ImVec2(r * 2, h));
}

bool segmented(const char* id, int* v, const char* const* labels, int n, float width) {
  if (width > 0) width = std::min(width, std::max(ImGui::GetContentRegionAvail().x, 80.0f));
  ImGui::PushID(id);
  float h = ImGui::GetFrameHeight() + S(2);
  if (width <= 0) {
    width = 0;
    for (int i = 0; i < n; i++) width += text_w(labels[i], F.medium, text_size() * 0.86f) + S(24);
  }
  vcenter(h);
  ImVec2 p = ImGui::GetCursorScreenPos();
  auto* dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(p, ImVec2(p.x + width, p.y + h), raised, S(8));
  float fs0 = text_size() * 0.86f, tsum = 0;
  std::vector<float> tws(n), xs(n + 1, p.x);
  for (int i = 0; i < n; i++) tsum += tws[i] = text_w(labels[i], F.medium, fs0);
  float share = (width - tsum) / n;
  for (int i = 0; i < n; i++) xs[i + 1] = xs[i] + (share > S(12) ? tws[i] + share : width / n);
  bool changed = false;
  for (int i = 0; i < n; i++) {
    float x0 = xs[i], seg = xs[i + 1] - xs[i];
    ImGui::SetCursorScreenPos(ImVec2(x0, p.y));
    ImGui::PushID(i);
    if (ImGui::InvisibleButton("s", ImVec2(seg, h))) {
      *v = i;
      changed = true;
    }
    bool hov = ImGui::IsItemHovered();
    ImGui::PopID();
    ImVec2 a(x0 + S(3), p.y + S(3)), b(x0 + seg - S(3), p.y + h - S(3));
    if (*v == i) dl->AddRectFilled(a, b, mix(hover, theme::text, 0.07f), S(6));
    else if (hov) dl->AddRectFilled(a, b, alpha(hover, 0.5f), S(6));
    float fs = fs0;
    float tw = tws[i];
    if (tw > seg - S(10) && tw > 0) {
      fs *= std::max(0.62f, (seg - S(10)) / tw);
      tw = text_w(labels[i], F.medium, fs);
    }
    dl->AddText(F.medium, fs, ImVec2(x0 + (seg - tw) * 0.5f, p.y + (h - fs) * 0.5f),
                *v == i ? theme::text : dim, labels[i]);
  }
  ImGui::SetCursorScreenPos(p);
  ImGui::Dummy(ImVec2(width, h));
  ImGui::PopID();
  return changed;
}

}  // namespace ui

int run_blocking(const std::vector<std::string>& argv, const std::string& cwd) { return plat::run_blocking(argv, cwd); }

static std::string slugify(const std::string& s, size_t max = 40) {
  std::string out;
  for (char c : s) {
    if (isalnum((unsigned char)c)) out += (char)tolower((unsigned char)c);
    else if (!out.empty() && out.back() != '-') out += '-';
    if (out.size() >= max) break;
  }
  while (!out.empty() && out.back() == '-') out.pop_back();
  return out.empty() ? "session" : out;
}

static const char* kGuiNote =
    "When the user gives a numbered or bulleted list of things to do, make one task per item with the task tool and "
    "keep it updated, so the progress panel shows what's done and what's left; before finishing, check every item is "
    "done or say which aren't. "
    "You are running inside CCDesk, a native desktop GUI for Claude Code (not a terminal). Your replies render as "
    "Markdown with LaTeX math ($...$ inline, $$...$$ display). Extra fenced blocks render natively: ```chart with JSON "
    "{\"type\":\"line|bar|scatter|area|pie\",\"title\":\"...\",\"xlabel\":\"...\",\"ylabel\":\"...\",\"x\":[...],"
    "\"series\":[{\"name\":\"...\",\"y\":[...]}]} draws a chart; ```svg draws an SVG image. ```html (a full page) and "
    "```mermaid appear as artifact cards the user opens in a browser window. Files you write ending in .html, .svg, "
    ".md or an image extension show up in the user's Artifacts panel. Prefer these over ASCII art when a chart, "
    "diagram or formula helps. "
    "3D models as .glb (named nodes, colours; node extras label group note qty printed size; asset.extras up unit title) "
    "or STEP/STL open in the app's \"3D models\" page; list a project's main model and its update command in "
    ".ccdesk/models.json ({\"models\":[{\"name\",\"file\",\"update\",\"sources\"}]}).";

void App::init() {
  g_app = this;
  claude = util::find_exe("claude");
  store.load();
  scale = store.cfg.value("ui_scale", plat::default_scale());
  acc.load(store.cfg);
  acc.ensure_setup();
  acc.poll_all();
  store.tokens.start();
  mathtex::start();
  md::hooks.open_html = [this](const std::string& h, const std::string& t) { open_html(h, t); };
  md::hooks.open_mermaid = [this](const std::string& m) { open_mermaid(m); };
  md::hooks.open_path = [this](const std::string& p) { open_path(p); };
  project = store.cfg.value("last_project", std::string());
  if (project.empty() || !util::is_dir(project)) project = store.projects.empty() ? util::home() : store.projects[0].path;
  right_panel = store.cfg.value("right_panel", true);
  if (claude.empty()) toast("Couldn't find the `claude` command on PATH.", bad);
}

void App::shutdown() {
  pump_drafts(true);
  save_config();
  util::write_flush();
  for (auto& s : sessions) s->stop();
  store.tokens.stop();
  mathtex::stop();
}

void App::save_config() {
  store.cfg["accounts"] = acc.save();
  store.cfg["active_account"] = acc.active;
  store.cfg["last_project"] = project;
  store.cfg["ui_scale"] = remote::own_scale(scale);
  store.cfg["right_panel"] = right_panel;
  store.save();
}

bool App::pump() {
  bool changed = false;
  for (size_t i = 0; i < sessions.size(); i++)  // by index: a pump can open a session
    if (sessions[i]->pump()) changed = true;
  if (acc.pump()) changed = true;
  if (pump_jobs()) changed = true;
  pump_extras();
  pump_board_inbox();
  if (voice.rec) changed = true;
  if (mathtex::upload_pending()) {
    md::invalidate_all();
    changed = true;
  }
  return changed;
}

bool App::animating() {
  for (auto& s : sessions)
    if (s->busy || (s->alive && !s->ready) || !s->side_pending.empty()) return true;
  for (auto& s : sessions)
    for (auto& it : s->items)
      if (it.streaming) return true;
  for (auto& a : acc.list)
    if (a.usage.fetching) return true;
  if (!toasts.empty() || !jobs.empty() || !timers.empty()) return true;
  return mathtex::busy();
}

void App::toast(const std::string& t, ImU32 c) { toasts.push_back({t, c ? c : accent, ImGui::GetTime() + 4.0}); }

void App::ask_rename(const std::string& id, const std::string& title) {
  rename_target_id = id;
  snprintf(rename_buf, sizeof rename_buf, "%s", title.c_str());
  show_rename = true;
}

void App::save_title(Session* s) {
  SessionInfo si;
  si.id = s->id;
  si.path = store.transcript_path(s->cwd, s->id);
  if (!util::exists(si.path)) return;
  store.rename_session(si, s->title_pending);
  s->title_pending.clear();
}

std::string App::name_after(const std::string& id, const std::string& cwd, const std::string& topic) {
  Session* s = find(id);
  std::string n = s && !s->title_pending.empty() ? s->title_pending : store.chosen_name(store.transcript_path(cwd, id));
  return n.empty() || n.starts_with("Continued: ") ? continued_title(topic) : n;
}

void App::rename_live(Session* s, const std::string& t) {
  if (t.empty()) return;
  s->title = s->title_pending = t;
  if (s->alive && s->has_history) s->send("/rename " + t, "", {}, true, false);
  save_title(s);
}

Session* App::find(const std::string& id) {
  for (auto& s : sessions)
    if (s->id == id) return s.get();
  return nullptr;
}

std::string App::handoff_instructions(const Session& s) const {
  return "Keep a handoff document for this work at `" + s.handoff_path +
         "` (create it now if it does not exist). Update it as you go, after each meaningful step, not only at the "
         "end. It must let a fresh session with no memory of this conversation pick up exactly where you are. Use "
         "these sections: Goal; Current state; Done so far; In progress; Next steps (concrete, ordered); Key files and "
         "commands; Decisions and gotchas; How to verify. Keep it under about 150 lines and rewrite stale parts rather "
         "than appending forever. You don't need to mention these updates in your replies.";
}

std::string abs_rule(const std::string& dir);

LaunchCfg App::launch_cfg(Session& s) {
  LaunchCfg c;
  c.claude = claude;
  int a = std::clamp(s.account, 0, (int)acc.list.size() - 1);
  c.config_dir = acc.list[a].config_dir();
  c.append_prompt = kGuiNote;
  if (feat("ft_board"))
    c.append_prompt += "\n\nThe user's task board: its tasks are \"task_cards\" in " + util::home() + "/.config/ccdesk/config.json (read only, CCDesk overwrites it). To "
                       "add or change tasks when the user asks, write a new .json file with a list of {\"title\",\"prompt\",\"project\":\"/full/path\"} into "
                       + util::home() + "/.config/ccdesk/board-inbox/ (make the folder if needed; UTF-8, paths with /); the board takes it over within a second. With the \"id\" of an "
                       "existing task it changes the fields you give, also \"col\" (0 to do, 1 in progress, 2 done) or \"delete\":true.";
  std::string own_dir = util::home() + "/.config/ccdesk";
  c.append_prompt += "\n\nHow much of the plan limits is used is in " + own_dir + "/limits.json: for each account the 5-hour and the weekly limit in percent and when "
                     "they reset, and under \"chats\" which account a chat is on (this chat is " + s.id + "). It's kept up to date while CCDesk runs.";
  std::string allow = "Read(" + abs_rule(own_dir) + "/limits.json)";
  if (json* card = feat("ft_board") ? board_card_of(s.id) : nullptr) {
    std::string id = card->value("id", std::string());
    c.append_prompt += "\n\nThis chat was started from the task board to do the task \"" + card->value("title", std::string()) + "\" (id " + id + "). Move it to Done yourself, "
                       "without being asked, as the last step once the whole task is finished and checked: write [{\"id\":\"" + id + "\",\"col\":2}] to " + own_dir +
                       "/board-inbox/" + id + ".json with the Write tool. Not while something is left to do, a background job or agent still runs, or you need an answer from "
                       "the user first; then say what's missing. If the user asks for more work on it later, set col 1 the same way, and 2 again when that is finished.";
    allow += ",Edit(" + abs_rule(own_dir) + "/board-inbox/**)";
  }
  c.extra_args.insert(c.extra_args.end(), {"--allowedTools", allow});
  if (token_saver(&s)) c.append_prompt += std::string("\n\n") + kTokenNote;
  if (auto mem = memory_note(s.cwd, s.id); !mem.empty()) c.append_prompt += "\n\n" + mem;
  guard_args(c.extra_args);
  token_env(c.extra_env);
  agent_args(c, s.cwd);
  if (auto n = ask_planning_note(s); !n.empty()) c.append_prompt += "\n\n" + n;
  if (s.handoff && !s.handoff_path.empty()) c.append_prompt += "\n\n" + handoff_instructions(s);
  c.extra_env.push_back("CLAUDE_CODE_ENABLE_TODO_TOOLS=1");  // task tools are off in SDK mode without this
  if (todo_on(&s)) c.append_prompt += "\n\n" + todo_instructions();
  if (team_on(&s)) ensure_team_agents();
  if (auto n = team_instructions(&s); !n.empty()) c.append_prompt += "\n\n" + n;
  if (overnight_on(&s)) c.append_prompt += "\n\n" + overnight_instructions(&s);
  else if (nonstop_on(&s)) c.append_prompt += "\n\n" + nonstop_instructions();
  {
    json pd = project_defaults(s.cwd);
    std::string ap = pd.value("append_prompt", std::string());
    if (!util::trim(ap).empty()) c.append_prompt += "\n\n" + ap;
    std::string fb = pd.value("fallback_model", std::string());
    if (!fb.empty()) c.extra_args.insert(c.extra_args.end(), {"--fallback-model", fb});
    int mt = pd.value("max_turns", 0);
    if (mt > 0) c.extra_args.insert(c.extra_args.end(), {"--max-turns", std::to_string(mt)});
  }
  for (auto& d : project_defaults(s.cwd).value("add_dirs", json::array()))
    if (d.is_string() && util::is_dir(d.get<std::string>())) c.add_dirs.push_back(d);
  c.allow_bypass = true;
  return c;
}

bool App::start(Session* s) {
  if (s) snapshots_look(s->cwd);
  if (claude.empty()) {
    toast("The `claude` command was not found.", bad);
    return false;
  }
  int acct = s->account;
  s->on_rate = [this, s](const json& info) {
    if (!info.is_object()) return;
    acc.apply_rate(s->account, info);
    if (info.value("status", std::string()) == "rejected") note_limit(s, info.value("resetsAt", 0.0), info.value("rateLimitType", std::string()));
  };
  s->subagent_model = store.cfg.value("subagent_model", std::string());
  s->may_spawn = [this, s](const std::string& model) { return may_spawn(s, model); };
  s->on_turn_done = [this, s] {
    if (s->retired) return;
    if (!s->goal.empty()) after(1, [this, id = s->id] { goal_check(find(id)); });
    if (!s->title_pending.empty()) save_title(s);
    if (!focused && g_window) glfwRequestWindowAttention(g_window);
    if (cur() != s) toast("“" + util::ellipsize(s->title.empty() ? "Session" : s->title, 40) + "” finished", ok);
    notify("Claude finished", s->title.empty() ? "Session" : s->title, s);
    diff_dirty = true;
    git_after_turn(s);
    snapshot_progress(s);
    memory_after_turn(s);
    context_check(s);
    auto_check_after_turn(s);
  };
  (void)acct;
  bring_tasks(s->id, s);
  s->on_remote_prompt = [this, s](const std::string& t) { return handle_remote_prompt(s, t); };
  std::string err;
  if (!s->start(launch_cfg(*s), &err)) {
    s->add_note("Couldn't start Claude Code: " + err, ItemKind::Error);
    return false;
  }
  return true;
}

void App::select(Session* s) {
  for (int i = 0; i < (int)sessions.size(); i++)
    if (sessions[i].get() == s) current = i;
  if (s) {
    s->unread = 0;
    view = View::Chat;
    composers[s].focus = true;
  }
}

Session* App::open_session(const SessionInfo& si) {
  if (auto* s = find(si.id)) {
    select(s);
    return s;
  }
  auto s = std::make_unique<Session>();
  s->id = si.id;
  s->cwd = si.cwd;
  s->load_history_async(si.path);
  if (s->title.empty()) s->title = si.first_prompt;
  auto& m = store.session_meta(si.id);
  s->account = m.account >= 0 ? m.account : acc.active;
  if (s->account >= (int)acc.list.size()) s->account = acc.active;
  s->handoff = m.handoff;
  s->handoff_path = m.handoff_path;
  s->model = !m.model.empty() ? m.model : store.cfg.value("default_model", std::string("opus"));
  s->effort = !m.effort.empty() ? m.effort : store.cfg.value("default_effort", std::string("medium"));
  s->perm_mode = !m.perm.empty() ? m.perm : store.cfg.value("default_perm", std::string("default"));
  s->ultracode = m.ultracode;
  s->msg_mode = m.msg_mode;
  s->rc_wanted = m.remote;
  Session* raw = s.get();
  sessions.push_back(std::move(s));
  restore_plan(raw);
  select(raw);
  start(raw);
  return raw;
}

Session* App::new_session(const std::string& proj, const std::string& first, int account, const std::string& model,
                          const std::string& effort) {
  auto s = std::make_unique<Session>();
  s->id = util::uuid4();
  s->cwd = proj.empty() ? util::home() : proj;
  s->account = account >= 0 ? account : acc.active;
  s->model = !model.empty() ? model : store.cfg.value("default_model", std::string("opus"));
  s->effort = !effort.empty() ? effort : store.cfg.value("default_effort", std::string("medium"));
  s->perm_mode = store.cfg.value("default_perm", std::string("default"));
  s->title = "New session";
  s->rc_wanted = store.cfg.value("remote_default", false);
  apply_project_defaults(s.get());
  if (auto lc = store.cfg.value("last_choice", json::object()); lc.contains(s->cwd) && lc[s->cwd].is_object()) {
    auto& c = lc[s->cwd];
    if (c.contains("perm") && c["perm"].is_string() && !c["perm"].get<std::string>().empty()) s->perm_mode = c["perm"];
    s->ultracode = c.value("ultracode", s->ultracode);
  }
  if (team_project(s->cwd)) s->model = "opus", s->effort = "xhigh";
  if (!model.empty()) s->model = model;
  if (!effort.empty()) s->effort = effort;
  if (store.cfg.value("handoff_default", false) && !own_handoff(s->cwd)) {
    s->handoff = true;
    s->handoff_path = store.handoff_dir(s->cwd) + "/" + util::fmt_date(util::now(), "%Y-%m-%d") + "-" +
                      s->id.substr(0, 8) + ".md";
  }
  Session* raw = s.get();
  sessions.push_back(std::move(s));
  auto& m = store.session_meta(raw->id);
  m.account = raw->account;
  m.model = raw->model;
  m.effort = raw->effort;
  m.handoff = raw->handoff;
  m.handoff_path = raw->handoff_path;
  m.remote = raw->rc_wanted;
  m.perm = raw->perm_mode;
  m.ultracode = raw->ultracode;
  if (!heir_of.empty()) inherit_settings(heir_of, raw), take_modes(heir_of, raw), bring_tasks(heir_of, raw);
  bool named = !next_name.empty();
  if (named) raw->title = raw->title_pending = next_name, next_name.clear();
  if (!heir_of.empty()) board_follow(heir_of, raw);
  if (!next_card.empty())
    if (json* k = board_card(next_card)) (*k)["sid"] = raw->id, (*k)["cwd"] = raw->cwd;
  next_card.clear();
  if (!next_behind) select(raw);
  else if (current < 0) current = (int)sessions.size() - 1;
  next_behind = false;
  if (start(raw) && !first.empty()) {
    raw->send(first);
    if (!named) raw->title = util::first_line(first, 60);
  }
  save_config();
  return raw;
}

void forget_chat_state(const Session* s);
void follow_chat(const Session* s);
std::vector<std::string> terminal_cmd(const std::string& title, const std::string& script);

// paths go in as arguments, never into the script
void App::resume_in_terminal(const std::string& cwd, const std::string& id, int account) {
  auto& a = acc.list[std::clamp(account, 0, (int)acc.list.size() - 1)];
  std::string script = std::string("cd \"$1\" || exit 1; ") + (a.dir.empty() ? "" : "export CLAUDE_CONFIG_DIR=\"$3\"; ") +
                       "exec claude --resume \"$2\"";
  auto cmd = terminal_cmd("claude", script);
  if (cmd.empty()) {
    toast("No terminal found", warn);
    return;
  }
  cmd.insert(cmd.end(), {"sh", cwd, id, a.dir});
  util::spawn_detached(cmd);
}

void App::close_session(int idx) {
  if (idx < 0 || idx >= (int)sessions.size()) return;
  Session* gone = sessions[idx].get();
  if (gone->retired && !gone->retired_to.empty())
    for (auto& o : sessions)
      if (o->retired_to == gone->id) o->retired_to = gone->retired_to;
  composers.erase(gone);
  diffs.erase(gone);
  diff_time.erase(gone);
  forget_chat_state(gone);
  if (limit_wait.count(gone->id) && !gone->retired) toast("Closed, so its plan to carry on is cancelled.", warn);
  limit_ask.erase(gone->id), drop_plan(gone);
  if (library_pick == gone) library_pick = nullptr;
  sessions[idx]->stop();
  sessions.erase(sessions.begin() + idx);
  if (current > idx) current--;
  else if (current == idx) current = sessions.empty() ? -1 : std::max(0, idx - 1);
  if (current >= (int)sessions.size()) current = (int)sessions.size() - 1;
}

void App::inherit_settings(const std::string& from_id, Session* n) {
  if (!n || from_id.empty()) return;
  SessionMeta src = store.session_meta(from_id);  // copy: session_meta may grow the map
  Session* live = find(from_id);
  auto& m = store.session_meta(n->id);
  std::string perm = live && !live->perm_mode.empty() ? live->perm_mode : src.perm;
  if (!perm.empty() && perm != n->perm_mode) {
    n->perm_mode = perm;
    if (n->alive) n->set_perm_mode(perm);
  }
  n->ultracode = live ? live->ultracode : src.ultracode;
  if (live && (live->msg_mode == 0 || live->msg_mode == 1)) n->msg_mode = live->msg_mode;
  else if (src.msg_mode == 0 || src.msg_mode == 1) n->msg_mode = src.msg_mode;
  m.perm = n->perm_mode;
  m.ultracode = n->ultracode;
  m.msg_mode = n->msg_mode;
  m.auto_continue = src.auto_continue;
  m.wrap_up = src.wrap_up;
  m.limit_how = src.limit_how;
  n->warned_for = m.warned_for = live ? live->warned_for : src.warned_for;
  m.todo = src.todo;
  bool had_team = team_on(n);
  m.team = src.team;
  if (team_on(n) != had_team && n->alive) n->send(team_instructions(n), "next", {}, false, false);
  m.git_mode = src.git_mode;
  if (src.todo == 1 && n->alive) n->send(todo_instructions(), "next", {}, false, false);
}

void App::remove_account(int i) {
  if (i <= 0 || i >= (int)acc.list.size()) return;
  for (auto& s : sessions)
    if (s->account == i) {
      toast("Close or move the chats on " + acc.list[i].name + " first.", warn);
      return;
    }
  auto shift = [i](int& a) { a = a == i ? -1 : a > i ? a - 1 : a; };
  if (!acc.forget(i)) return;
  for (auto& s : sessions) shift(s->account);
  for (auto& [id, m] : store.meta) shift(m.account);
  for (auto it = limit_wait.begin(); it != limit_wait.end();) {
    shift(it->second.account);
    it = it->second.account < 0 ? limit_wait.erase(it) : std::next(it);
  }
  if (auto j = store.cfg.find("schedules"); j != store.cfg.end() && j->is_array())
    for (auto& e : *j) {
      int a = e.value("account", 0);
      shift(a);
      if (e.contains("account")) e["account"] = std::max(0, a);
    }
  usage_hist.clear(), usage_alert.clear();
  forget_forecast(), forget_spacing();
  billing_account = 0;
  save_config();
  acc.poll_all();
}

void App::switch_account(Session* s, int a, bool force) {
  if (!s || a == s->account || a < 0 || a >= (int)acc.list.size()) return;
  if (!force && guard_switch_account(s, a)) return;
  take_back(s);
  bool had_history = s->has_history;
  if (!s->loop.empty()) s->carry_loop = s->loop;
  s->stop();
  s->account = a;
  store.session_meta(s->id).account = a;
  s->has_history = had_history || util::exists(store.transcript_path(s->cwd, s->id));
  s->add_note("Switched to " + acc.list[a].name +
                  (s->has_history ? " — the conversation continues where it left off." : "."),
              ItemKind::Note);
  start(s);
  s->limited_until = 0;
  if (auto g = go_on_there.find(s->id); g != go_on_there.end()) {
    if (g->second) s->send("[CCDesk] This chat has moved to another account. Carry on exactly where you left off; re-check the last step you were on first.", "later");
    go_on_there.erase(g);
  }
  for (auto& m : s->after_reset) s->send(m, "later");
  s->after_reset.clear();
  s->resume_auto();
  save_config();
  toast("Now on " + acc.list[a].name, account_color(acc.list[a].color));
}

void App::set_handoff(Session* s, bool on) {
  if (!s) return;
  auto& m = store.session_meta(s->id);
  if (on) {
    if (s->handoff_path.empty())
      s->handoff_path = store.handoff_dir(s->cwd) + "/" + util::fmt_date(util::now(), "%Y-%m-%d") + "-" +
                        slugify(s->title.empty() ? s->id.substr(0, 8) : s->title) + ".md";
    s->handoff = true;
    if (s->alive) s->send(handoff_instructions(*s), "next", {}, s->busy, false);
    s->add_note("Handoff on — Claude keeps " + util::tilde(s->handoff_path) + " up to date.", ItemKind::Note);
  } else {
    s->handoff = false;
    if (s->alive) s->send("You can stop updating the handoff document now.", "next", {}, s->busy, false);
    s->add_note("Handoff off.", ItemKind::Note);
  }
  m.handoff = s->handoff;
  m.handoff_path = s->handoff_path;
  save_config();
}

void App::progress_report(Session* s) {
  if (!s || !s->alive) return;
  s->ask_side(
      "Give me a short progress report on the current task without stopping your work: what's done, what you're "
      "doing right now, what's left, and anything blocking or uncertain. Use 3-6 short bullet points.",
      "Progress report");
  right_tab = 0;
}

void App::submit(Session* s, Composer& c, const std::string& priority) {
  struct Back {
    Composer& c;
    ~Back() { if (c.editing && c.text.empty() && c.attachments.empty() && c.files.empty()) c.end_edit(); }
  } back{c};
  std::string t = util::trim(c.text);
  if (t.empty() && c.attachments.empty() && c.files.empty()) return;
  follow_chat(s);
  if (c.editing && !c.replaces.empty()) {
    if (s->busy) return toast("Claude is working. Send the changed message when it's done, or stop it first.", warn);
    for (auto& it : s->items)
      if (it.uuid == c.replaces && !it.snap.empty()) {
        std::string snap = std::exchange(it.snap, "");
        return restore_snapshot(s, snap, false, [this, id = s->id, priority](bool ok) {
          if (Session* s = find(id); s && ok) submit(s, composers[s], priority);
        });
      }
    if (!rewind(s, std::exchange(c.replaces, ""))) return;
  }
  if (!t.empty()) {
    c.history.push_back(t);
    c.hist_pos = -1;
  }
  streak_mark();
  if (t.starts_with("/") && run_app_command(s, t)) {
    c.text.clear();
    return;
  }
  reset_autofix(s);
  if (!t.starts_with("/") && s->limited_until > util::now() && store.cfg.value("queue_when_limited", true) &&
      c.attachments.empty() && c.files.empty()) {
    take_back(s);
    s->after_reset.push_back(t);
    s->add_note(std::string(IC_CLOCK "  Held until the limit resets at ") + util::fmt_clock(s->limited_until) +
                (multi() ? " or auto-continue moves this chat to an account with room: " : ": ") + util::ellipsize(util::first_line(t, 80), 60) +
                ".");
    c.text.clear();
    double room = 0;
    if (int a = soonest_account(&room, s); a >= 0 && a != s->account && room <= util::now() + 5 && !limit_wait.count(s->id) && !s->retired)
      ask_next(s, false, a, false, true, false);
    return;
  }
  if (!t.starts_with("/") && guard_send(s, c, priority)) return;
  if (!t.starts_with("/") && !apply_msg_mode(s, t)) {
    c.text.clear();
    return;
  }
  if (!s->alive) start(s);
  if (!c.files.empty()) {
    t += t.empty() ? "Attached:" : "\n\nAttached:";
    for (auto& f : c.files) t += " @" + f;
  }
  before_send(s);
  s->send(t, priority, c.attachments);
  if (s->title.empty() || s->title == "New session") s->title = util::first_line(util::strip_notes(t), 60);
  c.text.clear();
  c.attachments.clear();
  c.files.clear();
}

bool App::run_app_command(Session* s, const std::string& line) {
  auto sp = line.find(' ');
  std::string cmd = line.substr(1, sp == std::string::npos ? std::string::npos : sp - 1);
  std::string arg = sp == std::string::npos ? "" : util::trim(line.substr(sp + 1));
  if (cmd == "mcp") {
    view = View::Plugins;
    return true;
  }
  if (cmd == "config" || cmd == "settings" || cmd == "permissions" || cmd == "hooks" || cmd == "output-style" || cmd == "theme") {
    open_settings(cmd == "permissions" || cmd == "hooks" ? cmd : cmd == "output-style" ? "claude" : cmd == "theme" ? "look" : "");
    return true;
  }
  if (cmd == "usage" || cmd == "cost" || cmd == "stats" || cmd == "extra-usage") {
    view = View::Usage;
    return true;
  }
  if (cmd == "retry") {
    for (int i = (int)s->items.size() - 1; i >= 0; i--)
      if (s->items[i].kind == ItemKind::User && !s->items[i].remote) {
        after(0.05, [this, id = s->id, uuid = s->items[i].uuid] {
          Session* s = find(id);
          for (int i = 0; s && i < (int)s->items.size(); i++)
            if (s->items[i].uuid == uuid) {
              edit_message(s, i);
              if (Session* n = cur()) submit(n, composers[n], "");
              return;
            }
        });
        return true;
      }
    return true;
  }
  if (cmd == "research") {
    if (arg.empty()) {
      toast("Usage: /research <topic>", warn);
      return true;
    }
    if (!s->alive) start(s);
    s->send("Research this thoroughly: " + arg +
            "\n\nSplit it into 2-4 angles and give each to a subagent (sonnet, medium effort) that searches the web and "
            "reads primary sources. Then combine their findings into one clear answer with a short summary first, "
            "the details after, and a Sources list of markdown links. Flag anything sources disagree on.",
            s->busy ? "later" : "");
    return true;
  }
  if (cmd == "docs") {
    update_docs(s);
    return true;
  }
  if (cmd == "export-md" || cmd == "export-html") {
    export_session(s, cmd == "export-html");
    return true;
  }
  if (cmd == "undo") {
    for (int i = (int)s->items.size() - 1; i >= 0; i--)
      if (s->items[i].kind == ItemKind::User && !s->items[i].snap.empty()) {
        restore_snapshot(s, s->items[i].snap, false);
        return true;
      }
    toast("Nothing to undo yet.", warn);
    return true;
  }
  if (cmd == "redo") {
    if (!s->redo_snap.empty()) restore_snapshot(s, s->redo_snap, true);
    else toast("Nothing to redo.", warn);
    return true;
  }
  if (cmd == "branch" || cmd == "fork") {
    branch_from(s, (int)s->items.size() - 1, false);
    return true;
  }
  if (cmd == "terminal" || cmd == "term") {
    term_open = !term_open;
    return true;
  }
  if (cmd == "search") {
    view = View::Search;
    return true;
  }
  if (cmd == "prompts" || cmd == "library") {
    library_pick = s;
    view = View::Library;
    return true;
  }
  if (cmd == "agents") {
    view = View::Agents;
    return true;
  }
  if (cmd == "context") {
    right_panel = true;
    right_tab = 0;
    if (s) s->refresh_context();
    return true;
  }
  if (cmd == "clear" || cmd == "new" || cmd == "reset") {
    new_session(s ? s->cwd : project);
    return true;
  }
  if (cmd == "login") {
    acc.login(s ? s->account : acc.active);
    return true;
  }
  if (cmd == "logout") {
    acc.logout(s ? s->account : acc.active);
    return true;
  }
  if (cmd == "help") {
    open_help("commands");
    return true;
  }
  if (cmd == "exit" || cmd == "quit") {
    std::string sid = s ? s->id : "";
    after(0, [this, sid] {  // the caller still uses the session this frame
      for (int i = 0; i < (int)sessions.size(); i++)
        if (sessions[i]->id == sid) close_session(i);
    });
    return true;
  }
  if (!s) return false;
  if (cmd == "model" && !arg.empty()) {
    s->set_model(arg);
    store.session_meta(s->id).model = arg;
    return true;
  }
  if (cmd == "effort" && !arg.empty()) {
    s->set_effort(arg);
    store.session_meta(s->id).effort = arg;
    return true;
  }
  if (cmd == "btw" || cmd == "ask") {
    if (!arg.empty()) s->ask_side(arg, arg);
    return true;
  }
  if (cmd == "swarm") {
    swarm.task = arg;
    show_swarm = true;
    return true;
  }
  if (cmd == "nonstop") {
    set_nonstop(s, arg.empty() ? !nonstop_on(s) : arg != "off");
    return true;
  }
  if (cmd == "overnight") {
    if (arg == "off") stop_overnight(s);
    else if (int h = atoi(arg.c_str()); h >= 1 && h <= 14) start_overnight(s, h);
    else toast("Usage: /overnight <1-14 hours> or /overnight off", warn);
    return true;
  }
  if (cmd == "remote" || cmd == "rc" || cmd == "remote-control") {
    if (!s->alive) start(s);
    s->set_remote(arg.empty() ? !s->rc_wanted : arg != "off");
    store.session_meta(s->id).remote = s->rc_wanted;
    save_config();
    return true;
  }
  if (cmd == "progress" || cmd == "status-report") {
    progress_report(s);
    return true;
  }
  if (cmd == "handoff") {
    set_handoff(s, !s->handoff);
    return true;
  }
  if (cmd == "fresh" || cmd == "continue") {
    continue_fresh(s);
    return true;
  }
  if (cmd == "account" || cmd == "switch") {
    int n = atoi(arg.c_str());
    if (n >= 1 && n <= (int)acc.list.size()) switch_account(s, n - 1);
    return true;
  }
  return false;
}

void App::set_project(const std::string& path) {
  project = path;
  save_config();
}

static std::string artifact_file(const std::string& content, const std::string& ext) {
  std::string dir = util::home() + "/.cache/ccdesk/artifacts";
  util::mkdirs(dir);
  size_t h = std::hash<std::string>{}(content);
  char name[64];
  snprintf(name, sizeof name, "/%016zx.%s", h, ext.c_str());
  std::string p = dir + name;
  if (!util::exists(p)) util::write_file(p, content);
  return p;
}

void App::open_browser(const std::string& path, const std::string& anchor) {
  if (remote::open(path, true, anchor)) return;
  std::string th = plat::browser();
  if (!th.empty()) util::spawn_detached({th, "--app=" + plat::file_url(path) + (anchor.empty() ? "" : "#" + anchor)});
  else plat::open(plat::file_url(path));
}

void App::open_html(const std::string& html, const std::string& title) {
  std::string doc = html;
  if (doc.find("<html") == std::string::npos && doc.find("<body") == std::string::npos)
    doc = "<!DOCTYPE html><html><head><meta charset=utf-8><title>" + title +
          "</title><style>body{font-family:Inter,system-ui,sans-serif;background:#151518;color:#e8e6e3;margin:24px}"
          "</style></head><body>" +
          html + "</body></html>";
  open_browser(artifact_file(doc, "html"));
}

void App::open_mermaid(const std::string& src) {
  std::string esc;
  for (char c : src) {
    if (c == '<') esc += "&lt;";
    else if (c == '>') esc += "&gt;";
    else if (c == '&') esc += "&amp;";
    else esc += c;
  }
  std::string doc =
      "<!DOCTYPE html><html><head><meta charset=utf-8><title>Diagram</title><style>body{background:#151518;"
      "margin:0;display:flex;justify-content:center;padding:32px}</style></head><body><pre class=mermaid>" +
      esc +
      "</pre><script type=module>import mermaid from "
      "'https://cdn.jsdelivr.net/npm/mermaid@11/dist/mermaid.esm.min.mjs';mermaid.initialize({startOnLoad:true,"
      "theme:'dark'});</script></body></html>";
  open_browser(artifact_file(doc, "html"));
}

std::string App::find_path(const std::string& path) {
  auto here = [&](const std::string& p) -> std::string {
    if (plat::is_abs(p)) return util::exists(p) ? p : "";
    if (Session* s = cur())
      if (std::string f = plat::norm(s->cwd + "/" + p); util::exists(f)) return f;
    return "";
  };
  std::string plain;
  for (size_t i = 0; i < path.size(); i++) {
    if (path[i] == '%' && i + 2 < path.size() && isxdigit((unsigned char)path[i + 1]) && isxdigit((unsigned char)path[i + 2])) plain += (char)strtol(path.substr(i + 1, 2).c_str(), nullptr, 16), i += 2;
    else plain += path[i];
  }
  for (std::string p : {path, plain}) {
    p = util::expand(p);
    if (std::string f = here(p); !f.empty()) return f;
    size_t e = p.find_last_not_of("0123456789:-");  // a.cpp:12, a.cpp:12-20
    if (e != std::string::npos && e + 1 < p.size() && p[e + 1] == ':')
      if (std::string f = here(p.substr(0, e + 1)); !f.empty()) return f;
    if (size_t h = p.rfind('#'); h != std::string::npos && h)
      if (std::string f = here(p.substr(0, h)); !f.empty()) return f;
  }
  return path;
}

void App::open_path(const std::string& as_written) {
  const std::string path = find_path(as_written);
  std::string l = util::lower(path);
  bool img = false;
  for (auto e : {".png", ".jpg", ".jpeg", ".gif", ".webp", ".bmp"}) img |= util::ends_with(l, e);
  if (img && util::exists(path)) view_img = path;
  else if (is_model_file(path) && util::exists(path)) open_model(path);
  else if (util::ends_with(l, ".html") || util::ends_with(l, ".htm")) open_browser(path);
  else util::open_url(path);
}

void App::frame(float W, float H) {
  if (remote::draw(W, H)) {
    terminal_focused = false;
    draw_toasts(W, H);
    return;
  }
  ImGuiViewport* vp = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(vp->Pos);
  ImGui::SetNextWindowSize(vp->Size);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0);
  ImGui::Begin("##root", nullptr,
               ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus |
                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollWithMouse);
  ImGui::PopStyleVar(3);

  ImGuiIO& io = ImGui::GetIO();
  if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_GraveAccent, false)) term_open = !term_open;
  if (!terminal_focused) {
  if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_N, false)) new_session(project);
  if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Equal, false)) {
    scale = std::min(4.0f, scale + 0.25f);
    store.cfg["ui_scale"] = remote::own_scale(scale);
  }
  if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Minus, false)) {
    scale = std::max(1.0f, scale - 0.25f);
    store.cfg["ui_scale"] = remote::own_scale(scale);
  }
  if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Tab, false) && !sessions.empty()) {
    int n = (int)sessions.size();
    select(sessions[(current + (io.KeyShift ? n - 1 : 1)) % n].get());
  }
  if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_B, false)) right_panel = !right_panel;
  if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Backslash, false) && cur()) {
    if (split_on) split_on = false;
    else if (sessions.size() > 1)
      for (auto& sp : sessions)
        if (sp.get() != cur()) split_a = cur()->id, split_b = sp->id, split_on = true;
  }
  if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_K, false)) show_palette = true;
  if (ImGui::IsKeyPressed(ImGuiKey_F1, false)) open_help();
  if (io.KeyCtrl && io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_F, false)) view = View::Search;
  if (io.KeyCtrl && io.KeyShift && !io.WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Z, false) && cur() && !cur()->redo_snap.empty())
    restore_snapshot(cur(), cur()->redo_snap, true);
  if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_P, false) && cur()) progress_report(cur());
  }
  if (io.KeyCtrl && !io.KeyShift)
    for (int i = 0; i < kMaxAccounts && i < (int)acc.list.size(); i++)
      if (ImGui::IsKeyPressed((ImGuiKey)(ImGuiKey_1 + i), false) && io.KeyAlt) {
        if (cur()) switch_account(cur(), i);
      }

  {
    static bool was_split = false, saved_left = true, saved_right = true;
    if (split_on != was_split) {
      if (split_on) {
        saved_left = store.cfg.value("left_panel", true), saved_right = right_panel;
        if (store.cfg.value("split_hide_panels", true)) store.cfg["left_panel"] = false, right_panel = false;
      } else if (store.cfg.value("split_hide_panels", true)) {
        store.cfg["left_panel"] = saved_left, right_panel = saved_right;
      }
      was_split = split_on;
    }
  }
  bool left = store.cfg.value("left_panel", true);
  if (io.KeyCtrl && io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_B, false)) left = !left, store.cfg["left_panel"] = left;
  sidebar_w = left ? S(272) : 0;
  float top_h = S(52);
  if (left) {
    draw_sidebar(H);
  }
  ImGui::SetCursorPos(ImVec2(sidebar_w, 0));
  ImGui::BeginChild("##main", ImVec2(W - sidebar_w, H), ImGuiChildFlags_None,
                    ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  draw_topbar(W - sidebar_w);
  float mw = W - sidebar_w;
  Session* s = cur();
  ImGui::SetCursorPos(ImVec2(0, top_h));
  ImGuiErrorRecoveryState before;
  ImGui::ErrorRecoveryStoreState(&before);
  try {
  if (view != View::Chat) terminal_focused = false;
  switch (view) {
    case View::Chat: {
      if (!s) {
        terminal_focused = false;
        draw_welcome(mw, H - top_h);
        break;
      }
      right_w = right_panel ? std::min(std::clamp(mw * 0.32f, S(250), S(380)), mw * 0.45f) : 0;
      float term_h = term_open ? std::round((H - top_h) * store.cfg.value("terminal_frac", 0.36f)) : 0;
      if (!draw_split(mw - right_w, H - top_h - term_h)) draw_chat(s, mw - right_w, H - top_h - term_h);
      if (term_open) {
        ImVec2 o = ImGui::GetWindowPos();
        float ty = top_h + (H - top_h - term_h);
        ImGui::GetWindowDrawList()->AddLine(ImVec2(o.x, o.y + ty), ImVec2(o.x + mw - right_w, o.y + ty), border, S(2));
        draw_terminal(s, o.x, o.y + ty + S(2), mw - right_w, term_h - S(2));
      } else {
        terminal_focused = false;
      }
      if (right_panel) {
        ImGui::SetCursorPos(ImVec2(mw - right_w, top_h));
        draw_right(s, right_w, H - top_h);
      }
      break;
    }
    case View::Projects: draw_projects(mw, H - top_h); break;
    case View::Usage: draw_usage(mw, H - top_h); break;
    case View::Machines: draw_machines(mw, H - top_h); break;
    case View::Today: draw_today(mw, H - top_h); break;
    case View::Board: draw_board(mw, H - top_h); break;
    case View::Settings: draw_settings(mw, H - top_h); break;
    case View::Agents: draw_agents_lib(mw, H - top_h); break;
    case View::Commands: draw_commands_lib(mw, H - top_h); break;
    case View::Library: draw_library(mw, H - top_h); break;
    case View::Search: draw_search(mw, H - top_h); break;
    case View::Plugins: draw_plugins(mw, H - top_h); break;
    case View::Help: draw_help(mw, H - top_h); break;
    case View::Models: draw_models(mw, H - top_h); break;
  }
  } catch (const std::exception& e) {  // odd JSON in a chat: close the page, not the app
    ImGui::ErrorRecoveryTryToRecoverState(&before);
    static double told = 0;
    if (util::now() - told > 10) {
      told = util::now();
      if (FILE* f = fopen((util::home() + "/.cache/ccdesk/crash.log").c_str(), "a")) {
        fprintf(f, "\n=== page %d failed: %s at %ld\n", (int)view, e.what(), (long)told);
        fclose(f);
      }
      toast("This page hit an error and was closed. Your chats keep running.", bad);
    }
    view = View::Chat;
  }
  ImGui::EndChild();
  draw_modals();
  draw_toasts(W, H);
  ImGui::End();
}

PageLook page_look(View v) {
  switch (v) {
    case View::Chat: return {IC_COMMENTS, accent, "Chat", ""};
    case View::Today: return {IC_SUN, ui::tint(6), "Today", "What is going on, on one page"};
    case View::Board: return {IC_COLUMNS, ui::tint(1), "Task board", "Every task of every project. Start opens a chat with the task's prompt and you stay here; the card shows how it's going. "
                                    "Click a card to change it, drag it to another column or up and down, right-click for more."};
    case View::Projects: return {IC_FOLDER, ui::tint(0), "Projects", "Chats, files and settings of each project"};
    case View::Search: return {IC_SEARCH, ui::tint(5), "Search", "Everything you and Claude ever wrote"};
    case View::Library: return {IC_BOOKMARK, ui::tint(2), "Prompt library", "Prompts to use again"};
    case View::Usage: return {IC_GAUGE, ui::tint(8), "Usage & limits", "What your plan has left, and where the tokens went"};
    case View::Agents: return {IC_ROBOT, ui::tint(4), "Agents", "Helpers Claude can hand work to, each with its own instructions, tools and model. "
                                    "Running agents show live in the chat's side bar."};
    case View::Commands: return {IC_TERMINAL, ui::tint(9), "Slash commands", "Saved prompts you run by typing / in the message box. Every command you have in the terminal works here too."};
    case View::Plugins: return {IC_PUZZLE, ui::tint(3), "Plugins & MCP", "Extra tools for Claude"};
    case View::Machines: return {IC_DESKTOP, ui::tint(5), "My PC", "Use the CCDesk of your PC from this computer, or let another computer use this one."};
    case View::Models: return {IC_CUBE, ui::tint(8), "3D models", "The CAD of this project: turn it, tap a part to read about it, hide groups, cut it open"};
    case View::Settings: return {IC_GEAR, mix(text, dim, 0.5f), "Settings", "How CCDesk and Claude Code behave"};
    default: return {IC_QUESTION, ui::tint(1), "Help", "How things work"};
  }
}

void App::draw_topbar(float w) {
  float h = S(52);
  auto* dl = ImGui::GetWindowDrawList();
  ImVec2 p = ImGui::GetCursorScreenPos();
  dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), bg);
  dl->AddLine(ImVec2(p.x, p.y + h - 1), ImVec2(p.x + w, p.y + h - 1), alpha(border, 0.7f));
  Session* s = cur();
  float ts = text_size();

  float tx = p.x + S(18);
  if (!store.cfg.value("left_panel", true)) {
    ImGui::SetCursorScreenPos(ImVec2(p.x + S(10), p.y + (h - ImGui::GetFrameHeight()) * 0.5f));
    if (ui::icon_button("showleft", IC_CHEV_RIGHT, "Show sidebar (Ctrl+Shift+B)")) store.cfg["left_panel"] = true, save_config();
    tx = p.x + S(48);
  }
  int ai = s ? s->account : acc.active;
  if (ai < 0 || ai >= (int)acc.list.size()) ai = 0;
  auto& a = acc.list[ai];
  float nw = std::min(ui::text_w(a.name.c_str(), F.medium, ts * 0.9f), S(130)), pctw = ui::text_w("100%", F.medium, ts * 0.68f);
  float pw = S(6) + S(24) + S(9) + nw + S(12) + S(46) + S(7) + pctw + S(9) + ts * 0.7f + S(12);
  if (w < S(420)) pw = S(6) + S(24) + S(9) + ts * 0.7f + S(12);
  bool pill_full = w >= S(420);
  float title_r = p.x + w - S(14) - pw - S(16) - (view == View::Chat && s ? S(84) : 0) - draw_streak_pill(0, 0) - S(6);
  {
    float t = S(30), cy = p.y + h * 0.5f;
    PageLook pl = page_look(view);
    if (view == View::Chat && s) {
      std::string title = s->title.empty() ? "New session" : s->title;
      ImU32 pc = project_color(s->cwd);
      if (s->busy && s->perms.empty()) ui::busy_tile(dl, ImVec2(tx, cy - t * 0.5f), t, pc);
      else ui::tile_at(dl, ImVec2(tx, cy - t * 0.5f), t, !s->perms.empty() ? IC_BELL : IC_COMMENT, !s->perms.empty() ? warn : pc);
      float x = tx + t + S(11), room = title_r - x - S(24);
      if (room > S(20)) {
        std::string shown = ui::fit(title.c_str(), F.semi, ts, room);
        float tw = ui::text_w(shown.c_str(), F.semi, ts);
        ImGui::SetCursorScreenPos(ImVec2(x, p.y + S(5)));
        if (ImGui::InvisibleButton("##title", ImVec2(tw + S(24), h - S(10)))) ask_rename(s->id, title);
        bool thov = ImGui::IsItemHovered();
        if (thov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand), ui::tooltip((title + "\n" + util::tilde(s->cwd) + "\n\nClick to rename").c_str());
        ui::dtext(dl, ImVec2(x, cy - ts * 0.56f), shown.c_str(), F.semi, ts, text);
        if (thov) ui::dtext(dl, ImVec2(x + tw + S(9), cy - ts * 0.56f), IC_PENCIL, F.ui, ts * 0.74f, dim);
        std::string pn = project_label(s->cwd), sub = s->model_resolved.empty() ? "" : "  ·  " + s->model_resolved;
        float px = ui::text_w(pn.c_str(), F.medium, ts * 0.78f);
        ui::dtext(dl, ImVec2(x, cy + ts * 0.62f), pn.c_str(), F.medium, ts * 0.78f, pc, room);
        if (px < room - S(30)) ui::dtext(dl, ImVec2(x + px, cy + ts * 0.62f), sub.c_str(), F.ui, ts * 0.78f, faint, room - px);
      }
    } else {
      ui::tile_at(dl, ImVec2(tx, cy - t * 0.5f), t, pl.icon, pl.col);
      float x = tx + t + S(11), nw_ = ui::text_w(pl.name, F.semi, ts * 1.1f), room = title_r - x - nw_ - S(12);
      if (title_r - x > S(36)) ui::dtext(dl, ImVec2(x, cy), pl.name, F.semi, ts * 1.1f, text, title_r - x);
      if (room > S(20)) ui::info_at(dl, ImVec2(x + nw_ + S(2), cy + ts * 0.04f), pl.desc, ts * 0.84f);
    }
  }

  float right = p.x + w - S(14);
  if (view == View::Chat && s) {
    float bx = right - S(34);
    ImGui::SetCursorScreenPos(ImVec2(bx, p.y + (h - S(34)) * 0.5f));
    if (ui::icon_button("rp", IC_SIDEBAR, "Toggle side panel (Ctrl+B)", right_panel)) {
      right_panel = !right_panel;
      save_config();
    }
    bx -= S(40);
    ImGui::SetCursorScreenPos(ImVec2(bx, p.y + (h - S(34)) * 0.5f));
    if (ui::icon_button("sv", IC_COLUMNS, "Two chats side by side (Ctrl+\\)", split_on)) {
      if (split_on) split_on = false;
      else ImGui::OpenPopup("##splitmenu");
    }
    draw_split_menu(s);

    right = bx - S(8);
  }

  ImVec2 pp(right - pw, p.y + (h - S(36)) * 0.5f);
  draw_streak_pill(pp.x - S(6), p.y + h * 0.5f);
  ImGui::SetCursorScreenPos(pp);
  bool clicked = ImGui::InvisibleButton("##acct", ImVec2(pw, S(36)));
  bool hov = ImGui::IsItemHovered();
  if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
  dl->AddRectFilled(pp, ImVec2(pp.x + pw, pp.y + S(36)), hov ? hover : panel2, S(10));
  dl->AddRect(pp, ImVec2(pp.x + pw, pp.y + S(36)), border, S(10), 0, S(1));
  float pcy = pp.y + S(18);
  ui::account_tile(dl, ImVec2(pp.x + S(6), pcy - S(12)), S(24), a);
  if (pill_full) {
    ui::dtext(dl, ImVec2(pp.x + S(39), pcy), a.name.c_str(), F.medium, ts * 0.9f, text, nw + 1);
    float bx = pp.x + S(39) + nw + S(12);
    auto mini = [&](float y, double pct) {
      dl->AddRectFilled(ImVec2(bx, y - S(2)), ImVec2(bx + S(46), y + S(2)), alpha(text, 0.1f), S(2));
      if (pct >= 0) dl->AddRectFilled(ImVec2(bx, y - S(2)), ImVec2(bx + S(46) * (float)std::clamp(pct / 100, 0.0, 1.0), y + S(2)), usage_color(pct), S(2));
      std::string t = pct >= 0 ? std::to_string((int)std::round(pct)) + "%" : "–";
      ui::dtext(dl, ImVec2(bx + S(53), y), t.c_str(), F.medium, ts * 0.68f, pct >= 0 ? usage_color(pct) : faint);
    };
    mini(pcy - S(7), a.usage.five);
    mini(pcy + S(7), a.usage.week);
  }
  ui::dtext(dl, ImVec2(pp.x + pw - S(11) - ts * 0.7f, pcy), IC_CHEV_DOWN, F.ui, ts * 0.66f, dim);
  if (hov) {
    auto line = [&](const char* n, double pct, double reset) { return std::string(n) + (pct >= 0 ? std::to_string((int)std::round(pct)) + "% used" : "not known") + (reset > util::now() ? ", resets " + util::fmt_until(reset) : ""); };
    ui::tooltip((a.name + "\n" + line("5 hours: ", a.usage.five, a.usage.five_reset) + "\n" + line("Week: ", a.usage.week, a.usage.week_reset) + (multi() ? "\n\nClick to switch accounts" : "")).c_str());
  }
  if (clicked) ImGui::OpenPopup("##acctpop");

  ImGui::SetNextWindowPos(ImVec2(pp.x + pw, pp.y + S(42)), ImGuiCond_Always, ImVec2(1, 0));
  ImGui::SetNextWindowSize(ImVec2(S(380), 0));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(10), S(10)));
  if (ImGui::BeginPopup("##acctpop")) {
    ui::text("Accounts", F.semi, ts * 0.9f, dim);
    ImGui::Dummy(ImVec2(0, S(2)));
    static int editing = -1;
    static char nb[64];
    for (int i = 0; i < (int)acc.list.size(); i++) {
      auto& A = acc.list[i];
      bool on = s ? i == s->account : i == acc.active;
      bool logged_out = A.usage.known && !A.usage.logged_in;
      ImGui::PushID(i);
      ImVec2 r0 = ImGui::GetCursorScreenPos();
      float rw = ImGui::GetContentRegionAvail().x, rh = S(64);
      bool rh_hov = ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(r0, ImVec2(r0.x + rw, r0.y + rh));
      auto* pdl = ImGui::GetWindowDrawList();
      pdl->AddRectFilled(r0, ImVec2(r0.x + rw, r0.y + rh), on ? accent_soft : rh_hov ? hover : 0, S(9));
      account_tile_button(i, ImVec2(r0.x + S(8), r0.y + S(9)), S(22));
      std::string sub = A.usage.email.empty() ? (logged_out ? "Not logged in" : "…")
                                              : store.cfg.value("redact", false)
                                                    ? A.usage.plan
                                                    : A.usage.email + (A.usage.plan.empty() ? "" : "  ·  " + A.usage.plan);
      pdl->AddText(F.ui, ts * 0.76f, ImVec2(r0.x + S(36), r0.y + S(10) + ts * 1.15f), dim, sub.c_str());
      float bx0 = r0.x + S(36), bw = rw - S(36) - S(14), by = r0.y + rh - S(14);
      auto pbar = [&](float x, float wdt, double pct, const char* lbl, double reset = 0) {
        bool past = reset > 0 && reset <= util::now();
        if (past && pct > 0) pct = 0;
        pdl->AddRectFilled(ImVec2(x, by), ImVec2(x + wdt, by + S(5)), alpha(text, 0.09f), S(3));
        if (pct >= 0)
          pdl->AddRectFilled(ImVec2(x, by), ImVec2(x + wdt * (float)std::clamp(pct / 100, 0.0, 1.0), by + S(5)),
                             usage_color(pct), S(3));
        char t[64];
        std::string left = reset > util::now() ? "  ·  " + util::fmt_duration(reset - util::now()) : "";
        snprintf(t, sizeof t, "%s %s%s", lbl, pct >= 0 ? (std::to_string((int)pct) + "%").c_str() : "–", left.c_str());
        pdl->AddText(F.ui, ts * 0.68f, ImVec2(x + wdt - ui::text_w(t, F.ui, ts * 0.68f), by - ts * 0.85f), faint, t);
      };
      pbar(bx0, bw * 0.48f, A.usage.five, "5h", A.usage.five_reset);
      pbar(bx0 + bw * 0.52f, bw * 0.48f, A.usage.week, "week", A.usage.week_reset);
      if (rh_hov && (A.usage.five_reset > util::now() || A.usage.week_reset > util::now())) {
        std::string tip;
        if (A.usage.five_reset > util::now())
          tip += "5-hour limit resets " + util::fmt_until(A.usage.five_reset) + ", at " + util::fmt_clock(A.usage.five_reset);
        if (A.usage.week_reset > util::now())
          tip += std::string(tip.empty() ? "" : "\n") + "Weekly limit resets " + util::fmt_until(A.usage.week_reset) + ", " +
                 util::fmt_date(A.usage.week_reset, "%a %H:%M");
        ui::tooltip(tip.c_str());
      }
      float fs = ts * 0.78f, bh = fs + S(8), x = r0.x + rw - S(8), y = r0.y + S(6);
      auto small = [&](const char* id, const char* lb, bool cur, const char* tip) {
        float w_ = ui::text_w(lb, F.medium, fs) + S(16);
        x -= w_;
        ImGui::SetCursorScreenPos(ImVec2(x, y));
        x -= S(5);
        ImGui::PushID(id);
        ImGui::PushFont(F.medium, fs);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(S(8), S(4)));
        bool hit = ui::button(lb, ImVec2(w_, bh), cur);
        ImGui::PopStyleVar();
        ImGui::PopFont();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ui::tooltip(tip);
        ImGui::PopID();
        return hit;
      };
      if (logged_out) {
        if (small("li", IC_SIGN_IN "  Log in", false, "Log this account in")) acc.login(i);
      } else if (multi()) {
        ImGui::BeginDisabled(!s);
        bool move = small("se", "Session", s && i == s->account, s ? "Move just this session to this account (the conversation carries over)" : "Moves one chat to this account. Open the chat first");
        ImGui::EndDisabled();
        if (move && s && i != s->account) switch_account(s, i), ImGui::CloseCurrentPopup();
        if (small("ac", "Account", i == acc.active, "Switch accounts: every new session starts on this one")) {
          acc.active = i;
          save_config();
        }
      }
      x -= S(22);
      ImGui::SetCursorScreenPos(ImVec2(x, y + (bh - S(22)) * 0.5f));
      if (ui::icon_button("ren", IC_PENCIL, "Rename", editing == i, fs)) {
        editing = editing == i ? -1 : i;
        snprintf(nb, sizeof nb, "%s", A.name.c_str());
      }
      ImGui::SetCursorScreenPos(ImVec2(r0.x + S(32), r0.y + S(5)));
      if (editing == i) {
        if (ImGui::IsWindowAppearing() || !ImGui::IsAnyItemActive()) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(x - r0.x - S(40));
        ImGui::PushFont(F.semi, ts * 0.9f);
        bool done = ImGui::InputText("##nm", nb, sizeof nb, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
        ImGui::PopFont();
        if (done || ImGui::IsItemDeactivatedAfterEdit()) {
          std::string n = util::trim(nb);
          if (!n.empty() && n != A.name) A.name = n, save_config();
          editing = -1;
        } else if (ImGui::IsItemDeactivated()) editing = -1;
      } else {
        pdl->AddText(F.semi, ts * 0.92f, ImVec2(r0.x + S(36), r0.y + S(10)), text, A.name.c_str());
      }
      ImGui::SetCursorScreenPos(ImVec2(r0.x, r0.y + rh + S(4)));
      ImGui::Dummy(ImVec2(rw, 0));
      ImGui::PopID();
    }
    ImGui::Separator();
    if (ui::menu_item(IC_REFRESH "  Refresh usage")) acc.poll_all();
    if (ui::menu_item(IC_SIGN_IN "  Log in / re-login this account")) acc.login(ai);
    if (ui::menu_item(IC_CHART "  Open usage dashboard")) view = View::Usage;
    if ((int)acc.list.size() < kMaxAccounts && ui::menu_item(IC_PLUS "  Add an account…")) open_settings("accounts");
    ImGui::EndPopup();
  }
  ImGui::PopStyleVar();
  ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + h));
  ImGui::Dummy(ImVec2(0, 0));
}

void App::draw_sidebar(float H) {
  float w = sidebar_w;
  ImGui::SetCursorPos(ImVec2(0, 0));
  ImGui::PushStyleColor(ImGuiCol_ChildBg, panel);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(12), S(12)));
  ImGui::BeginChild("##side", ImVec2(w, H), ImGuiChildFlags_AlwaysUseWindowPadding,
                    ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  auto* dl = ImGui::GetWindowDrawList();
  ImVec2 wp = ImGui::GetWindowPos();
  dl->AddLine(ImVec2(wp.x + w - 1, wp.y), ImVec2(wp.x + w - 1, wp.y + H), alpha(border, 0.7f));
  float ts = text_size();
  float aw = ImGui::GetContentRegionAvail().x;

  {
    ImVec2 p = ImGui::GetCursorScreenPos();
    float r = S(9);
    ImVec2 c(p.x + r + S(2), p.y + S(14));
    dl->AddQuadFilled(ImVec2(c.x, c.y - r), ImVec2(c.x + r, c.y), ImVec2(c.x, c.y + r), ImVec2(c.x - r, c.y), accent);
    dl->AddText(F.bold, ts * 1.12f, ImVec2(p.x + S(28), p.y + S(14) - ts * 0.58f), text, "CCDesk");
    ImGui::SetCursorScreenPos(ImVec2(p.x + aw - S(26), p.y + S(2)));
    if (ui::icon_button("hideleft", IC_CHEV_LEFT, "Hide sidebar (Ctrl+Shift+B)")) store.cfg["left_panel"] = false, save_config();
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy(ImVec2(aw, S(30)));
  }
  ImGui::Dummy(ImVec2(0, S(4)));
  auto nav_row_at = [&](ImDrawList* d, ImVec2 r0, float h, const PageLook& pl, bool on, bool hov) {
    if (on) d->AddRectFilled(r0, ImVec2(r0.x + aw, r0.y + h), alpha(pl.col, 0.15f), S(8)), d->AddRect(r0, ImVec2(r0.x + aw, r0.y + h), alpha(pl.col, 0.35f), S(8), 0, S(1));
    else if (hov) d->AddRectFilled(r0, ImVec2(r0.x + aw, r0.y + h), alpha(hover, 0.7f), S(8));
    float iw = ui::text_w(pl.icon, F.ui, ts * 0.92f), cy = r0.y + h * 0.5f;
    ui::dtext(d, ImVec2(r0.x + S(19) - iw * 0.5f, cy), pl.icon, F.ui, ts * 0.92f, on || hov ? pl.col : mix(pl.col, dim, 0.3f));
    ui::dtext(d, ImVec2(r0.x + S(38), cy), pl.name, on ? F.semi : F.medium, ts * 0.9f, on || hov ? text : mix(text, dim, 0.45f));
  };
  {
    ImVec2 r0 = ImGui::GetCursorScreenPos();
    float h = S(34);
    bool on = view == View::Chat;
    if (ImGui::InvisibleButton("##chatnav", ImVec2(aw, h))) view = View::Chat;
    nav_row_at(dl, r0, h, page_look(View::Chat), on, ImGui::IsItemHovered());
    int busy_n = 0, ask_n = 0;
    for (auto& sp : sessions) busy_n += sp->busy && sp->perms.empty(), ask_n += !sp->perms.empty();
    if (busy_n || ask_n) {
      std::string b = ask_n ? std::to_string(ask_n) + (ask_n == 1 ? " needs you" : " need you") : std::to_string(busy_n) + " working";
      ImU32 c = ask_n ? warn : accent;
      float bw = ui::text_w(b.c_str(), F.medium, ts * 0.74f) + S(14), bh = ts * 1.3f, cy = r0.y + h * 0.5f;
      ImVec2 q(r0.x + aw - bw - S(7), cy - bh * 0.5f);
      dl->AddRectFilled(q, ImVec2(q.x + bw, q.y + bh), alpha(c, 0.15f), bh * 0.5f);
      ui::dtext(dl, ImVec2(q.x + S(7), cy), b.c_str(), F.medium, ts * 0.74f, c);
    }
  }
  ImGui::Dummy(ImVec2(0, S(2)));
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(S(12), S(8)));
  if (ui::button(IC_PLUS "   New session", ImVec2(aw, 0), true)) new_session(project);
  if (ImGui::IsItemHovered()) ui::tooltip(("In " + project_label(project) + " (Ctrl+N)").c_str());
  remote::draw_pc_button(aw);
  update::draw_button(aw);
  ImGui::PopStyleVar();
  ImGui::Dummy(ImVec2(0, S(2)));

  {
    ImVec2 p = ImGui::GetCursorScreenPos();
    float h = S(46);
    std::string name = project == util::home() ? "Home" : project_label(project), path = util::tilde(project);
    bool click = ui::row("##proj", name.c_str(), {.icon = IC_FOLDER, .col = project_color(project), .card = true, .sub = path.c_str(), .w = aw, .h = h, .keep = S(16)});
    if (ImGui::IsItemHovered()) ui::tooltip("The project new sessions start in. Click for another one.");
    ui::dtext(dl, ImVec2(p.x + aw - S(24), p.y + h * 0.5f), IC_CHEV_DOWN, F.ui, ts * 0.68f, dim);
    if (click) ImGui::OpenPopup("##projpop");
    ImGui::SetNextWindowPos(ImVec2(p.x, p.y + h + S(4)));
    ImGui::SetNextWindowSize(ImVec2(S(340), 0));
    if (ImGui::BeginPopup("##projpop")) {
      static std::string filter;
      if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
      ui::search_box("##pf", "Find a project", &filter);
      ImGui::BeginChild("##pl", ImVec2(0, std::min(S(380), store.projects.size() * (S(42) + ImGui::GetStyle().ItemSpacing.y) + S(4))));
      ui::vscroll_only();
      for (auto& pr : store.projects) {
        if (!util::icontains(pr.path, filter)) continue;
        ImGui::PushID(pr.path.c_str());
        bool selp = pr.path == project;
        std::string pn = project_label(pr.path), pp = util::tilde(pr.path);
        if (ui::row("##p", pn.c_str(), {.icon = IC_FOLDER, .col = project_color(pr.path), .sel = selp, .sub = pp.c_str(), .h = S(42)})) {
          set_project(pr.path);
          view = View::Projects;
          ImGui::CloseCurrentPopup();
        }
        if (ImGui::BeginPopupContextItem()) {
          if (ui::menu_item("Remove from list")) store.remove_project(pr.path);
          ImGui::EndPopup();
        }
        ImGui::PopID();
      }
      ImGui::EndChild();
      ImGui::Separator();
      if (ui::menu_item(IC_PLUS "  New project…")) show_new_project = true;
      if (ui::menu_item(IC_FOLDER_OPEN "  Open folder…")) show_open_folder = true;
      ImGui::EndPopup();
    }
  }
  ImGui::Dummy(ImVec2(0, S(8)));

  int nav_n = 14 - (feat("ft_board") ? 0 : 1);
  bool recent_open = store.cfg.value("recent_open", false), dense = sessions.size() > 4;
  float room = ImGui::GetContentRegionAvail().y, gap = ImGui::GetStyle().ItemSpacing.y, open_row = dense ? S(42) : S(48) + gap;
  float rec_min = S(30) + (recent_open ? S(36) + 2 * S(42) : 0);
  auto nav_of = [&](int rows, float row) { return rows * row + S(32); };
  static float open_need = 0;
  float need = open_need > 0 ? open_need : S(30) + sessions.size() * open_row, six = S(30) + std::min<size_t>(sessions.size(), 6) * open_row;
  int nav_min = 3;
  while (nav_min > 1 && room - nav_of(nav_min, S(30)) - rec_min < six) nav_min--;
  float open_h = sessions.empty() ? 0 : std::max(S(80), std::min(need, room - nav_of(nav_min, S(30)) - rec_min));
  float nav_room = recent_open ? std::min(room - open_h - rec_min, (room - open_h) * 0.5f) : room - open_h - rec_min;
  float nav_row = nav_of(nav_n, S(30) + gap) <= nav_room ? S(30) + gap : S(30);
  float nav_h = nav_of(std::clamp((int)((nav_room - S(32)) / nav_row), nav_min, nav_n), nav_row);
  float nav_gap = std::clamp((nav_room - nav_of(nav_n, nav_row)) / 3, 0.0f, S(9));
  if (nav_gap < S(3)) nav_gap = 0;
  nav_h += nav_gap * 3;
  auto row = [&](const char* id, const std::string& title, const std::string& sub, bool selected, ImU32 pc, const char* icon, ImU32 dotc, ImU32 subc,
                 bool spin, bool closable, bool* close_clicked) {
    ImGui::PushID(id);
    ImVec2 r0 = ImGui::GetCursorScreenPos();
    float rw = ImGui::GetContentRegionAvail().x, rh = dense ? S(40) : S(46);
    if (closable) ImGui::SetNextItemAllowOverlap();  // so the close button on top gets its clicks
    bool click = ImGui::InvisibleButton("r", ImVec2(rw, rh));
    bool hov = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
               ImGui::IsMouseHoveringRect(r0, ImVec2(r0.x + rw, r0.y + rh));
    auto* ldl = ImGui::GetWindowDrawList();
    if (selected) ldl->AddRectFilled(r0, ImVec2(r0.x + rw, r0.y + rh), alpha(pc, 0.15f), S(9)), ldl->AddRect(r0, ImVec2(r0.x + rw, r0.y + rh), alpha(pc, 0.4f), S(9), 0, S(1));
    else if (hov) ldl->AddRectFilled(r0, ImVec2(r0.x + rw, r0.y + rh), alpha(hover, 0.7f), S(9));
    float t = dense ? S(25) : S(29), cy = r0.y + rh * 0.5f, tx = r0.x + S(7) + t + S(10);
    if (spin) ui::busy_tile(ldl, ImVec2(r0.x + S(7), cy - t * 0.5f), t, pc);
    else ui::tile_at(ldl, ImVec2(r0.x + S(7), cy - t * 0.5f), t, icon, dotc ? dotc : pc);
    float maxw = rw - (tx - r0.x) - (closable && hov ? S(28) : S(8));
    ui::dtext(ldl, ImVec2(tx, cy - ts * 0.54f), title.c_str(), selected ? F.semi : F.medium, ts * 0.88f, selected || hov ? text : mix(text, dim, 0.2f), maxw);
    ui::dtext(ldl, ImVec2(tx, cy + ts * 0.58f), sub.c_str(), F.ui, ts * 0.74f, subc, maxw);
    if (closable && hov) {
      ImGui::SetCursorScreenPos(ImVec2(r0.x + rw - S(26), r0.y + (rh - S(22)) * 0.5f));
      if (ImGui::InvisibleButton("x", ImVec2(S(22), S(22)))) *close_clicked = true;
      ldl->AddText(F.ui, ts * 0.8f, ImVec2(r0.x + rw - S(21), r0.y + (rh - ts * 0.8f) * 0.5f),
                   ImGui::IsItemHovered() ? text : faint, IC_TIMES);
      if (ImGui::IsItemHovered()) ui::tooltip("Close (stops this Claude process)");
    }
    ImGui::SetCursorScreenPos(ImVec2(r0.x, r0.y + rh + (dense ? S(2) - gap : S(2))));
    ImGui::Dummy(ImVec2(0, 0));
    ImGui::PopID();
    return click && !(close_clicked && *close_clicked);
  };

  if (!sessions.empty()) {
    ImGui::BeginChild("##open", ImVec2(aw, open_h), ImGuiChildFlags_None);
    ImGui::SetScrollX(0), ImGui::GetCurrentWindow()->ScrollMax.x = 0;  // trackpads send some sideways wheel too
    ui::text("Open chats", F.semi, ts * 0.8f, dim);
    ImGui::Dummy(ImVec2(0, S(2)));
    for (int i = 0; i < (int)sessions.size(); i++) {
      auto* s = sessions[i].get();
      std::string sub;
      const char* icon = IC_COMMENT;
      ImU32 dc = 0, sc = faint;
      if (!s->perms.empty()) {
        sub = s->perms.front().tool == "AskUserQuestion" ? "Asks you something" : "Needs your OK", icon = IC_BELL, dc = sc = warn;
      } else if (s->retired && !s->retired_to.empty()) {
        sub = s->bg_live.empty() ? "Handed over, closes by itself" : "Finishes a background job, then closes", icon = IC_FORWARD, dc = faint;
      } else if (s->busy) {
        sub = chat_doing(s), sc = dim;
      } else if (!s->alive) {
        sub = s->fatal.empty() ? "Stopped" : "Its program ended", icon = s->fatal.empty() ? IC_PAUSE : IC_WARN, dc = s->fatal.empty() ? faint : bad;
      } else if (s->unread && i != current) {
        sub = "Finished, not read yet", icon = IC_CHECK, dc = sc = ok;
      } else sub = project_label(s->cwd) + (multi() ? "  ·  " + acc.list[std::clamp(s->account, 0, (int)acc.list.size() - 1)].name : "");
      bool close = false;
      ImVec2 row0 = ImGui::GetCursorScreenPos();
      float row_w = ImGui::GetContentRegionAvail().x;
      if (row(s->id.c_str(), s->title.empty() ? "New session" : s->title, sub, i == current && view == View::Chat, project_color(s->cwd), icon, dc, sc,
              s->busy && s->perms.empty(), true, &close))
        select(s);
      static std::string at;
      if (i == current && at != s->id) at = s->id, ImGui::SetScrollHereY(0.5f);
      if (close) {
        if (!close_with_docs(s)) close_session(i);
        break;
      }
      ImGui::PushID(s->id.c_str());
      if (ImGui::IsMouseReleased(ImGuiMouseButton_Right) && ImGui::IsWindowHovered() &&
          ImGui::IsMouseHoveringRect(row0, ImVec2(row0.x + row_w, row0.y + (dense ? S(40) : S(46)))))
        ImGui::OpenPopup("##openctx");
      bool ctx_close = false;
      if (ImGui::BeginPopup("##openctx")) {
        if (ui::menu_item(IC_PENCIL "  Rename…")) ask_rename(s->id, s->title);
        if (ui::menu_item(IC_COPY "  Copy session id")) util::set_clipboard(s->id);
        ctx_close = ui::menu_item(IC_TIMES "  Close");
        ImGui::EndPopup();
      }
      ImGui::PopID();
      if (ctx_close) {
        if (!close_with_docs(s)) close_session(i);
        break;
      }
    }
    open_need = ImGui::GetCursorPosY() + S(4);
    ImGui::EndChild();
  }

  static std::string search;
  static double last_list = 0;
  static std::vector<SessionInfo> recent;
  static std::string listed_for;
  if (recent_open && (listed_for != project || ImGui::GetTime() - last_list > 5.0)) {
    recent = store.sessions_of(project);
    listed_for = project;
    last_list = ImGui::GetTime();
  }
  {
    ImVec2 r0 = ImGui::GetCursorScreenPos();
    if (ImGui::InvisibleButton("##recent", ImVec2(aw, S(24)))) store.cfg["recent_open"] = !recent_open, save_config();
    ImU32 c = ImGui::IsItemHovered() ? text : dim;
    dl->AddText(F.ui, ts * 0.65f, ImVec2(r0.x + S(1), r0.y + (S(24) - ts * 0.65f) * 0.5f), c, recent_open ? IC_CHEV_DOWN : IC_CHEV_RIGHT);
    dl->AddText(F.semi, ts * 0.8f, ImVec2(r0.x + S(16), r0.y + (S(24) - ts * 0.8f) * 0.5f), c, "Recent in this project");
  }
  if (recent_open) {
  ImGui::BeginChild("##lists", ImVec2(aw, std::max(S(40), H - nav_h - ImGui::GetCursorPosY() - ImGui::GetStyle().ItemSpacing.y)), ImGuiChildFlags_None);
  ImGui::SetScrollX(0), ImGui::GetCurrentWindow()->ScrollMax.x = 0;
  ui::search_box("##ss", "Name, #tag, folder, archived", &search);
  ImGui::Dummy(ImVec2(0, S(2)));
  int shown = 0;
  for (auto& si : recent) {
    if (find(si.id)) continue;
    std::string title = !si.title.empty() ? si.title : si.first_prompt;
    auto mit = store.meta.find(si.id);
    const SessionMeta* sm = mit == store.meta.end() ? nullptr : &mit->second;
    bool tag_hit = false;
    if (sm && !search.empty())
      for (auto& t : sm->tags)
        if (util::icontains("#" + t, search) || util::icontains(t, search)) tag_hit = true;
    if (sm && !sm->folder.empty() && util::icontains(sm->folder, search)) tag_hit = true;
    if (sm && sm->archived && !util::icontains("archived", search) && !tag_hit) continue;
    if (!search.empty() && !tag_hit && !util::icontains(title, search) && !util::icontains(si.first_prompt, search) &&
        !util::icontains("archived", search))
      continue;
    double age = util::now() - si.mtime;
    std::string when = age < 3600 ? std::to_string((int)(age / 60)) + "m ago"
                       : age < 86400 ? std::to_string((int)(age / 3600)) + "h ago"
                                     : util::fmt_date(si.mtime, "%b %d");
    auto& m = store.meta.count(si.id) ? store.meta[si.id] : store.session_meta(si.id);
    std::string sub = when;
    if (m.handoff) sub += "  ·  " IC_HANDSHAKE " handoff";
    if (!m.folder.empty()) sub += "  ·  " IC_FOLDER " " + m.folder;
    for (auto& t : m.tags) sub += "  #" + t;
    if (m.archived) sub += "  ·  archived";
    if (row(si.id.c_str(), title, sub, false, project_color(project), IC_COMMENT, 0, faint, false, false, nullptr)) open_session(si);
    if (ImGui::BeginPopupContextItem(si.id.c_str())) {
      if (ui::menu_item(IC_PLAY "  Open")) open_session(si);
      if (ui::menu_item(m.archived ? IC_ARCHIVE "  Unarchive" : IC_ARCHIVE "  Archive")) {
        m.archived = !m.archived;
        save_config();
      }
      if (ui::menu_item(IC_PENCIL "  Rename…")) {
        rename_target_id = si.id;
        snprintf(rename_buf, sizeof rename_buf, "%s", title.c_str());
        show_rename = true;
      }
      if (ui::menu_item(IC_TERMINAL "  Open in terminal")) {
        resume_in_terminal(si.cwd, si.id, store.session_meta(si.id).account);
      }
      if (ui::menu_item(IC_COPY "  Copy session id")) util::set_clipboard(si.id);
      ImGui::EndPopup();
    }
    if (++shown > 200) break;
  }
  if (shown == 0) ui::text(search.empty() ? "No sessions yet." : "No matches.", F.ui, ts * 0.85f, faint);
  ImGui::EndChild();
  }

  ImGui::SetCursorPosY(H - nav_h);
  ImGui::Separator();
  ImGui::Dummy(ImVec2(0, S(4)));
  ImGui::BeginChild("##nav", ImVec2(aw, ImGui::GetContentRegionAvail().y), ImGuiChildFlags_None);
  aw = ImGui::GetContentRegionAvail().x;
  ImGui::SetScrollX(0), ImGui::GetCurrentWindow()->ScrollMax.x = 0;
  const View navs[] = {View::Today, View::Board, View::Projects, View::Models, View::Search, View::Library, View::Usage, View::Agents, View::Commands, View::Plugins, View::Machines, View::Settings, View::Help};
  for (View v : navs) {
    if (v == View::Board && !feat("ft_board")) continue;
    if (nav_gap > 0 && (v == View::Library || v == View::Machines)) {
      ImVec2 g = ImGui::GetCursorScreenPos();
      ImGui::SetCursorScreenPos(ImVec2(g.x, g.y + nav_gap - gap));
      ImGui::Dummy(ImVec2(0, 0));
    }
    ImGui::PushID((int)v);
    ImVec2 r0 = ImGui::GetCursorScreenPos();
    if (ImGui::InvisibleButton("n", ImVec2(aw, S(28)))) view = v;
    bool nh = ImGui::IsItemHovered();
    if (nh) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    nav_row_at(ImGui::GetWindowDrawList(), r0, S(28), page_look(v), view == v, nh);
    ImGui::SetCursorScreenPos(ImVec2(r0.x, r0.y + nav_row - gap));
    ImGui::Dummy(ImVec2(0, 0));
    ImGui::PopID();
  }
  ImGui::EndChild();
  ImGui::EndChild();
  ImGui::PopStyleVar();
  ImGui::PopStyleColor();
}

void App::draw_welcome(float w, float h) {
  ImGui::BeginChild("##welcome", ImVec2(w, h), ImGuiChildFlags_None);
  ui::vscroll_only();
  float ts = text_size();
  float cw = std::min(w - S(80), S(760));
  float x0 = (w - cw) * 0.5f;
  ImGui::SetCursorPos(ImVec2(x0, std::max(S(40), h * 0.16f)));
  ImGui::BeginGroup();
  ui::text("What should we work on?", F.bold, ts * 2.0f);
  ImGui::Dummy(ImVec2(0, S(2)));
  std::string sub = "New session in " + util::tilde(project) + (multi() ? " on " + acc.list[acc.active].name : "");
  ui::text(sub.c_str(), F.ui, ts * 0.95f, dim);
  ImGui::Dummy(ImVec2(0, S(14)));

  static Composer wc;
  ImGui::PushStyleColor(ImGuiCol_FrameBg, panel2);
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(S(16), S(14)));
  ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, S(14));
  ImGui::PushFont(F.ui, ts * 1.02f);
  if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
  bool enter = ImGui::IsKeyPressed(ImGuiKey_Enter) && !ImGui::GetIO().KeyShift;
  ImGui::InputTextMultiline("##wc", &wc.text, ImVec2(cw, S(130)), ImGuiInputTextFlags_WordWrap);
  bool active = ImGui::IsItemActive() || ImGui::IsItemFocused();
  ImGui::PopFont();
  ImGui::PopStyleVar(2);
  ImGui::PopStyleColor();
  if (active && enter && !util::trim(wc.text).empty()) {
    std::string t = util::trim(wc.text);
    wc.text.clear();
    new_session(project, t);
  }
  ImGui::Dummy(ImVec2(0, S(6)));
  if (ui::button(IC_SEND "  Start", ImVec2(0, 0), true, !util::trim(wc.text).empty())) {
    std::string t = util::trim(wc.text);
    wc.text.clear();
    new_session(project, t);
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ui::tooltip("Enter starts it too. Shift+Enter: a new line");
  ImGui::Dummy(ImVec2(0, S(26)));

  float qw = (cw - S(24)) / 3;
  struct Q {
    const char* icon;
    const char* title;
    const char* sub;
    int act;
  } qs[] = {{IC_PLUS, "New project", "Folder, git, CLAUDE.md", 0},
            {IC_FOLDER_OPEN, "Open folder", "Use any existing folder", 1},
            {IC_FORWARD, "Pick up last session", "Fresh context + handoff", 2}};
  for (int i = 0; i < 3; i++) {
    if (i) ImGui::SameLine(0, S(12));
    ImGui::PushID(i);
    ImVec2 p = ImGui::GetCursorScreenPos();
    bool c = ImGui::InvisibleButton("q", ImVec2(qw, S(84)));
    bool hov = ImGui::IsItemHovered();
    auto* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + qw, p.y + S(84)), hov ? panel2 : panel, S(12));
    dl->AddRect(p, ImVec2(p.x + qw, p.y + S(84)), hov ? alpha(accent, 0.5f) : border, S(12));
    dl->AddText(F.ui, ts * 1.1f, ImVec2(p.x + S(16), p.y + S(14)), accent, qs[i].icon);
    dl->AddText(F.semi, ts * 0.95f, ImVec2(p.x + S(16), p.y + S(14) + ts * 1.5f), text, qs[i].title);
    dl->AddText(F.ui, ts * 0.78f, ImVec2(p.x + S(16), p.y + S(14) + ts * 2.75f), dim, qs[i].sub);
    if (c) {
      if (qs[i].act == 0) show_new_project = true;
      else if (qs[i].act == 1) show_open_folder = true;
      else {
        auto list = store.sessions_of(project);
        if (list.empty()) toast("No previous session in this project.", warn);
        else {
          Session* s = open_session(list[0]);
          ask_fresh(s);
        }
      }
    }
    ImGui::PopID();
  }
  ImGui::Dummy(ImVec2(0, S(26)));
  auto list = store.sessions_of(project);
  if (!list.empty()) {
    ui::text("Recent sessions", F.semi, ts * 0.95f);
    ImGui::Dummy(ImVec2(0, S(4)));
    int n = 0;
    for (auto& si : list) {
      if (n++ >= 6) break;
      ImGui::PushID(si.id.c_str());
      ImVec2 p = ImGui::GetCursorScreenPos();
      bool c = ImGui::InvisibleButton("s", ImVec2(cw, S(42)));
      auto* dl = ImGui::GetWindowDrawList();
      if (ImGui::IsItemHovered()) dl->AddRectFilled(p, ImVec2(p.x + cw, p.y + S(42)), panel2, S(9));
      std::string t = !si.title.empty() ? si.title : si.first_prompt;
      dl->AddText(F.ui, ts * 0.9f, ImVec2(p.x + S(12), p.y + (S(42) - ts * 0.9f) * 0.5f), dim, IC_COMMENT);
      dl->AddText(F.medium, ts * 0.92f, ImVec2(p.x + S(40), p.y + (S(42) - ts * 0.92f) * 0.5f), text,
                  util::ellipsize(t, 80).c_str());
      std::string when = util::fmt_date(si.mtime, "%b %d, %H:%M");
      dl->AddText(F.ui, ts * 0.78f,
                  ImVec2(p.x + cw - ui::text_w(when.c_str(), F.ui, ts * 0.78f) - S(12), p.y + (S(42) - ts * 0.78f) * 0.5f),
                  faint, when.c_str());
      if (c) open_session(si);
      ImGui::PopID();
    }
  }
  ImGui::EndGroup();
  ImGui::Dummy(ImVec2(0, S(40)));
  ImGui::EndChild();
}

static void modal_begin(const char* id, float w) {
  ImGui::SetNextWindowSize(ImVec2(w, 0));
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(22), S(18)));
}

void App::draw_modals() {
  float ts = text_size();
  draw_bestof_modal();
  draw_agent_watch();
  draw_image_viewer();
  draw_timeline_modal();
  if (show_new_project) {
    show_new_project = false;
    show_wizard = true;
  }
  draw_project_wizard();
  draw_swarm_modal();
  draw_picker();
  draw_annotator();
  draw_fill_modal();
  draw_progress_window();
  draw_action_log();
  draw_palette();
  draw_model_window();
  draw_guard_modal();
  draw_research_modal();
  draw_overnight_modal();
  draw_goal_modal();
  draw_review_modal();
  draw_quick_answer();
  draw_recovery_modal();
  draw_preview_window();
  draw_diff_window();
  draw_pr_merge_modal();
  draw_cloud_modal();

  if (show_open_folder) {
    ImGui::OpenPopup("Open folder");
    show_open_folder = false;
  }
  modal_begin("Open folder", S(600));
  if (ImGui::BeginPopupModal("Open folder", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoTitleBar)) {
    static std::string dir;
    if (ImGui::IsWindowAppearing()) dir = util::is_dir(project) ? util::dirname(project) : util::home();
    ui::dialog_head(IC_FOLDER_OPEN, ui::tint(0), "Open a folder");
    ImGui::SetNextItemWidth(-1);
    ImGui::InputText("##dir", &dir);
    ImGui::BeginChild("##dl", ImVec2(-1, S(320)));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(S(8), S(2)));
    std::string here = util::is_dir(util::expand(dir)) ? util::expand(dir) : dir, go;
    float rh = text_size() * 2.2f;
    if (here != "/" && ui::row("..", "Up one folder", {.icon = IC_ARROW_UP, .col = dim, .h = rh})) go = util::dirname(here);
    int shown = 0;
    for (auto& n : util::list_dir(here)) {
      if (n.starts_with(".")) continue;
      std::string p = here + (here.ends_with("/") ? "" : "/") + n;
      if (!util::is_dir(p)) continue;
      bool known = std::any_of(store.projects.begin(), store.projects.end(), [&](auto& x) { return x.path == p; });
      shown++;
      if (ui::row(n.c_str(), n.c_str(), {.icon = IC_FOLDER, .col = known ? project_color(p) : dim, .right = util::exists(p + "/.git") ? IC_BRANCH "  git" : "", .h = rh})) go = p;
    }
    if (!shown) ui::empty(IC_FOLDER_OPEN, "No folders in here", "Open this one, or go up.", ui::tint(0));
    if (!go.empty()) dir = go;
    ImGui::PopStyleVar();
    ImGui::EndChild();
    ImGui::Dummy(ImVec2(0, S(6)));
    bool ok_dir = util::is_dir(util::expand(dir));
    if (ui::button("Open this folder", ImVec2(S(170), 0), true, ok_dir)) {
      std::string p = util::expand(dir);
      while (p.size() > 1 && p.back() == '/') p.pop_back();
      store.add_project(p);
      set_project(p);
      ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ui::ghost_button("Cancel") || ui::esc()) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
  }
  ImGui::PopStyleVar();

  if (show_billing) {
    ImGui::OpenPopup("Billing");
    show_billing = false;
  }
  modal_begin("Billing", S(540));
  if (ImGui::BeginPopupModal("Billing", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoTitleBar)) {
    auto& a = acc.list[billing_account];
    ui::dialog_head(IC_CARD, ui::tint(3), ("Billing of " + a.name).c_str(),
                    "Claude Code can't see your invoices, so the renewal date is estimated from when the subscription started. Correct it here if it's off.");
    ImGui::Dummy(ImVec2(0, S(4)));
    sui::page_begin(*this, ImGui::GetContentRegionAvail().x);
    sui::group();
    if (sui::row("Paid", nullptr, S(200))) {
      int cyc = a.billing.cycle == "annual";
      const char* cyc_l[] = {"Monthly", "Annual"};
      if (ui::segmented("cyc", &cyc, cyc_l, 2, S(200))) a.billing.cycle = cyc ? "annual" : "monthly";
      sui::row_end();
    }
    if (sui::row("Day of the month it renews", "0: CCDesk works it out.", S(130))) {
      ImGui::InputInt("##day", &a.billing.day_override);
      a.billing.day_override = std::clamp(a.billing.day_override, 0, 31);
      sui::row_end();
    }
    if (sui::row("Price each time, in dollars", nullptr, S(130))) {
      ImGui::InputDouble("##price", &a.billing.price, 0, 0, "%.2f");
      sui::row_end();
    }
    if (sui::row("Note", nullptr, S(270))) {
      ui::input_hint("##note", "Which card, which plan…", &a.billing.note);
      sui::row_end();
    }
    sui::page_end();
    ImGui::Dummy(ImVec2(0, S(10)));
    if (ui::button("Save", ImVec2(S(120), 0), true)) {
      save_config();
      ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ui::ghost_button(IC_EXTERNAL "  Open billing page")) util::open_url("https://claude.ai/settings/billing");
    ImGui::EndPopup();
  }
  ImGui::PopStyleVar();

  draw_close_ask();
  draw_next_modal();
  if (show_rename) {
    ImGui::OpenPopup("Rename session");
    show_rename = false;
  }
  modal_begin("Rename session", S(460));
  if (ImGui::BeginPopupModal("Rename session", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoTitleBar)) {
    ui::dialog_head(IC_PENCIL, ui::tint(0), "Rename session");
    ImGui::Dummy(ImVec2(0, S(2)));
    ImGui::SetNextItemWidth(-1);
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    bool enter = ImGui::InputText("##rn", rename_buf, sizeof rename_buf, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::Dummy(ImVec2(0, S(4)));
    if (ui::button("Rename", ImVec2(S(120), 0), true) || enter) {
      std::string t = util::trim(rename_buf);
      if (Session* s = find(rename_target_id)) {
        rename_live(s, t);
      } else {
        for (auto& si : store.sessions_of(project))
          if (si.id == rename_target_id) store.rename_session(si, t);
      }
      ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ui::ghost_button("Cancel") || ui::esc()) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
  }
  ImGui::PopStyleVar();

  if (show_select) {
    ImGui::OpenPopup("Select text");
    show_select = false;
  }
  ImGui::SetNextWindowSize(ImVec2(S(820), S(560)), ImGuiCond_Appearing);
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  if (ui::begin_dialog("Select text")) {
    ui::dialog_head(IC_COPY, ui::tint(5), "Message text");
    ui::info("Drag to select, then Ctrl+C to copy. Ctrl+A selects everything.");
    ImGui::PushFont(F.mono, ts * 0.9f);
    ImGui::InputTextMultiline("##sel", &select_text, ImVec2(-1, ImGui::GetContentRegionAvail().y - S(48)),
                              ImGuiInputTextFlags_ReadOnly);
    ImGui::PopFont();
    if (ui::button(IC_COPY "  Copy all", ImVec2(0, 0), true)) util::set_clipboard(select_text);
    ImGui::SameLine();
    if (ui::ghost_button("Close") || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
  }
}

void App::draw_toasts(float W, float H) {
  double now = ImGui::GetTime();
  std::erase_if(toasts, [&](auto& t) { return t.until < now; });
  float y = H - S(24);
  auto* dl = ImGui::GetForegroundDrawList();
  float ts = text_size() * 0.9f;
  for (auto it = toasts.rbegin(); it != toasts.rend(); ++it) {
    float tw = ui::text_w(it->text.c_str(), F.medium, ts) + S(44);
    float th = ts + S(22);
    float a = std::min(1.0f, (float)(it->until - now) * 2.0f);
    ImVec2 p(W - tw - S(24), y - th);
    dl->AddRectFilled(ImVec2(p.x + S(2), p.y + S(4)), ImVec2(p.x + tw + S(2), p.y + th + S(4)),
                      IM_COL32(0, 0, 0, (int)(90 * a)), S(10));
    dl->AddRectFilled(p, ImVec2(p.x + tw, p.y + th), alpha(panel2, a), S(10));
    dl->AddRect(p, ImVec2(p.x + tw, p.y + th), alpha(border, a), S(10));
    dl->AddCircleFilled(ImVec2(p.x + S(18), p.y + th * 0.5f), S(4), alpha(it->color, a));
    dl->AddText(F.medium, ts, ImVec2(p.x + S(32), p.y + S(11)), alpha(text, a), it->text.c_str());
    y -= th + S(8);
  }
}
