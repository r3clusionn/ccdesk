#include "settings_ui.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "imgui_internal.h"
#include "imgui_stdlib.h"

using namespace theme;

std::vector<std::string> terminal_cmd(const std::string& title, const std::string& script);

static const unsigned char kSchema_raw[] = {
#embed "settings-schema.json"
    , 0};
static const char* kSchema = (const char*)kSchema_raw;

namespace {
const json& schema() {
  static json s = [] {
    try {
      return json::parse(kSchema);
    } catch (...) {
      return json::object();
    }
  }();
  return s;
}

std::string jstr(const json& j, const char* k) {
  auto it = j.find(k);
  return (it != j.end() && it->is_string()) ? it->get<std::string>() : "";
}

struct ScopeDoc {
  std::string path;
  ojson doc = ojson::object();
  bool dirty = false;
  double loaded_mtime = -1;
};

std::string scope_path(int scope, const std::string& project) {
  if (scope == 0) return util::home() + "/.claude/settings.json";
  if (scope == 1) return project + "/.claude/settings.json";
  return project + "/.claude/settings.local.json";
}

std::map<std::string, ScopeDoc> g_docs;

ScopeDoc& scope_doc(int scope, const std::string& project) {
  std::string p = scope_path(scope, project);
  auto& d = g_docs[p];
  double mt = util::mtime(p);
  if (!d.dirty && mt != d.loaded_mtime) {
    d.path = p;
    d.doc = util::read_ojson(p).value_or(ojson::object());
    if (!d.doc.is_object()) d.doc = ojson::object();
    d.loaded_mtime = mt;
  }
  return d;
}

// Primary JSON-schema type of a property (resolving simple anyOf / oneOf).
std::string prop_type(const json& p) {
  if (p.contains("enum")) return "enum";
  if (p.contains("type")) {
    if (p["type"].is_string()) return p["type"];
    if (p["type"].is_array() && !p["type"].empty()) return p["type"][0];
  }
  for (auto k : {"anyOf", "oneOf"})
    if (p.contains(k))
      for (auto& alt : p[k]) {
        std::string t = prop_type(alt);
        if (!t.empty()) return t == "enum" ? "enum" : t;
      }
  return "json";
}

json prop_enum(const json& p) {
  if (p.contains("enum")) return p["enum"];
  for (auto k : {"anyOf", "oneOf"})
    if (p.contains(k))
      for (auto& alt : p[k])
        if (alt.contains("enum")) return alt["enum"];
  return json::array();
}

bool common_key(const std::string& k) {
  static const char* c[] = {"model", "effortLevel", "outputStyle", "alwaysThinkingEnabled", "autoCompactEnabled",
                            "includeCoAuthoredBy", "cleanupPeriodDays", "language", "autoMemoryEnabled",
                            "fallbackModel", "showThinkingSummaries", "theme", "verbose", "env", "statusLine",
                            "respectGitignore", "fastMode", "spinnerTipsEnabled", "showTurnDuration"};
  for (auto x : c)
    if (k == x) return true;
  return false;
}

}  // namespace

namespace {
struct Kit {
  App* app = nullptr;
  std::string q;
  std::vector<std::string> words;
  const char *sec = "", *sec_icon = "";
  int sec_tint = 0;
  bool sec_shown = false, open = false, dirty = false;
  std::string title, tip;
  int rows = 0, found = 0;
  float w = 0, rh = 0;
  ImVec2 p0, rp;
  ImDrawListSplitter sp;
  ImFont* lf = nullptr;
  ImU32 lc = 0;
  bool label_click = false;
  std::string go;
  const char* icon = nullptr;
  ImU32 icon_col = 0;
} K;

bool match(const char* label, const char* tip, const char* words) {
  if (K.words.empty()) return true;
  std::string hay = util::lower(std::string(K.sec) + " " + K.title + " " + (label ? label : "") + " " + (tip ? tip : "") + " " + (words ? words : ""));
  for (auto& w : K.words)
    if (hay.find(w) == std::string::npos) return false;
  K.found++;
  return true;
}

void open_card() {
  if (!K.open) {
    if (sui::searching() && !K.sec_shown) {
      K.sec_shown = true;
      ui::heading(K.sec, ui::tint(K.sec_tint), K.sec_icon);
      if (ImGui::IsItemHovered()) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (ImGui::IsMouseClicked(0)) K.go = K.sec;
      }
    } else if (!K.title.empty()) {
      ui::heading(K.title.c_str(), K.icon_col, K.icon);
      if (!K.tip.empty()) ui::info(K.tip.c_str());
    }
    K.p0 = ImGui::GetCursorScreenPos();
    K.sp.Split(ImGui::GetWindowDrawList(), 2);
    K.sp.SetCurrentChannel(ImGui::GetWindowDrawList(), 1);
    K.open = true, K.rows = 0;
  }
  if (K.rows++) {
    float y = std::floor(ImGui::GetCursorScreenPos().y);
    ImGui::GetWindowDrawList()->AddLine(ImVec2(K.p0.x + S(16), y), ImVec2(K.p0.x + K.w - S(16), y), alpha(border, 0.7f), 1);
  }
}

void show_tip(const char* tip) {
  ImGui::SetNextWindowSize(ImVec2(S(340), 0));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(11), S(9)));
  ImGui::BeginTooltip();
  ImGui::PushTextWrapPos(S(318));
  ui::text(tip, F.ui, text_size() * 0.85f);
  ImGui::PopTextWrapPos();
  ImGui::EndTooltip();
  ImGui::PopStyleVar();
}
}  // namespace

namespace sui {
bool searching() { return !K.words.empty(); }
float width() { return K.w - S(32); }
void touch() { K.dirty = true; }
void label_style(ImFont* f, ImU32 col) { K.lf = f, K.lc = col; }

void end_group() {
  K.title.clear(), K.tip.clear(), K.icon = nullptr, K.icon_col = 0;
  if (!K.open) return;
  K.open = false;
  ImGui::Dummy(ImVec2(0, 0));
  ImVec2 q(K.p0.x + K.w, ImGui::GetCursorScreenPos().y - ImGui::GetStyle().ItemSpacing.y);
  auto* dl = ImGui::GetWindowDrawList();
  K.sp.SetCurrentChannel(dl, 0);
  dl->AddRectFilled(K.p0, q, panel, S(12));
  dl->AddRect(K.p0, q, border, S(12), 0, S(1));
  K.sp.Merge(dl);
  ImGui::Dummy(ImVec2(0, 0));
}

void group(const char* title, const char* tip, const char* icon, ImU32 col) {
  end_group();
  K.title = title ? title : "", K.tip = tip ? tip : "", K.icon = icon, K.icon_col = col;
}

void page_begin(App& app, float w) { K.app = &app, K.w = w, K.words.clear(), K.sec = "", K.sec_shown = false; }
void page_end() {
  end_group();
  if (K.dirty && !ImGui::IsAnyItemActive()) K.dirty = false, K.app->save_config();
}

bool row(const char* label, const char* tip, float cw, const char* words) {
  ImFont* f = K.lf ? K.lf : F.medium;
  ImU32 lc = K.lc ? K.lc : text;
  K.lf = nullptr, K.lc = 0;
  if (!match(label, tip, words)) return false;
  open_card();
  float ts = text_size(), fh = ImGui::GetFrameHeight(), h = fh + S(15), fs = ts * (f == F.mono || f == F.mono_bold ? 0.84f : 0.92f);
  bool has_tip = tip && *tip;
  ImVec2 p = ImGui::GetCursorScreenPos();
  auto* dl = ImGui::GetWindowDrawList();
  cw = std::min(cw, K.w - S(32) - S(110));
  float lw = K.w - S(32) - cw - S(14) - (has_tip ? ts * 1.3f : 0);
  std::string l = ui::fit(label, f, fs, lw);
  float tw = ui::text_w(l.c_str(), f, fs), cy = p.y + h * 0.5f;
  ui::dtext(dl, ImVec2(p.x + S(16), cy), l.c_str(), f, fs, lc);
  ImGui::PushID((std::string(K.sec) + K.title + label).c_str());
  ImGui::SetCursorScreenPos(ImVec2(p.x + S(16), p.y + (h - fh) * 0.5f));
  K.label_click = ImGui::InvisibleButton("##label", ImVec2(std::max(1.0f, tw + (has_tip ? ts * 1.3f : 0)), fh));
  if (has_tip) {
    bool hov = ImGui::IsItemHovered();
    ui::dtext(dl, ImVec2(p.x + S(16) + tw + S(8), cy), IC_INFO, F.ui, ts * 0.78f, hov ? accent : faint);
    if (hov) show_tip(tip);
  }
  ImGui::SetCursorScreenPos(ImVec2(p.x + K.w - S(16) - cw, p.y + (h - fh) * 0.5f));
  ImGui::SetNextItemWidth(cw);
  K.rp = p, K.rh = h;
  return true;
}

void row_end() {
  ImGui::PopID();
  ImGui::SetCursorScreenPos(ImVec2(K.rp.x, K.rp.y + K.rh));
}

bool block(const char* label, const char* tip, const char* words) {
  if (!match(label, tip, words)) return false;
  open_card();
  ImVec2 p = ImGui::GetCursorScreenPos();
  K.rp = p;
  ImGui::PushID((std::string(K.sec) + K.title + (label ? label : "")).c_str());
  ImGui::SetCursorScreenPos(ImVec2(p.x + S(16), p.y + S(12)));
  ImGui::BeginGroup();
  ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width());
  if (label && *label) {
    ui::text(label, F.medium, text_size() * 0.92f);
    ui::info(tip);
  }
  return true;
}

void block_end() {
  ImGui::PopTextWrapPos();
  ImGui::EndGroup();
  float y = ImGui::GetItemRectMax().y;
  ImGui::PopID();
  ImGui::SetCursorScreenPos(ImVec2(K.rp.x, y + S(12)));
}

bool sw(const char* label, bool* v, const char* tip, const char* words) {
  if (!row(label, tip, text_size() * 1.32f * 1.8f, words)) return false;
  bool ch = ui::toggle("t", v);
  if (K.label_click && !ch) *v = !*v, ch = true;
  row_end();
  return ch;
}
bool flag_in(json& obj, const char* label, const char* key, bool def, const char* tip, const char* words) {
  bool v = def;
  if (auto it = obj.find(key); it != obj.end() && it->is_boolean()) v = it->get<bool>();
  if (!sw(label, &v, tip, words)) return false;
  obj[key] = v;
  touch();
  return true;
}
bool flag(const char* label, const char* key, bool def, const char* tip, const char* words) { return flag_in(K.app->store.cfg, label, key, def, tip, words); }
bool feature(const char* label, const char* key, const char* tip, const char* words) {
  bool v = K.app->feat(key);
  if (!sw(label, &v, tip, words)) return false;
  K.app->store.cfg[key] = v;
  touch();
  return true;
}
bool pick(const char* label, const char* key, const char* def, const std::vector<std::pair<const char*, const char*>>& opts, const char* tip, const char* words) {
  json& cfg = K.app->store.cfg;
  std::string cur = cfg.contains(key) && cfg[key].is_string() ? cfg[key].get<std::string>() : def;
  if (!row(label, tip, S(250), words)) return false;
  const char* shown = nullptr;
  for (auto& [v, l] : opts)
    if (cur == v) shown = l;
  bool ch = false;
  if (ImGui::BeginCombo("##c", shown ? shown : cur.c_str())) {
    for (auto& [v, l] : opts)
      if (ImGui::Selectable(l, cur == v)) cfg[key] = v, ch = true;
    ImGui::EndCombo();
  }
  row_end();
  if (ch) touch();
  return ch;
}
bool slider(float* v, float lo, float hi, bool whole, const char* shown) {
  float ts = text_size(), W = ImGui::CalcItemWidth(), w = std::min(S(150), W * 0.6f), h = ImGui::GetFrameHeight();
  ImVec2 p = ImGui::GetCursorScreenPos();
  float x0 = p.x + W - w;
  ImGui::SetCursorScreenPos(ImVec2(x0, p.y));
  ImGui::SetNextItemWidth(w);
  bool typing = ImGui::TempInputIsActive(ImGui::GetID("##s"));
  if (!typing) ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 0.0f);
  bool ch;
  if (whole) {
    int i = (int)std::lround(*v);
    ch = ImGui::SliderInt("##s", &i, (int)lo, (int)hi);
    if (ch) *v = (float)i;
  } else {
    ch = ImGui::SliderFloat("##s", v, lo, hi, "%.2f");
  }
  if (!typing) ImGui::PopStyleVar();
  if (ch) *v = std::clamp(*v, lo, hi);
  auto* dl = ImGui::GetWindowDrawList();
  float tw = ui::text_w(shown, F.medium, ts * 0.86f), cy = p.y + h * 0.5f;
  ui::dtext(dl, ImVec2(x0 - S(14) - tw, cy), shown, F.medium, ts * 0.86f, dim);
  if (typing) return ch;
  bool hot = ImGui::IsItemHovered() || ImGui::IsItemActive();
  if (hot) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
  float r = S(hot ? 7.5f : 6.5f), kx = x0 + S(8) + (w - S(16)) * std::clamp((*v - lo) / (hi - lo), 0.0f, 1.0f);
  dl->AddRectFilled(ImVec2(x0, cy - S(2.5f)), ImVec2(x0 + w, cy + S(2.5f)), mix(raised, text, 0.1f), S(3));
  dl->AddRectFilled(ImVec2(x0, cy - S(2.5f)), ImVec2(kx, cy + S(2.5f)), accent, S(3));
  dl->AddCircleFilled(ImVec2(kx, cy), r, IM_COL32(250, 249, 247, 255));
  return ch;
}
bool slide(const char* label, const char* key, int def, int lo, int hi, const char* fmt, const char* tip, const char* words) {
  json& cfg = K.app->store.cfg;
  int v = cfg.contains(key) && cfg[key].is_number() ? (int)std::lround(cfg[key].get<double>()) : def;
  if (!row(label, tip, S(250), words)) return false;
  char buf[64];
  snprintf(buf, sizeof buf, fmt, v);
  float f = (float)v;
  bool ch = slider(&f, (float)lo, (float)hi, true, buf);
  if (ch) cfg[key] = (int)std::lround(f), touch();
  row_end();
  return ch;
}
bool action(const char* label, const char* button, const char* tip, const char* words) {
  float w = ui::text_w(button, F.medium, 0) + ImGui::GetStyle().FramePadding.x * 2 + S(4);
  if (!row(label, tip, w, words)) return false;
  bool r = ui::button(button, ImVec2(w, 0));
  row_end();
  return r;
}
void status(const char* label, const std::string& value, ImU32 col, const char* tip) {
  float ts = text_size(), w = std::min(K.w * 0.62f, ui::text_w(value.c_str(), F.ui, ts * 0.86f) + S(2));
  if (!row(label, tip, w)) return;
  ImVec2 p = ImGui::GetCursorScreenPos();
  ui::dtext(ImGui::GetWindowDrawList(), ImVec2(p.x, p.y + ImGui::GetFrameHeight() * 0.5f), value.c_str(), F.ui, ts * 0.86f, col ? col : dim, w);
  row_end();
}
}  // namespace sui

using namespace sui;

static void pills(const char* label, const char* tip, std::initializer_list<std::tuple<const char*, const char*, bool>> l) {
  std::string words;
  for (auto& [key, name, def] : l) words += std::string(name) + " ";
  if (!block(label, tip, words.c_str())) return;
  json& cfg = K.app->store.cfg;
  ImGui::Dummy(ImVec2(0, S(1)));
  float x1 = ImGui::GetCursorScreenPos().x + width(), x = 0;
  for (auto& [key, name, def] : l) {
    bool v = cfg.value(key, def);
    std::string t = std::string(v ? IC_CHECK "  " : IC_PLUS "  ") + name;
    float cw = ui::text_w(t.c_str(), F.medium, text_size() * 0.82f) + S(24);
    if (x > 0 && x + S(6) + cw < x1) ImGui::SameLine(0, S(6));
    if (ui::chip(key, t.c_str(), v, v ? ok : 0)) cfg[key] = !v, touch();
    x = ImGui::GetItemRectMax().x;
  }
  block_end();
}

static void look_sec(App& app) {
  json& cfg = app.store.cfg;
  group();
  theme_rows(app);
  if (row("Size of everything", "Ctrl + and Ctrl - do the same.", S(250), "interface scale zoom bigger smaller text font")) {
    static float sc = 0;
    if (!ImGui::IsAnyItemActive() || sc <= 0) sc = scale;
    char buf[32];
    snprintf(buf, sizeof buf, "%.2fx", sc);
    slider(&sc, 1.0f, 3.5f, false, buf);
    if (ImGui::IsItemDeactivatedAfterEdit()) cfg["ui_scale"] = sc = std::clamp(sc, 1.0f, 3.5f), scale = sc, touch();
    row_end();
  }
  bool cm = compact;
  if (sw("Compact", &cm, "Smaller text and less space between things.", "mode dense")) cfg["compact"] = cm, set_compact(cm), touch();
  flag("Hide account emails", "redact", false, "For screenshots.", "privacy");
}

static void general_sec(App& app) {
  json& cfg = app.store.cfg;
  group();
  flag("Notifications", "notify", true,
       "Tells you when Claude finishes, needs you, or a limit is close. Live usage is also written to ~/.cache/ccdesk/bar for your status bar.", "desktop alerts");
  flag("Open Today first each day", "today_auto", true, "The first time you open CCDesk on a day, it starts on the Today page.", "startup start");
  flag("Offer to continue after a crash", "offer_recovery", true, "After a crash or reboot: a list of the chats that were in the middle of something.", "recovery reboot");
  flag("Open the 3D viewer by itself", "cad_autoview", true, "When Claude exports a model (STL or STEP), the 3D viewer opens and stays up to date.", "cad build123d stl step");
  group("Editor", "Opens when you click a file name on a problem, a changed file or a tool card.");
  std::string cur = cfg.value("editor_cmd", std::string());
  static const std::string studio = [] {
    for (auto n : {"studio", "android-studio", "studio.sh", "studio64"})
      if (auto e = util::find_exe(n); !e.empty()) return e;
    return std::string();
  }();
  std::vector<std::pair<const char*, std::string>> ps = {{"Automatic", ""}, {"VS Code", "code -g {file}:{line}"}, {"Neovim (terminal)", "term: nvim +{line} {file}"},
                                                         {"Vim (terminal)", "term: vim +{line} {file}"}};
  if (!studio.empty()) ps.push_back({"Android Studio", studio + " --line {line} {file}"});
  if (row("Open files with", nullptr, S(250), "vim code editor")) {
    const char* shown = "My own command";
    for (auto& [n, c] : ps)
      if (c == cur) shown = n;
    if (ImGui::BeginCombo("##ed", shown)) {
      for (auto& [n, c] : ps)
        if (ImGui::Selectable(n, c == cur)) cfg["editor_cmd"] = c, touch();
      ImGui::EndCombo();
    }
    row_end();
  }
  if (row("Command", "{file} and {line} are filled in. Start with \"term:\" for an editor that runs in a terminal.", S(340), "editor")) {
    if (ui::input_hint("##edc", ("automatic: " + app.editor_cmd()).c_str(), &cur)) cfg["editor_cmd"] = cur, touch();
    row_end();
  }
}

static void panels_sec(App& app) {
  json& cfg = app.store.cfg;
  group();
  pills("Buttons above the chat", "The ones that are off stay in the More menu and in Quick actions (Ctrl+K).",
        {{"tb_fresh", "Fresh", true}, {"tb_run", "Run", true}, {"tb_remote", "Remote Control", true}, {"tb_progress", "Progress report", true}, {"tb_docs", "Update docs", true},
         {"tb_compact", "Compact", false}, {"tb_goal", "Goal & loop", false}, {"tb_review", "Review & test", false}, {"tb_research", "Research", false}, {"tb_swarm", "Subagents", false}});
  pills("Status bar under the message box", "Each one only shows when it matters.",
        {{"chip_activity", "What Claude is doing", true}, {"chip_goal", "Goal and waiting messages", true}, {"chip_limits", "Usage limits", true}, {"chip_cache", "Prompt cache", true},
         {"chip_files", "Files changed", true}, {"chip_pr", "Pull request and CI", true}, {"chip_auto", "Automation", true}});
  group("Top bar");
  flag("Daily streak", "streak_top", true, "Days in a row you wrote to Claude, beside the account. It stays on the Today page.", "fire flame days");
  group("Right side bar");
  flag("Progress panel", "progress_enabled", true, "What Claude is doing and what's left, from its own task list.");
  flag("Update it while Claude works", "progress_live", true, "Off: only when a turn ends.", "live progress");
  flag("Summary in plain words", "progress_summary", true, "At the top of the progress panel. Uses no AI.", "progress");
  feature("Usage tips", "ft_coach", "When to start fresh, switch model and so on, with a button for each.");
  group("Terminal");
  if (row("Height", "The part of the window the terminal takes (Ctrl+`).", S(250), "terminal pane size")) {
    float pc = (float)cfg.value("terminal_frac", 0.36) * 100;
    if (slider(&pc, 15, 80, true, (std::to_string((int)std::lround(pc)) + "%").c_str())) cfg["terminal_frac"] = std::lround(pc) / 100.0, touch();
    row_end();
  }
}

static void features_sec(App& app) {
  group("Pages", "Off hides it everywhere.");
  feature("Task board", "ft_board", "Every task of every project in To do, In progress and Done. Start opens a chat with the task's prompt.");
  if (app.feat("ft_board"))
    flag("Board tasks get their own copy", "board_worktree", true, "New tasks work in a separate copy of the repo (a worktree), if everything in it is committed. You can change it on each task.", "worktree");
  feature("Limit forecast", "ft_forecast", "On the Today page: when the 5-hour limit runs out at this pace. Warns 30 minutes ahead.", "usage");
  feature("Plugin catalogue", "ft_market", "Browse and install plugins on the Plugins page.", "marketplace");
  group("In a chat");
  feature("Plan, Build and Review buttons", "ft_phases", "Plan first, then build the plan, then check the work.", "toolbar phases");
  feature("Try it several ways", "ft_bestof", "More > Try it several ways: the same prompt in 2 or 3 copies of the project, side by side.", "best of n worktree");
  feature("Timeline", "ft_timeline", "More > Timeline: every message you sent, with a way back to each.", "branch history");
  feature("Export as HTML or Markdown", "ft_export", "More > Save & share.", "save share");
  feature("Memory between chats", "ft_memory", "Keeps a short summary of each chat on this PC and gives the 3 newest to new chats of the same project. Makes each new chat's prompt a little longer.",
          "session remember");
  if (app.feat("ft_memory") && row("Remembered so far", nullptr, S(190), "memory file clear")) {
    std::string f = util::home() + "/.config/ccdesk/memory.json";
    if (ui::button("Open", ImVec2(S(90), 0))) util::open_url(f);
    ImGui::SameLine(0, S(10));
    if (ui::button("Clear", ImVec2(S(90), 0))) {
      std::error_code ec;
      std::filesystem::remove(f, ec);
      app.toast("Memory cleared", ok);
    }
    row_end();
  }
}

static const std::vector<std::pair<const char*, const char*>> kPerms = {{"default", "Ask me (default)"},         {"acceptEdits", "Edit files without asking"}, {"plan", "Plan only"},
                                                                        {"auto", "Automatic (Claude judges)"}, {"dontAsk", "Never ask, refuse instead"},     {"bypassPermissions", "Allow everything"}};

static void newchat_sec(App& app) {
  json& cfg = app.store.cfg;
  group("Starts with", "A project can have its own (Projects > Settings).");
  std::string dm = cfg.value("default_model", std::string("opus"));
  if (row("Model", nullptr, S(250), "opus sonnet haiku fable default")) {
    json models = app.cur() ? app.cur()->init.value("models", json::array()) : json::array();
    std::vector<std::pair<std::string, std::string>> l;
    for (auto& m : models) l.push_back({jstr(m, "value"), jstr(m, "displayName")});
    if (l.empty()) l = {{"opus", "Opus"}, {"sonnet", "Sonnet"}, {"haiku", "Haiku"}, {"fable", "Fable"}, {"default", "Claude Code's default"}};
    std::string shown = dm;
    for (auto& [v, n] : l)
      if (v == dm && !n.empty()) shown = n;
    if (ImGui::BeginCombo("##m", shown.c_str())) {
      for (auto& [v, n] : l)
        if (ImGui::Selectable((n + "##" + v).c_str(), v == dm)) cfg["default_model"] = v, touch();
      ImGui::EndCombo();
    }
    row_end();
  }
  pick("Effort", "default_effort", "medium", {{"low", "Low"}, {"medium", "Medium"}, {"high", "High"}, {"xhigh", "Extra high"}, {"max", "Max"}}, "How long Claude thinks. Higher is better at hard things and uses more.",
       "thinking");
  pick("Permissions", "default_perm", "default", kPerms, "What Claude may do without asking you.", "mode bypass");
  flag("Remote Control", "remote_default", false, "Every new chat can be picked up on your phone or on claude.ai/code.", "phone");
  flag("Handoff document", "handoff_default", false, "Every new chat keeps a handoff document up to date, so another chat can take over at any time.");
  group("Questions", "Claude asks with options to choose from, so it gets it right the first time.");
  flag("Ask before starting a task", "ask_first", false, "Per chat: the mode button left of the status bar.", "clarify");
  flag("Ask when planning or before a big change", "ask_when_planning", true, "For new and restarted chats.", "clarify");
  group("Safety", "Only for chats in CCDesk that start after you change it.");
  feature("Block dangerous commands", "ft_guard_cmd", "Blocks rm -rf of ~ or /, writing to disks, git push --force and git reset --hard. Claude is told to ask you instead.", "guardrail");
  feature("Protect secret files", "ft_guard_secrets", "Blocks edits to .env, *.pem, *.key, SSH keys, credentials.json and .netrc.", "guardrail");
}

static void limits_sec(App& app) {
  json& cfg = app.store.cfg;
  group("When a chat hits a limit");
  if (block("What it does then",
            "For every chat, also with a Goal or Loop. Those carry on even with Off: then the popup asks, and without an answer the chat waits here. The clock button in a chat "
            "changes it for that chat only.",
            "auto-continue account rotate wait")) {
    bool ac = cfg.value("auto_continue", false);
    std::string how = cfg.value("limit_how", std::string("ask"));
    if (app.limit_how_ui("how", how, &ac, -1, width())) cfg["auto_continue"] = ac, cfg["limit_how"] = how, touch();
    block_end();
  }
  if (block("Nonstop, Overnight and background jobs", "Nobody is there to answer then, so they have their own setting. Their menus change it for that chat or job only.",
            "auto-continue account rotate away")) {
    std::string away = cfg.value("limit_how_away", std::string("rotate_fresh"));
    if (app.limit_how_ui("away", away, nullptr, -1, width())) cfg["limit_how_away"] = away, touch();
    block_end();
  }
  flag("Hold my messages until the reset", "queue_when_limited", true,
       "Messages you send during a limit go out when it resets.", "queue wait");
  if (block("Message after the reset", "Sent to a chat that carries on by itself.", "auto-continue prompt")) {
    std::string acp = cfg.value("auto_continue_prompt", std::string("Your usage limit has reset. Continue exactly where you left off; re-check the last step you were on before carrying on."));
    if (ImGui::InputTextMultiline("##acp", &acp, ImVec2(width(), S(58)), ImGuiInputTextFlags_WordWrap)) cfg["auto_continue_prompt"] = acp, touch();
    block_end();
  }
  group("Just before a limit");
  flag("Wrap up safely", "wrap_up", true, "Claude stops at a safe point, updates the project's docs and writes a handoff, once per limit. A project or chat can have its own setting.", "handoff");
  if (cfg.value("wrap_up", true)) {
    slide("At this much of the 5-hour limit", "wrap_up_pct", 90, 70, 99, "%d%%", nullptr, "wrap up");
    if (row("At this much of the weekly limit", nullptr, S(250), "wrap up")) {
      float pw = cfg.value("wrap_up_week_pct", 98.0);
      char buf[32];
      snprintf(buf, sizeof buf, "%.1f%%", pw);
      if (slider(&pw, 70, 99.5f, false, buf)) cfg["wrap_up_week_pct"] = std::round(pw * 2) / 2, touch();
      row_end();
    }
    if (row("Room kept for each Opus subagent", "Subagents report back this much earlier, for each one running. Sonnet counts half, Haiku a fifth, Fable double, and one with a big context more.",
            S(250), "wrap up subagents agents early report")) {
      float room = cfg.value("agent_room_pct", 2.5);
      char buf[32];
      if (room > 0) snprintf(buf, sizeof buf, "%.1f%%", room);
      else snprintf(buf, sizeof buf, "off");
      if (slider(&room, 0, 6, false, buf)) cfg["agent_room_pct"] = std::round(room * 2) / 2, touch();
      row_end();
    }
  }
  if (app.acc.list.size() < 2) return;
  group("With more than one account");
  app.draw_spacing();
  flag("Ask before moving a big chat", "guard_account", true, "The other account has to read the whole chat again, so the next message costs more.", "account guard");
}

static void tokens_sec(App& app) {
  json& cfg = app.store.cfg;
  auto k = [&](const char* label, const char* key, double def, int lo, int hi, const char* tip, const char* words) {
    if (!row(label, tip, S(250), words)) return;
    float v = (float)(cfg.value(key, def) / 1000);
    if (slider(&v, (float)lo, (float)hi, true, (std::to_string((int)std::lround(v)) + "k tokens").c_str())) cfg[key] = std::lround(v) * 1000.0, touch();
    row_end();
  };
  group();
  flag("Token saver", "token_saver", true,
       "Tells Claude to explore with subagents, put commands together, wait for jobs instead of checking on them, keep output short and not read images twice. A project can turn it off.");
  if (action("Set everything as recommended", "Use recommended",
             "Fresh chat at 150k, compact at 200k, Haiku subagents, Opus advisor, no waiting with sleep, each image once, never an API key. For new chats.", "best")) {
    cfg["token_saver"] = true, cfg["fresh_k"] = 150, cfg["compact_k"] = 200, cfg["subagent_model"] = "haiku", cfg["opus_advisor"] = true;
    cfg["ft_nosleep"] = true, cfg["ft_imgonce"] = true, cfg["no_api_key"] = true;
    touch();
    app.toast("Recommended token settings are on. New chats use them.", ok);
  }
  if (action("How to spend fewer tokens", "Read it", nullptr, "help guide workflow")) app.open_help("tokens");
  group("Fresh chats", "A big chat is read again at every step. A fresh one starts from a short handoff.");
  slide("Suggest one when the chat is this full", "fresh_pct", 70, 30, 95, "%d%%", "Of the model's context window.");
  {
    int fk = cfg.value("fresh_k", 150);
    slide("Or this big", "fresh_k", 150, 0, 400, fk ? "%dk tokens" : "off", nullptr, "suggest size");
  }
  flag("Start it by itself", "auto_fresh", false, "Writes the handoff and carries on in a new chat. Waits until the chat's background jobs are done.", "automatic");
  flag("Update the project's docs first", "docs_on_fresh", true,
       "Before a fresh chat, a compact or closing a chat, if there was work since the last update. If the cache has expired, the fresh chat does it from the handoff, which is cheaper. "
       "Press Fresh or close again to skip the wait.",
       "documentation");
  group("Cache", "Claude re-reads a chat for a tenth of the price while its cache is warm (about an hour).");
  flag("Ask before a switch that empties it", "guard_switch", true, "Another model or effort means the whole chat is read again at full price.", "guard model effort");
  if (cfg.value("guard_switch", true)) k("Only for chats above", "guard_ctx", 25000, 5, 150, nullptr, "guard switch");
  pick("When it has expired on a big chat", "cold_default", "ask", {{"ask", "Ask me"}, {"fresh", "Start a fresh chat"}, {"compact", "Compact first"}, {"send", "Just send"}}, nullptr, "cold");
  k("A big chat is above", "cold_ctx", 60000, 10, 300, nullptr, "expired cold");
  flag("Ask before a newer model takes over", "guard_new_model", true,
       "When a saved chat would wake up on a newer model than it last ran on. The new model has no cache for it and can't read the old one's reasoning, so a fresh chat is usually better.", "guard resume");
  group("New chats run with");
  {
    int ck = cfg.value("compact_k", 0);
    slide("Compact by itself at", "compact_k", 0, 0, 400, ck ? "%dk tokens" : "Default", "0 is Claude Code's default, near 400k for big models. 150k to 200k keeps every later step cheaper.", "auto-compact");
  }
  pick("Model for subagents", "subagent_model", "", {{"", "As each agent says"}, {"sonnet", "Sonnet"}, {"haiku", "Haiku"}}, "For searches, web pages and logs. An agent that names its own model keeps it.", "haiku");
  flag("Opus advisor", "opus_advisor", false, "Sonnet chats get a helper on Opus for the hard points only. It reads a short question instead of the whole chat.", "agent second opinion");
  flag("Stop waiting with sleep", "ft_nosleep", true, "A sleep of 30 seconds or more is blocked. Claude runs the job in the background and gets a message when it's done.", "polling");
  flag("Read each image once", "ft_imgonce", true, "Until it changes or the chat is compacted.", "picture");
  flag("Never bill an API key", "no_api_key", true, "Clears ANTHROPIC_API_KEY for chats in CCDesk, so they always use your plan.", "billing plan");
  group("Rules in your CLAUDE.md", "In the CLAUDE.md for all projects.");
  auto rule = [&](const char* label, const char* key, const char* line, const char* tip) {
    if (app.has_rule(key)) status(label, IC_CHECK "  In there", ok, tip);
    else if (action(label, IC_PLUS "  Add it", tip)) app.add_rule(key, line);
  };
  rule("Read a file before editing it", "Read a file before editing",
       "- Read a file before editing it (Edit fails on files that weren't read). Don't re-read files you just read unless they changed.", "An edit of a file Claude hasn't read fails and is done twice.");
  rule("Search with subagents", "subagent for broad", "- Use a subagent for broad searches or reading many files; keep only its summary in the main conversation.", "What they read stays out of the chat.");
  app.draw_token_tools();
}

static void ai_sec(App& app) {
  json& cfg = app.store.cfg;
  group("Who writes what", "Small jobs CCDesk runs for you, each with the cheapest model that does it well. Progress summaries, status chips, and limit tracking use no AI at all.");
  const char* cheap = "Cheapest that can (recommended)";
  pick("Handoffs", "handoff_model", "auto", {{"auto", cheap}, {"haiku", "Haiku"}, {"sonnet", "Sonnet"}, {"opus", "Opus"}, {"same", "The chat's own model"}},
       "For Fresh, when there is no handoff document yet. Cheapest: the chat itself while its cache is warm (a tenth of the price), else a throwaway copy on Haiku, or Sonnet above 150k tokens.", "writer fresh");
  pick("Quick answers", "quick_model", "haiku", {{"haiku", "Haiku (recommended)"}, {"sonnet", "Sonnet"}}, "A quick question beside the chat.", "btw");
  if (cfg.value("ai_commit_msg", true)) pick("Commit messages", "commit_model", "haiku", {{"haiku", "Haiku (recommended)"}, {"sonnet", "Sonnet"}}, nullptr, "git");
  group("Background jobs");
  flag("Carry on when a job is done", "resume_on_bg_done", true, "When a build or another long job finishes and Claude is idle, Claude is told to go on.", "continue batch build");
}

static void git_sec(App& app) {
  json& cfg = app.store.cfg;
  json& g = cfg["git"];
  if (!g.is_object()) g = json::object();
  group("Saving with git", "A project or chat can have its own setting.");
  if (row("After each turn", "Never in your home folder or system folders. .env files, keys and credentials are never committed, and a new repo gets a .gitignore.", S(330), "commit push automatic")) {
    std::string mode = g.value("mode", std::string("off"));
    const char* gl[] = {"Nothing", "Commit", "Commit + push"};
    const char* gv[] = {"off", "commit", "push"};
    int gi = mode == "commit" ? 1 : mode == "push" ? 2 : 0;
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() - S(1));
    if (ui::segmented("gmode", &gi, gl, 3, S(330))) g["mode"] = gv[gi], touch();
    row_end();
  }
  flag_in(g, "Make a repo if there is none", "auto_init", true, "When a project doesn't have one yet.", "create init");
  flag("AI writes commit messages", "ai_commit_msg", true, "Off: a plain message with the names of the changed files.");
  if (cfg.value("ai_commit_msg", true)) flag_in(g, "Also for the automatic commits", "ai_messages", false, "Off: they get your message as their text.", "ai commit messages");
  group("GitHub");
  flag_in(g, "Make a GitHub repo at the first push", "github", false, "Uses gh.", "create");
  flag_in(g, "New GitHub repos are private", "private", true);
  flag("Follow pull requests and checks", "pr_status", true, "Looks up their state in the background (gh).", "ci status");
  slide("Tries to fix a failed check", "autofix_rounds", 3, 1, 10, "%d times", "With a project's auto-fix on: how often Claude tries before it stops.", "ci auto-fix rounds");
  group("Undo");
  flag("Checkpoints", "checkpoints", true, "A copy of the files before each message, for Undo, Redo and Review. Kept outside your repos. Never in your home folder or system folders.", "snapshots");
  if (cfg.value("checkpoints", true)) slide("Skip folders bigger than", "checkpoint_max_mb", 400, 50, 4000, "%d MB", nullptr, "checkpoint size");
}

static void accounts_sec(App& app) {
  float ts = text_size();
  group("", nullptr);
  bool red = app.store.cfg.value("redact", false);
  int gone = -1, n = (int)app.acc.list.size();
  for (int i = 0; i < n; i++) {
    auto& a = app.acc.list[i];
    if (!block("", nullptr, ("account login name email " + a.name).c_str())) continue;
    ImGui::PushID(i);
    ImVec2 p = ImGui::GetCursorScreenPos();
    float t = ImGui::GetFrameHeight(), nw = S(170), bw = S(104), w = width(), rm = app.multi() ? t + S(6) : 0;
    app.account_tile_button(i, p, t);
    ImGui::SetCursorScreenPos(ImVec2(p.x + t + S(12), p.y));
    ImGui::SetNextItemWidth(nw);
    ImGui::InputText("##n", &a.name);
    if (ImGui::IsItemDeactivatedAfterEdit()) app.save_config();
    std::string mail = a.usage.logged_in ? (red ? "Logged in" : a.usage.email) : "Not logged in";
    float x = p.x + t + S(12) + nw + S(14);
    ui::dtext(ImGui::GetWindowDrawList(), ImVec2(x, p.y + t * 0.5f), mail.c_str(), F.ui, ts * 0.86f, a.usage.logged_in ? dim : warn, p.x + w - bw - rm - S(10) - x);
    ImGui::SetCursorScreenPos(ImVec2(p.x + w - bw - rm, p.y));
    if (ui::button(a.usage.logged_in ? "Log in again" : "Log in", ImVec2(bw, 0), !a.usage.logged_in)) app.acc.login(i);
    if (ImGui::IsItemHovered()) ui::tooltip(util::tilde(a.real_dir()).c_str());
    if (i > 0) {
      ImGui::SetCursorScreenPos(ImVec2(p.x + w - t, p.y));
      if (ui::icon_button("rm", IC_TRASH, "Take this account out of CCDesk. Its folder and login stay on the disk.")) gone = i;
    }
    ImGui::PopID();
    block_end();
  }
  if (gone > 0) app.remove_account(gone);
  if (n < kMaxAccounts && action("Add an account", IC_PLUS "  Add", "Up to 5. Each one has its own Claude login; a terminal opens to sign in.", "add account login")) {
    if (int i = app.acc.add(); i >= 0) app.save_config(), app.acc.ensure_setup(), app.acc.login(i);
  }
  if (app.multi() && action("Shared between them", IC_REFRESH "  Check", "Every account has its own login. Chats, skills, agents, commands, plugins and settings are shared. Check repairs the links between their folders.",
             "re-link folders"))
    app.acc.ensure_setup(), app.toast("Account folders checked", ok);
}

static void voice_sec(App& app) {
  json& cfg = app.store.cfg;
  std::string wb = app.whisper_bin(), wm = app.whisper_model();
  group("", nullptr);
  status("whisper.cpp", wb.empty() ? IC_TIMES "  Not found" : IC_CHECK "  " + util::tilde(wb), wb.empty() ? warn : ok, "Turns your voice into text on this PC. Nothing is sent anywhere.");
  status("Model", wm.empty() ? IC_TIMES "  None" : IC_CHECK "  " + util::basename(wm), wm.empty() ? warn : ok);
  if (row("Language", "auto, en, fr, ...", S(120), "voice dictation")) {
    std::string lang = cfg.value("voice_lang", std::string("auto"));
    if (ImGui::InputText("##l", &lang)) cfg["voice_lang"] = lang, touch();
    row_end();
  }
  if (!wb.empty() && !wm.empty()) return;
  if (!action("Get it", IC_DOWNLOAD "  Set it up", plat::win ? "Downloads whisper.cpp and a model, about 560 MB." : "Claude builds whisper.cpp in a new chat, about 150 MB.", "install whisper")) return;
  if (plat::win) {
    auto cmd = plat::terminal_cmd("ccdesk-whisper", "sh -c \"$1\"; echo; echo 'Press Enter to close.'; read x");
    cmd.insert(cmd.end(), {"sh", whisper_setup_script()});
    util::spawn_detached(cmd);
  } else {
    Session* s = app.new_session(util::home());
    app.composers[s].text =
        "Set up local whisper.cpp for CCDesk voice input: clone https://github.com/ggml-org/whisper.cpp into "
        "~/.local/share/ccdesk/whisper/src, build whisper-cli with cmake (or a plain compiler invocation if there is no "
        "cmake), copy the binary to "
        "~/.local/share/ccdesk/whisper/whisper-cli, and download ggml-base.en.bin (or ggml-base.bin for other "
        "languages than English) into ~/.local/share/ccdesk/whisper/. Keep it CPU-only and tell me when it's done.";
  }
}

static void about_sec(App& app) {
  group("CCDesk");
  update::draw_card(app);
  status("Claude Code", app.claude.empty() ? std::string("not found") : util::tilde(app.claude), app.claude.empty() ? bad : 0);
  status("Settings file", util::tilde(app.store.config_path()));
  app.draw_system_check();
}

static int g_scope = 0;

static bool any_dirty() {
  return std::any_of(g_docs.begin(), g_docs.end(), [](auto& d) { return d.second.dirty; });
}

static void save_docs(App& app) {
  for (auto& [p, sd] : g_docs) {
    if (!sd.dirty) continue;
    ojson out = sd.doc;
    if (out.contains("hooks") && out["hooks"].is_object()) {  // no empty hooks and events
      ojson keep = ojson::object();
      for (auto& [ev, arr] : out["hooks"].items()) {
        ojson l = ojson::array();
        for (auto g : arr) {
          if (g.is_object() && g.contains("hooks") && g["hooks"].is_array()) {
            ojson hs = ojson::array();
            for (auto& h : g["hooks"])
              if (!(h.is_object() && h.value("type", std::string("command")) == "command" && util::trim(h.value("command", std::string())).empty())) hs.push_back(h);
            if (hs.empty()) continue;
            g["hooks"] = hs;
          }
          l.push_back(g);
        }
        if (!l.empty()) keep[ev] = l;
      }
      if (keep.empty()) out.erase("hooks");
      else out["hooks"] = keep;
    }
    util::mkdirs(util::dirname(p));
    if (!util::write_json(p, out)) {
      app.toast("Couldn't write " + util::tilde(p), bad);
      continue;
    }
    sd.doc = out, sd.dirty = false, sd.loaded_mtime = util::mtime(p);
    app.toast("Saved. New and restarted chats use it.", ok);
  }
}

static std::map<std::string, std::string> g_json_buf, g_json_err;
static void revert_docs() {
  for (auto& [p, sd] : g_docs)
    if (sd.dirty) sd.dirty = false, sd.loaded_mtime = -2;
  g_json_buf.clear(), g_json_err.clear();
}

static void perm_sec(App& app) {
  ScopeDoc& sd = scope_doc(g_scope, app.project);
  float ts = text_size();
  ojson perm = sd.doc.contains("permissions") && sd.doc["permissions"].is_object() ? sd.doc["permissions"] : ojson::object();
  bool ch = false;
  group();
  if (row("Without a rule", "The permission mode Claude Code starts with. New chats in CCDesk use Settings > New chats.", S(250), "default permission mode")) {
    std::string cur = perm.contains("defaultMode") && perm["defaultMode"].is_string() ? perm["defaultMode"].get<std::string>() : "";
    const char* shown = cur.empty() ? "Not set" : cur.c_str();
    for (auto& [v, l] : kPerms)
      if (cur == v) shown = l;
    if (ImGui::BeginCombo("##pm", shown)) {
      if (ImGui::Selectable("Not set", cur.empty())) perm.erase("defaultMode"), ch = true;
      for (auto& [v, l] : kPerms)
        if (ImGui::Selectable(l, cur == v)) perm["defaultMode"] = v, ch = true;
      ImGui::EndCombo();
    }
    row_end();
  }
  struct L {
    const char *key, *title, *hint, *ex, *icon;
    ImU32 col;
  } lists[] = {{"allow", "Always allowed", "Claude does these without asking.", "Bash(git status:*)  or  WebFetch(domain:github.com)", IC_CHECK_CIRCLE, ok},
               {"ask", "Always ask", "Claude asks each time, whatever the permission mode.", "Bash(git push:*)", IC_QUESTION, warn},
               {"deny", "Never", "Claude can't do these at all.", "Read(./.env)  or  Bash(rm -rf:*)", IC_TIMES_CIRCLE, bad}};
  static std::string add[3];
  for (int li = 0; li < 3; li++) {
    auto& L = lists[li];
    group(L.title, L.hint);
    K.icon = L.icon, K.icon_col = L.col;
    ojson arr = perm.contains(L.key) && perm[L.key].is_array() ? perm[L.key] : ojson::array();
    ImGui::PushID(li);
    bool lch = false;
    for (size_t i = 0; i < arr.size(); i++) {
      std::string r = arr[i].is_string() ? arr[i].get<std::string>() : arr[i].dump();
      ImGui::PushID((int)i);
      bool gone = false;
      label_style(F.mono, 0);
      if (row(r.c_str(), r.size() > 60 ? r.c_str() : nullptr, ImGui::GetFrameHeight(), "rule permission")) {
        gone = ui::icon_button("x", IC_TIMES, "Remove", false, ts * 0.8f);
        row_end();
      }
      ImGui::PopID();
      if (gone) {
        arr.erase(i), lch = true;
        break;
      }
    }
    if (block("", nullptr, "add rule permission")) {
      float bw = S(80);
      ImGui::SetNextItemWidth(width() - bw - S(8));
      bool enter = ui::input_hint("##add", (std::string("Add a rule, like ") + L.ex).c_str(), &add[li], ImGuiInputTextFlags_EnterReturnsTrue);
      ImGui::SameLine(0, S(8));
      std::string t = util::trim(add[li]);
      if ((ui::button("Add", ImVec2(bw, 0), false, !t.empty()) || enter) && !t.empty()) arr.push_back(t), add[li].clear(), lch = true;
      block_end();
    }
    ImGui::PopID();
    if (lch) {
      ch = true;
      if (arr.empty()) perm.erase(L.key);
      else perm[L.key] = arr;
    }
  }
  if (!ch) return;
  if (perm.empty()) sd.doc.erase("permissions");
  else sd.doc["permissions"] = perm;
  sd.dirty = true;
}

static void hooks_sec(App& app) {
  ScopeDoc& sd = scope_doc(g_scope, app.project);
  app.draw_hooks_settings(sd.doc, sd.dirty);
}

static std::string spaced(const std::string& k) {
  std::string r;
  for (char c : k) {
    if (isupper((unsigned char)c)) r += ' ';
    r += (char)tolower((unsigned char)c);
  }
  return r;
}

static void claude_sec(App& app) {
  float ts = text_size();
  ScopeDoc& sd = scope_doc(g_scope, app.project);
  static int show = 0;
  static std::string open_key;
  const json& props = schema().contains("properties") ? schema()["properties"] : schema();
  std::vector<std::string> all;
  for (auto& [k, v] : props.items())
    if (k != "$schema" && k != "permissions" && k != "hooks") all.push_back(k);
  for (auto& [k, v] : sd.doc.items())
    if (!props.contains(k) && k != "permissions" && k != "hooks" && k != "$schema") all.push_back(k);
  std::sort(all.begin(), all.end(), [](auto& a, auto& b) { return util::lower(a) < util::lower(b); });
  std::vector<std::string> keys;
  int more = 0;
  if (searching()) {
    for (int pass = 0; pass < 2 && keys.empty(); pass++)
      for (auto& k : all) {
        std::string hay = util::lower(k) + " " + spaced(k) + (pass ? " " + util::lower(jstr(props.value(k, json::object()), "description")) : "");
        if (!std::all_of(K.words.begin(), K.words.end(), [&](auto& w) { return hay.find(w) != std::string::npos; })) continue;
        if (keys.size() < 8) keys.push_back(k);
        else more++;
      }
  } else {
    const char* n[] = {"Common", "Changed by you", "All"};
    for (int i = 0; i < 3; i++) {
      if (i) ImGui::SameLine(0, S(6));
      if (ui::chip(n[i], n[i], show == i)) show = i;
    }
    for (auto& k : all)
      if (show == 2 || (show == 1 ? sd.doc.contains(k) : common_key(k))) keys.push_back(k);
    if (keys.empty()) ui::empty(IC_SLIDERS, "Nothing changed here", "Every setting in this file has its default value.");
  }
  group();
  static const std::string all_words;
  for (auto& key : keys) {
    const json p = props.value(key, json::object());
    std::string desc = jstr(p, "description");
    bool set = sd.doc.contains(key);
    ojson cur = set ? sd.doc[key] : ojson();
    std::string t = prop_type(p);
    bool strings = t == "array" && p.contains("items") && prop_type(p["items"]) == "string";
    float ew = S(250), xw = S(30);
    label_style(F.mono, set ? accent : 0);
    if (!row(key.c_str(), desc.empty() ? nullptr : desc.c_str(), ew + xw, K.q.c_str())) continue;
    ImVec2 c = ImGui::GetCursorScreenPos();
    ImGui::SetNextItemWidth(ew);
    auto put = [&](ojson v) { sd.doc[key] = std::move(v), sd.dirty = true; };
    if (t == "boolean") {
      bool v = set && cur.is_boolean() ? cur.get<bool>() : p.value("default", false);
      ImGui::SetCursorScreenPos(ImVec2(c.x + ew - ts * 1.32f * 1.8f, c.y));
      if (ui::toggle("b", &v)) put(v);
    } else if (t == "enum") {
      json en = prop_enum(p);
      std::string curv = set ? (cur.is_string() ? cur.get<std::string>() : cur.dump()) : p.contains("default") && p["default"].is_string() ? p["default"].get<std::string>() + " (default)" : "Default";
      if (ImGui::BeginCombo("##e", curv.c_str())) {
        for (auto& e : en) {
          std::string ev = e.is_string() ? e.get<std::string>() : e.dump();
          if (ImGui::Selectable(ev.c_str(), ev == curv)) put(ojson::parse(e.dump()));
        }
        ImGui::EndCombo();
      }
    } else if (t == "string") {
      std::string v = set && cur.is_string() ? cur.get<std::string>() : "";
      std::string hint = p.contains("default") ? p["default"].dump() : "Not set";
      if (ui::input_hint("##s", hint.c_str(), &v)) {
        if (v.empty()) sd.doc.erase(key), sd.dirty = true;
        else put(v);
      }
    } else if (t == "number" || t == "integer") {
      double v = set && cur.is_number() ? cur.get<double>() : p.contains("default") && p["default"].is_number() ? p["default"].get<double>() : 0;
      if (ImGui::InputDouble("##n", &v, 0, 0, t == "integer" ? "%.0f" : "%.3g")) t == "integer" ? put((long long)v) : put(v);
    } else {
      size_t n = set && (cur.is_array() || cur.is_object()) ? cur.size() : 0;
      std::string l = open_key == key ? "Close" : !set ? "Set…" : n == 1 ? "1 entry" : n ? std::to_string(n) + " entries" : "Edit";
      if (ui::button(l.c_str(), ImVec2(ew, 0))) open_key = open_key == key ? "" : key;
    }
    if (set) {
      ImGui::SetCursorScreenPos(ImVec2(c.x + ew + S(6), c.y));
      if (ui::icon_button("rst", IC_UNDO, "Back to the default", false, ts * 0.8f)) sd.doc.erase(key), g_json_buf.erase(sd.path + key), sd.dirty = true;
    }
    row_end();
    if (open_key != key || t == "boolean" || t == "enum" || t == "string" || t == "number" || t == "integer") continue;
    ImGui::PushID(key.c_str());
    if (block("", nullptr, K.q.c_str())) {
      float w = width();
      if (strings) {
        std::vector<std::string> items;
        if (set && cur.is_array())
          for (auto& x : cur)
            if (x.is_string()) items.push_back(x);
        bool ch = false;
        for (size_t i = 0; i < items.size(); i++) {
          ImGui::PushID((int)i);
          ImGui::SetNextItemWidth(w - S(44));
          if (ImGui::InputText("##it", &items[i])) ch = true;
          ImGui::SameLine(0, S(8));
          bool del = ui::icon_button("x", IC_TIMES, "Remove", false, ts * 0.8f);
          ImGui::PopID();
          if (del) {
            items.erase(items.begin() + (long)i), ch = true;
            break;
          }
        }
        static std::string add;
        ImGui::SetNextItemWidth(w - S(88));
        bool enter = ui::input_hint("##add", "Add…", &add, ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::SameLine(0, S(8));
        if ((ui::button("Add", ImVec2(S(80), 0)) || enter) && !util::trim(add).empty()) items.push_back(util::trim(add)), add.clear(), ch = true;
        if (ch && items.empty()) sd.doc.erase(key), sd.dirty = true;
        else if (ch) put(items);
      } else {
        std::string id = sd.path + key;
        std::string& buf = g_json_buf[id];
        if (buf.empty() && set) buf = cur.dump(2);
        ImGui::PushFont(F.mono, ts * 0.8f);
        float lines = std::clamp((float)std::count(buf.begin(), buf.end(), '\n') + 2, 3.0f, 14.0f);
        if (ImGui::InputTextMultiline("##j", &buf, ImVec2(w, lines * ts * 1.15f))) {
          if (util::trim(buf).empty()) sd.doc.erase(key), g_json_err.erase(id), sd.dirty = true;
          else if (ojson j = ojson::parse(buf, nullptr, false); j.is_discarded()) g_json_err[id] = "Not valid JSON yet, so it isn't used.";
          else g_json_err.erase(id), put(j);
        }
        ImGui::PopFont();
        if (g_json_err.count(id)) ui::text(g_json_err[id].c_str(), F.ui, ts * 0.8f, warn);
      }
      block_end();
    }
    ImGui::PopID();
  }
  if (more) ui::text((std::to_string(more) + " more in All settings").c_str(), F.ui, ts * 0.82f, faint);
}

struct Sec {
  const char *key, *group, *name, *icon;
  int tint;
  const char* desc;
  void (*draw)(App&);
  bool files = false;
};
static const Sec kSecs[] = {
    {"look", "CCDesk", "Look", IC_PALETTE, 4, "Colours and sizes.", look_sec},
    {"general", "", "General", IC_GEAR, 0, "Notifications, starting up and your editor.", general_sec},
    {"panels", "", "Buttons & panels", IC_COLUMNS, 5, "What you see around a chat.", panels_sec},
    {"features", "", "Extra features", IC_PUZZLE, 2, "Switch off what you don't use.", features_sec},
    {"new", "Chats", "New chats", IC_PLUS, 3, "How every new chat starts.", newchat_sec},
    {"limits", "", "Usage limits", IC_HOURGLASS, 7, "What happens when an account runs out.", limits_sec},
    {"tokens", "", "Token saving", IC_GAUGE, 1, "Get more out of each limit.", tokens_sec},
    {"ai", "", "Background AI", IC_SPARKLE, 9, "Which model does the small jobs.", ai_sec},
    {"git", "", "Git & undo", IC_BRANCH, 8, "Commits, GitHub and checkpoints.", git_sec},
    {"accounts", "Connections", "Accounts", IC_USERS, 0, "Your Claude logins.", accounts_sec},
    {"voice", "", "Voice input", IC_MIC, 6, "Talk instead of typing.", voice_sec},
    {"permissions", "Claude Code", "Permissions", IC_SHIELD, 3, "Rules for what Claude may do.", perm_sec, true},
    {"hooks", "", "Hooks", IC_BOLT, 6, "Commands that run at set moments.", hooks_sec, true},
    {"claude", "", "All settings", IC_SLIDERS, 9, "Every setting Claude Code itself has.", claude_sec, true},
    {"about", "About", "Updates & check-up", IC_STETHOSCOPE, 5, "The version, and the programs CCDesk needs.", about_sec},
};
static std::string g_sec = "look";

void App::open_settings(const std::string& page) {
  view = View::Settings;
  if (page.empty()) return;
  for (auto& s : kSecs)
    if (page == s.key) g_sec = page, K.q.clear();
}

static void draw_sec(App& app, const Sec& s) {
  K.sec = s.name, K.sec_icon = s.icon, K.sec_tint = s.tint, K.sec_shown = false;
  s.draw(app);
  end_group();
}

void App::draw_settings(float W0, float H0) {
  float ts = text_size();
  K.app = this;
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(22), S(16)));
  ImGui::BeginChild("##settings", ImVec2(W0, H0), ImGuiChildFlags_AlwaysUseWindowPadding);
  ui::vscroll_only();
  float H = ImGui::GetContentRegionAvail().y;

  ImGui::BeginChild("##snav", ImVec2(S(216), H));
  ui::vscroll_only();
  ui::search_box("sq", "Search the settings", &K.q);
  K.words.clear();
  for (auto& w : util::split(util::lower(util::trim(K.q)), ' '))
    if (!w.empty()) K.words.push_back(w);
  for (auto& s : kSecs) {
    if (*s.group) {
      ImGui::Dummy(ImVec2(0, S(1)));
      ui::text(s.group, F.semi, ts * 0.76f, faint);
    }
    if (ui::row(s.key, s.name, {.icon = s.icon, .col = ui::tint(s.tint), .sel = !searching() && g_sec == s.key, .h = ts * 1.88f})) g_sec = s.key, K.q.clear(), K.words.clear();
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() - ImGui::GetStyle().ItemSpacing.y + S(2));
  }
  ImGui::Dummy(ImVec2(0, 0));
  ImGui::EndChild();
  ImGui::SameLine(0, S(26));

  ImGui::BeginChild("##sright", ImVec2(0, H));
  ui::vscroll_only();
  const Sec* s = &kSecs[0];
  for (auto& x : kSecs)
    if (g_sec == x.key) s = &x;
  K.w = std::min(ImGui::GetContentRegionAvail().x - S(12), S(780));
  K.found = 0;
  bool dirty = any_dirty(), files = !searching() && s->files;
  {
    ImVec2 p = ImGui::GetCursorScreenPos();
    float t = ts * 2.3f;
    auto* dl = ImGui::GetWindowDrawList();
    ui::tile_at(dl, p, t, searching() ? IC_SEARCH : s->icon, searching() ? accent : ui::tint(s->tint));
    float right = p.x + K.w;
    if (dirty || files) {
      float bw = S(88), fh = ImGui::GetFrameHeight();
      ImGui::SetCursorScreenPos(ImVec2(right - bw * 2 - S(8), p.y + (t - fh) * 0.5f));
      if (ui::button("Undo##docs", ImVec2(bw, 0), false, dirty)) revert_docs();
      ImGui::SameLine(0, S(8));
      if (ui::button("Save##docs", ImVec2(bw, 0), true, dirty)) save_docs(*this);
      right -= bw * 2 + S(22);
    }
    float x = p.x + t + S(12);
    std::string name = searching() ? "Settings with “" + util::trim(K.q) + "”" : s->name;
    ui::dtext(dl, ImVec2(x, p.y + t * 0.5f), name.c_str(), F.bold, ts * 1.25f, text, right - x);
    float nw = std::min(right - x, ui::text_w(name.c_str(), F.bold, ts * 1.25f));
    if (!searching()) nw += ui::info_at(dl, ImVec2(x + nw + S(2), p.y + t * 0.52f), s->desc, ts * 0.86f) + S(2);
    if (dirty) ui::dtext(dl, ImVec2(x + nw + S(14), p.y + t * 0.52f), "Not saved yet", F.medium, ts * 0.84f, warn, right - x - nw - S(14));
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy(ImVec2(K.w, t + S(6)));
  }
  if (files) {
    const char* sl[] = {"All projects", "This project, shared", "This project, only me"};
    ui::segmented("scope", &g_scope, sl, 3, std::min(K.w, S(480)));
    if (ImGui::IsItemHovered()) ui::tooltip(util::tilde(scope_path(g_scope, project)).c_str());
    ImGui::Dummy(ImVec2(0, S(2)));
  }
  ImGui::BeginChild(("##sbody" + (searching() ? std::string("q") : g_sec)).c_str(), ImVec2(0, 0));
  ui::vscroll_only();
  if (searching()) {
    struct Else {
      const char *name, *words, *button;
      View v;
    };
    static const Else other[] = {{"MCP servers and plugins", "mcp server plugin marketplace install", "Open Plugins & MCP", View::Plugins},
                                 {"Settings of one project", "project defaults colour rules instructions team mode", "Open Projects", View::Projects},
                                 {"Prompts that start by themselves", "schedule scheduled prompt library notifications", "Open Prompt library", View::Library},
                                 {"Keyboard shortcuts", "keys keyboard shortcut hotkey", "Open Help", View::Help}};
    K.sec = "On another page", K.sec_icon = IC_EXTERNAL, K.sec_tint = 1, K.sec_shown = false;
    group();
    for (auto& e : other)
      if (action(e.name, e.button, nullptr, e.words)) {
        if (e.v == View::Help) open_help("keys");
        else view = e.v;
      }
    end_group();
    for (auto& x : kSecs) draw_sec(*this, x);
    if (!K.found) ui::empty(IC_SEARCH, "No setting found", "Try another word, for example: limit, commit, theme, model.");
  } else {
    draw_sec(*this, *s);
  }
  ImGui::Dummy(ImVec2(0, S(30)));
  ImGui::EndChild();
  ImGui::EndChild();
  if (!K.go.empty()) {
    for (auto& x : kSecs)
      if (K.go == x.name) g_sec = x.key, K.q.clear();
    K.go.clear();
  }
  if (K.dirty && !ImGui::IsAnyItemActive()) K.dirty = false, save_config();
  ImGui::EndChild();
  ImGui::PopStyleVar();
}
