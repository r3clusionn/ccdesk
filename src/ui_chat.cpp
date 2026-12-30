#include <GLFW/glfw3.h>

#include <algorithm>
#include <cmath>
#include <regex>
#include <map>
#include <set>

#include <unistd.h>

#include "settings_ui.h"
#include "app.h"
#include "images.h"
#include "highlight.h"
#include "imgui_internal.h"
#include "imgui_stdlib.h"
#include "markdown.h"

using namespace theme;

void wake_output();

namespace {
std::string strip_ansi(const std::string& s) {
  std::string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size(); i++) {
    if (s[i] == '\x1b' && i + 1 < s.size() && s[i + 1] == '[') {
      i += 2;
      while (i < s.size() && !(s[i] >= '@' && s[i] <= '~')) i++;
      continue;
    }
    out += s[i];
  }
  return out;
}

std::string jstr(const json& j, const char* k) {
  auto it = j.find(k);
  return (it != j.end() && it->is_string()) ? it->get<std::string>() : "";
}

// Pull "key":"value" out of a partial JSON string (tool input while streaming).
std::string partial_field(const std::string& s, const char* key) {
  std::string pat = std::string("\"") + key + "\"";
  auto p = s.find(pat);
  if (p == std::string::npos) return "";
  p = s.find('"', s.find(':', p + pat.size()));
  if (p == std::string::npos) return "";
  std::string out;
  for (size_t i = p + 1; i < s.size() && s[i] != '"'; i++) {
    if (s[i] == '\\' && i + 1 < s.size()) {
      i++;
      out += s[i] == 'n' ? '\n' : s[i];
    } else {
      out += s[i];
    }
  }
  return out;
}

int count_lines(const std::string& s) {
  if (s.empty()) return 0;
  return (int)std::count(s.begin(), s.end(), '\n') + (s.back() == '\n' ? 0 : 1);
}

struct ToolLook {
  const char* icon;
  std::string verb, detail, extra;
};

ToolLook tool_look(const ToolCall& t) {
  const json& in = t.input;
  bool live = !t.partial.empty();
  auto get = [&](const char* k) { return live ? partial_field(t.partial, k) : jstr(in, k); };
  std::string n = t.name;
  bool done = t.has_result;
  if (n == "Bash" || n == "BashOutput" || n == "PowerShell") {
    std::string d = get("description");
    std::string cmd = get("command");
    return {IC_TERMINAL, done ? "Ran" : "Running", d.empty() ? util::first_line(cmd, 90) : d,
            d.empty() ? "" : util::first_line(cmd, 70)};
  }
  if (n == "Read") return {IC_FILE, done ? "Read" : "Reading", util::tilde(get("file_path")), ""};
  if (n == "Write") {
    std::string c = live ? partial_field(t.partial, "content") : jstr(in, "content");
    return {IC_PENCIL, done ? "Wrote" : "Writing", util::tilde(get("file_path")),
            std::to_string(count_lines(c)) + " lines"};
  }
  if (n == "Edit" || n == "MultiEdit" || n == "NotebookEdit") {
    std::string extra;
    if (!live && in.contains("old_string")) {
      int a = count_lines(jstr(in, "new_string")), r = count_lines(jstr(in, "old_string"));
      extra = "+" + std::to_string(a) + " −" + std::to_string(r);
    }
    return {IC_PENCIL, done ? "Edited" : "Editing", util::tilde(get("file_path").empty() ? get("notebook_path") : get("file_path")),
            extra};
  }
  if (n == "Glob") return {IC_SEARCH, "Found files", get("pattern"), util::tilde(get("path"))};
  if (n == "Grep") return {IC_SEARCH, "Searched", get("pattern"), util::tilde(get("path"))};
  if (n == "WebSearch") return {IC_GLOBE, "Searched the web", get("query"), ""};
  if (n == "WebFetch") return {IC_GLOBE, "Fetched", get("url"), ""};
  if (n == "Task" || n == "Agent") {
    std::string type = get("subagent_type");
    return {IC_ROBOT, type.empty() ? "Agent" : "Agent · " + type, get("description"), ""};
  }
  if (n == "TodoWrite" || n.starts_with("Task")) return {IC_TASKS, "Updated tasks", "", ""};
  if (n == "Skill") return {IC_MAGIC, "Skill", get("skill").empty() ? get("command") : get("skill"), ""};
  if (n == "AskUserQuestion") return {IC_QUESTION, "Asked you", "", ""};
  if (n == "ExitPlanMode") return {IC_FLAG, "Plan ready", "", ""};
  if (n == "EnterPlanMode") return {IC_FLAG, "Planning", "", ""};
  if (n == "ToolSearch") return {IC_SEARCH, "Loaded tools", get("query"), ""};
  if (n.starts_with("mcp__")) {
    auto parts = util::split(n.substr(5), '_');
    std::string server = parts.empty() ? "" : parts[0];
    std::string tool = n.substr(5 + server.size());
    while (tool.starts_with("_")) tool.erase(0, 1);
    return {IC_PLUG, server, tool, ""};
  }
  return {IC_CUBE, n, "", ""};
}

struct ToolCache {
  std::shared_ptr<void> a, b;
  int ver = -1;
  std::string input_text, output_text, lang;
};
std::map<std::pair<const Session*, int>, ToolCache> g_tool_cache;
std::map<std::pair<const Session*, int>, bool> g_think_open;

struct ChatState {
  bool stick = true;  // follow new output
  bool held = false, held_stick = false;
  float last_max = 0;
  struct Laid { float h = 0, w = 0, ts = 0; };
  std::map<int, Laid> heights;
  std::map<int, float> ypos;
};
std::map<const Session*, ChatState> g_chat;

struct FindState {
  bool open = false, focus = false, refocus = false, jump = false;
  char q[256] = {};
  int cur = 0;
  std::vector<std::pair<int, int>> m;
  std::string mq;
  size_t mn = (size_t)-1;
  int mver = -1;
  double want_ts = 0;
};
std::map<const Session*, FindState> g_finds;
}  // namespace
void find_in_chat(const Session* s, const std::string& q, double ts) {
  auto& fd = g_finds[s];
  fd = FindState();
  fd.open = true;
  snprintf(fd.q, sizeof fd.q, "%s", q.c_str());
  fd.want_ts = ts > 0 ? ts : 1;
}
namespace {
static bool findable(const Item& it) {
  return it.parent.empty() && (it.kind == ItemKind::User || it.shown() == ItemKind::Text);
}

void build_tool_texts(const ToolCall& t, ToolCache& c) {
  const json& in = t.input;
  c.input_text.clear();
  c.output_text = strip_ansi(t.result);
  c.lang = "";
  if (t.name == "Bash") {
    c.input_text = jstr(in, "command");
    c.lang = "sh";
  } else if (t.name == "Edit") {
    std::string d;
    for (auto& l : util::split(jstr(in, "old_string"), '\n')) d += "- " + l + "\n";
    for (auto& l : util::split(jstr(in, "new_string"), '\n')) d += "+ " + l + "\n";
    c.input_text = d;
    c.lang = "diff";
    c.output_text = t.is_error ? c.output_text : "";
  } else if (t.name == "MultiEdit" && in.contains("edits")) {
    std::string d;
    for (auto& e : in["edits"]) {
      for (auto& l : util::split(jstr(e, "old_string"), '\n')) d += "- " + l + "\n";
      for (auto& l : util::split(jstr(e, "new_string"), '\n')) d += "+ " + l + "\n";
      d += "@@\n";
    }
    c.input_text = d;
    c.lang = "diff";
    c.output_text = t.is_error ? c.output_text : "";
  } else if (t.name == "Write") {
    c.input_text = jstr(in, "content");
    c.lang = hl::normalize_lang(jstr(in, "file_path"));
    c.output_text = t.is_error ? c.output_text : "";
  } else if (t.name == "Read") {
    c.input_text = "";
    c.lang = hl::normalize_lang(jstr(in, "file_path"));
    // strip "   12→" line-number gutters for readability
    std::string o;
    for (auto& l : util::split(c.output_text, '\n')) {
      auto arrow = l.find("\xe2\x86\x92");
      size_t k = 0;
      while (k < l.size() && (l[k] == ' ' || isdigit((unsigned char)l[k]))) k++;
      if (arrow != std::string::npos && arrow == k) o += l.substr(arrow + 3) + "\n";
      else o += l + "\n";
    }
    c.output_text = o;
  } else if (t.name == "Task" || t.name == "Agent") {
    c.input_text = jstr(in, "prompt");
    c.lang = "md";
  } else {
    c.input_text = in.dump(2);
    c.lang = "json";
  }
  auto cap = [](std::string& s, int max_lines) {
    int n = 0;
    for (size_t i = 0; i < s.size(); i++)
      if (s[i] == '\n' && ++n >= max_lines) {
        s = s.substr(0, i) + "\n… (" + std::to_string(count_lines(s) - max_lines) + " more lines)";
        return;
      }
  };
  cap(c.input_text, 400);
  cap(c.output_text, 300);
}

bool back_to_default(float ts) {
  ImGui::PushFont(F.ui, ts * 0.8f);
  bool c = ui::ghost_button("Only for this chat. Go back to the default from Settings");
  ImGui::PopFont();
  return c;
}
}  // namespace

void forget_chat_state(const Session* s) { g_chat.erase(s); }
void follow_chat(const Session* s) { g_chat[s].stick = true; }

static bool is_limit_error(const std::string& t) {
  if (t.size() > 600) return false;
  return util::icontains(t, "usage limit") || util::icontains(t, "limit reached") || util::icontains(t, "hit your") ||
         util::icontains(t, "rate limit") || util::icontains(t, "5-hour limit") || util::icontains(t, "weekly limit");
}

// Files Claude sent you (SendUserFile): the pictures themselves, and each with its buttons.
static bool draw_sent(App& app, Session* s, ToolCall& t, float w) {
  if (!t.has_result || t.is_error) return false;
  auto files = s->sent_files(t);
  if (files.empty()) return false;
  float ts = text_size();
  ImGui::PushID(t.id.c_str());
  std::string cap = t.input.contains("caption") && t.input["caption"].is_string() ? t.input["caption"].get<std::string>() : "";
  if (!cap.empty()) {
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + w);
    ui::text(cap.c_str(), F.ui, ts * 0.9f);
    ImGui::PopTextWrapPos();
  }
  for (int i = 0; i < (int)files.size(); i++) {
    const std::string& p = files[i];
    ImGui::PushID(i);
    std::string kind = file_kind(p);
    bool there = util::exists(p), picture = there && (kind == "image" || kind == "svg");
    if (picture) {
      if (const Tex* tx = images::file(p); tx && !tx->failed && tx->w > 0 && tx->h > 0) {
        float k = std::min({1.0f, std::min(w, S(480)) / tx->w, S(320) / tx->h});
        ImGui::Image((ImTextureID)tx->imid(), ImVec2(tx->w * k, tx->h * k));
        if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand), ui::tooltip("Click to enlarge");
        if (ImGui::IsItemClicked()) app.view_img = p;
      }
    }
    std::string line = std::string(picture ? IC_IMAGE : IC_FILE) + "  " + util::basename(p) +
                       (there ? "  ·  " + util::fmt_size((double)util::fsize(p)) : std::string("  ·  not here any more"));
    ImGui::AlignTextToFramePadding();
    ui::text(line.c_str(), F.medium, ts * 0.86f, there ? 0 : faint);
    if (there) {
      ImGui::SameLine(0, S(12));
      if (ui::ghost_button(IC_EXTERNAL "  Open")) app.open_path(p);
      ImGui::SameLine();
      if (ui::ghost_button(IC_FOLDER_OPEN "  Show folder")) util::open_url(util::dirname(p));
      ImGui::SameLine();
      if (picture && ui::ghost_button(IC_COPY "  Copy picture")) app.copy_picture(p);
      if (!picture && ui::ghost_button(IC_COPY "  Copy path")) util::set_clipboard(p);
    }
    if (ImGui::IsItemHovered()) ui::tooltip(util::tilde(p).c_str());
    ImGui::PopID();
  }
  ImGui::PopID();
  return true;
}

static void draw_tool(App& app, Session* s, ToolCall& t, float w) {
  float ts = text_size();
  ToolLook lk = tool_look(t);
  ImGui::PushID(t.id.c_str());
  ImVec2 p = ImGui::GetCursorScreenPos();
  float h = ts * 1.7f;
  bool click = ImGui::InvisibleButton("row", ImVec2(w, h));
  bool hov = ImGui::IsItemHovered();
  auto* dl = ImGui::GetWindowDrawList();
  if (hov || t.open) dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), alpha(text, hov ? 0.045f : 0.03f), S(7));
  float x = p.x + S(8);
  float cy = p.y + (h - ts * 0.9f) * 0.5f;
  if (!t.has_result) {
    ImGui::SetCursorScreenPos(ImVec2(x, p.y + (h - S(12)) * 0.5f));
    ui::spinner(S(6), accent);
  } else {
    dl->AddText(F.ui, ts * 0.85f, ImVec2(x, cy), t.is_error ? bad : alpha(ok, 0.9f), t.is_error ? IC_TIMES : IC_CHECK);
  }
  x += S(22);
  dl->AddText(F.ui, ts * 0.9f, ImVec2(x, cy), dim, lk.icon);
  x += S(22);
  dl->AddText(F.medium, ts * 0.9f, ImVec2(x, cy), text, lk.verb.c_str());
  x += ui::text_w(lk.verb.c_str(), F.medium, ts * 0.9f) + S(8);
  std::string right = lk.extra;
  if (t.name == "Task" || t.name == "Agent") {
    right = t.children.empty() ? "" : std::to_string(t.children.size()) + (t.children.size() == 1 ? " step" : " steps");
    if (t.extra.is_object() && t.extra.value("totalTokens", 0.0) > 0) {
      std::string mdl = t.extra.value("resolvedModel", std::string());
      for (const char* k : {"haiku", "sonnet", "opus", "fable"})
        if (mdl.find(k) != std::string::npos) mdl = k;
      right += (right.empty() ? "" : "  ·  ") + util::fmt_tokens(t.extra.value("totalTokens", 0.0)) + " tokens" + (mdl.empty() ? "" : " (" + mdl + ")");
    }
  }
  if (t.has_result && t.t_end > t.t_start && t.t_end - t.t_start >= 1.0)
    right += (right.empty() ? "" : "  ·  ") + util::fmt_duration(t.t_end - t.t_start);
  size_t right_max = t.name == "Task" || t.name == "Agent" ? 80 : 40;
  bool show_right = right.size() > 0 && right.size() < right_max;
  float rw = show_right ? ui::text_w(right.c_str(), F.ui, ts * 0.78f) : 0;
  float right_reserved = std::max(S(90), rw + S(40));
  std::string detail = lk.detail;
  ImFont* df = (t.name == "Bash" && lk.extra.empty()) || t.name == "Grep" || t.name == "Glob" ? F.mono : F.ui;
  float dsz = df == F.mono ? ts * 0.82f : ts * 0.88f;
  float room = p.x + w - right_reserved - x;
  while (detail.size() > 4 && ui::text_w(detail.c_str(), df, dsz) > room) detail = util::ellipsize(detail, detail.size() - 4);
  dl->AddText(df, dsz, ImVec2(x, p.y + (h - dsz) * 0.5f), dim, detail.c_str());
  if (show_right) {
    ImU32 rc = faint;
    if (lk.extra.starts_with("+")) rc = mix(ok, faint, 0.3f);
    dl->AddText(F.ui, ts * 0.78f, ImVec2(p.x + w - rw - S(26), p.y + (h - ts * 0.78f) * 0.5f), rc, right.c_str());
  }
  dl->AddText(F.ui, ts * 0.7f, ImVec2(p.x + w - S(18), p.y + (h - ts * 0.7f) * 0.5f), faint,
              t.open ? IC_CHEV_DOWN : IC_CHEV_RIGHT);
  if (click) {
    if ((t.name == "Task" || t.name == "Agent") && !t.open) {
      app.right_panel = true;
      app.right_tab = 1;
    }
    t.open = !t.open;
  }

  if (t.open && (t.name == "Edit" || t.name == "MultiEdit" || t.name == "Write" || t.name == "Read" || t.name == "NotebookEdit") &&
      t.input.contains("file_path") && t.input["file_path"].is_string()) {
    std::string fp = t.input["file_path"];
    if (util::exists(fp)) {
      ImGui::Indent(S(30));
      ImGui::PushID(&t);
      if (ui::ghost_button(IC_EXTERNAL "  Open in editor")) {
        int line = t.input.value("offset", 0);
        std::string needle = t.input.contains("new_string") && t.input["new_string"].is_string() ? t.input["new_string"].get<std::string>() : "";
        if (!needle.empty()) {
          std::string body = util::read_file(fp).value_or("");
          size_t at = body.find(needle.substr(0, std::min<size_t>(needle.size(), 200)));
          if (at != std::string::npos) line = 1 + (int)std::count(body.begin(), body.begin() + at, '\n');
        }
        app.open_in_editor(fp, line);
      }
      ImGui::PopID();
      ImGui::Unindent(S(30));
    }
  }

  if (t.has_result && !t.is_error) {
    static std::map<const ToolCall*, std::vector<std::string>> found;
    auto it = found.find(&t);
    if (it == found.end()) {
      std::vector<std::string> v;
      static const char* const kModelExt[] = {".glb", ".gltf", ".stl", ".step", ".stp"};
      static const std::regex rx(R"((/[^\s"'`:,]+\.(glb|gltf|stl|step|stp|GLB|STL|STEP|STP)))");
      std::string hay = t.input.dump(-1, ' ', false, json::error_handler_t::replace) + "\n" + t.result.substr(0, 8000), low = util::lower(hay);
      if (std::none_of(std::begin(kModelExt), std::end(kModelExt), [&](const char* x) { return low.find(x) != std::string::npos; })) hay.clear();  // the regex is slow
      for (auto m = std::sregex_iterator(hay.begin(), hay.end(), rx); m != std::sregex_iterator(); ++m) {
        std::string pth = (*m)[1];
        if (util::exists(pth) && std::find(v.begin(), v.end(), pth) == v.end()) v.push_back(pth);
        if (v.size() >= 4) break;
      }
      it = found.emplace(&t, v).first;
    }
    if (!it->second.empty()) {
      ImGui::Indent(S(30));
      for (auto& pth : it->second) {
        ImGui::PushID(pth.c_str());
        if (ui::ghost_button((std::string(IC_CUBE "  View ") + util::basename(pth) + " in 3D").c_str())) app.open_model(pth);
        ImGui::SameLine();
        ImGui::PopID();
      }
      ImGui::NewLine();
      ImGui::Unindent(S(30));
    }
  }
  if (!t.images.empty()) {
    ImGui::Indent(S(30));
    for (size_t k = 0; k < t.images.size(); k++) {
      const Tex* tx = images::file(t.images[k]);
      if (!tx || tx->failed || tx->w <= 0) continue;
      float iw = std::min({w - S(40), (float)tx->w, S(520)});
      ImGui::PushID((int)k + 9000);
      ImGui::Image((ImTextureID)tx->imid(), ImVec2(iw, tx->h * iw / tx->w));
      if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand), ui::tooltip("Click to enlarge");
      if (ImGui::IsItemClicked()) app.view_img = t.images[k];
      ImGui::PopID();
      if (k + 1 < t.images.size()) ImGui::SameLine();
    }
    ImGui::Unindent(S(30));
  }

  if (t.open) {
    auto& c = g_tool_cache[{s, (int)(&t - s->tools.data())}];
    int ver = (t.has_result ? 1 : 0) + (int)t.result.size() * 2 + (int)t.partial.size() * 7 + (int)t.input.size();
    if (c.ver != ver) {
      build_tool_texts(t, c);
      c.ver = ver;
      c.a.reset();
      c.b.reset();
    }
    ImGui::Indent(S(30));
    float iw = w - S(30);
    if (!t.partial.empty() && t.input.empty()) {
      std::string live = partial_field(t.partial, "content");
      if (live.empty()) live = t.partial;
      md::code_block(live, c.lang, iw, c.a, (int)live.size());
    } else if (!c.input_text.empty()) {
      if (c.lang == "md") md::render(c.input_text, c.ver, c.a, iw, md::Opts{ts * 0.92f, dim, true});
      else md::code_block(c.input_text, c.lang, iw, c.a, c.ver);
    }
    if (!c.output_text.empty() && util::trim(c.output_text).size() > 0) {
      ImGui::Dummy(ImVec2(0, S(2)));
      ui::text(t.is_error ? "Error" : "Output", F.semi, ts * 0.75f, t.is_error ? bad : faint);
      md::code_block(c.output_text, t.name == "Read" ? c.lang : "", iw, c.b, c.ver);
    }
    if (!t.has_result) ui::text("Running…", F.ui, ts * 0.8f, faint);
    ImGui::Unindent(S(30));
    ImGui::Dummy(ImVec2(0, S(4)));
  }
  ImGui::PopID();
}

static void draw_permission(App& app, Session* s, size_t idx, float w) {
  PermRequest& p = s->perms[idx];
  float ts = text_size();
  ImGui::PushID(p.req_id.c_str());
  ImGui::PushStyleColor(ImGuiCol_ChildBg, mix(panel2, warn, 0.04f));
  ImGui::PushStyleColor(ImGuiCol_Border, alpha(warn, 0.45f));
  ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, S(12));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(16), S(14)));
  ImGui::BeginChild("perm", ImVec2(w, 0),
                    ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding);
  float iw = ImGui::GetContentRegionAvail().x;
  const json& in = p.input;

  if (p.tool == "AskUserQuestion" && in.contains("questions")) {
    ui::text(IC_QUESTION "  Claude has a question", F.semi, ts, warn);
    ImGui::Dummy(ImVec2(0, S(4)));
    auto& qs = in["questions"];
    for (size_t qi = 0; qi < qs.size(); qi++) {
      auto& q = qs[qi];
      ImGui::PushID((int)qi);
      std::string header = jstr(q, "header");
      if (!header.empty()) ui::badge(header.c_str(), accent);
      ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + iw);
      ui::text(jstr(q, "question").c_str(), F.medium, ts * 0.98f);
      ImGui::PopTextWrapPos();
      bool multi = q.value("multiSelect", false);
      auto& picks = p.picks[(int)qi];
      if (q.contains("options"))
        for (size_t oi = 0; oi < q["options"].size(); oi++) {
          auto& o = q["options"][oi];
          ImGui::PushID((int)oi);
          bool on = picks.count((int)oi);
          ImVec2 r0 = ImGui::GetCursorScreenPos();
          std::string label = jstr(o, "label"), desc = jstr(o, "description");
          float rh = desc.empty() ? ts * 2.2f : ts * 3.3f;
          if (ImGui::InvisibleButton("o", ImVec2(iw, rh))) {
            if (multi) {
              if (on) picks.erase((int)oi);
              else picks.insert((int)oi);
            } else {
              picks = {(int)oi};
            }
          }
          bool hv = ImGui::IsItemHovered();
          auto* dl = ImGui::GetWindowDrawList();
          dl->AddRectFilled(r0, ImVec2(r0.x + iw, r0.y + rh), on ? accent_soft : hv ? hover : raised, S(9));
          if (on) dl->AddRect(r0, ImVec2(r0.x + iw, r0.y + rh), alpha(accent, 0.7f), S(9));
          dl->AddText(F.ui, ts * 0.9f, ImVec2(r0.x + S(12), r0.y + S(8)), on ? accent : faint,
                      multi ? (on ? IC_CHECK_CIRCLE : IC_CIRCLE) : (on ? IC_CHECK_CIRCLE : IC_CIRCLE));
          dl->AddText(F.medium, ts * 0.92f, ImVec2(r0.x + S(36), r0.y + S(8)), text, label.c_str());
          if (!desc.empty())
            dl->AddText(F.ui, ts * 0.8f, ImVec2(r0.x + S(36), r0.y + S(8) + ts * 1.25f), dim,
                        util::ellipsize(desc, 120).c_str());
          ImGui::Dummy(ImVec2(0, S(2)));
          ImGui::PopID();
        }
      ImGui::SetNextItemWidth(iw);
      ui::input_hint("##other", "Other answer (optional)", &p.other[(int)qi]);
      ImGui::Dummy(ImVec2(0, S(6)));
      ImGui::PopID();
    }
    if (ui::button(IC_CHECK "  Send answers", ImVec2(0, 0), true)) {
      s->answer_perm(idx, true);
      ImGui::EndChild();
      ImGui::PopStyleVar(2);
      ImGui::PopStyleColor(2);
      ImGui::PopID();
      return;
    }
    ImGui::SameLine();
    if (ui::ghost_button("Skip")) {
      s->answer_perm(idx, false, false, "The user skipped the question; use your best judgement.");
      ImGui::EndChild();
      ImGui::PopStyleVar(2);
      ImGui::PopStyleColor(2);
      ImGui::PopID();
      return;
    }
  } else {
    std::string head;
    if (p.tool == "Bash") head = "Run a command?";
    else if (p.tool == "Edit" || p.tool == "MultiEdit") head = "Edit " + util::tilde(jstr(in, "file_path")) + "?";
    else if (p.tool == "Write") head = "Write " + util::tilde(jstr(in, "file_path")) + "?";
    else if (p.tool == "WebFetch") head = "Fetch " + jstr(in, "url") + "?";
    else if (p.tool == "ExitPlanMode") head = "Claude's plan is ready";
    else head = !p.title.empty() ? p.title : "Use " + p.tool + "?";
    ui::text((std::string(p.tool == "ExitPlanMode" ? IC_FLAG : IC_SHIELD) + "  " + head).c_str(), F.semi, ts, warn);
    if (!p.description.empty()) {
      ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + iw);
      ui::text(p.description.c_str(), F.ui, ts * 0.85f, dim);
      ImGui::PopTextWrapPos();
    }
    ImGui::Dummy(ImVec2(0, S(4)));
    static std::map<std::string, std::shared_ptr<void>> caches;
    auto& cache = caches[p.req_id];
    if (p.tool == "Bash") {
      md::code_block(jstr(in, "command"), "sh", iw, cache, 1);
    } else if (p.tool == "ExitPlanMode") {
      ImGui::BeginChild("plan", ImVec2(iw, std::min(S(420), ImGui::GetMainViewport()->Size.y * 0.45f)),
                        ImGuiChildFlags_None);
      md::render(jstr(in, "plan"), 1, cache, iw - S(14));
      ImGui::EndChild();
    } else if (p.tool == "Edit" || p.tool == "MultiEdit" || p.tool == "Write") {
      ToolCall tmp;
      tmp.name = p.tool;
      tmp.input = in;
      tmp.has_result = true;
      ToolCache tc;
      build_tool_texts(tmp, tc);
      ImGui::BeginChild("diff", ImVec2(iw, std::min(S(320), (count_lines(tc.input_text) + 2) * ts * 1.3f + S(20))));
      md::code_block(tc.input_text, tc.lang, iw - S(14), cache, 1);
      ImGui::EndChild();
    } else {
      md::code_block(in.dump(2), "json", iw, cache, 1);
    }
    ImGui::Dummy(ImVec2(0, S(6)));
    bool allow = ui::button(p.tool == "ExitPlanMode" ? IC_CHECK "  Approve plan" : IC_CHECK "  Allow", ImVec2(0, 0), true);
    if (ImGui::IsItemHovered()) ui::tooltip("Ctrl+Y");
    ImGui::SameLine();
    bool always = false;
    if (p.suggestions.is_array() && !p.suggestions.empty() && p.tool != "ExitPlanMode") {
      always = ui::button("Always allow");
      if (ImGui::IsItemHovered()) {
        std::string rules;
        for (auto& sgg : p.suggestions)
          if (sgg.contains("rules"))
            for (auto& r : sgg["rules"])
              rules += jstr(r, "toolName") + (jstr(r, "ruleContent").empty() ? "" : "(" + jstr(r, "ruleContent") + ")") + "\n";
        ui::tooltip(rules.empty() ? "Don't ask again for this in this session" : ("Adds: " + rules).c_str());
      }
      ImGui::SameLine();
    }
    bool deny = ui::button(p.tool == "ExitPlanMode" ? "Keep planning" : "Deny");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    bool fb_enter = ui::input_hint("##fb", "…or tell Claude what to do instead (Enter)", &p.feedback,
                                             ImGuiInputTextFlags_EnterReturnsTrue);
    bool ctrl_y = ImGui::GetIO().KeyCtrl && (!ImGui::GetIO().WantTextInput || app.composers[s].text.empty()) && ImGui::IsKeyPressed(ImGuiKey_Y, false) && idx == 0;
    if (allow || always || ctrl_y) {
      s->answer_perm(idx, true, always);
    } else if (deny || (fb_enter && !util::trim(p.feedback).empty())) {
      s->answer_perm(idx, false, false, util::trim(p.feedback));
    }
  }
  ImGui::EndChild();
  ImGui::PopStyleVar(2);
  ImGui::PopStyleColor(2);
  ImGui::PopID();
  (void)app;
}

static const char* kEffort[] = {"low", "medium", "high", "xhigh", "max"};

static bool effort_slider(const char* id, std::string& effort, const json& levels_json, float width) {
  std::vector<std::string> levels;
  if (levels_json.is_array())
    for (auto& l : levels_json) levels.push_back(l.get<std::string>());
  if (levels.empty()) levels.assign(kEffort, kEffort + 5);
  int cur = 0;
  for (int i = 0; i < (int)levels.size(); i++)
    if (levels[i] == effort) cur = i;
  float ts = text_size();
  ImGui::PushID(id);
  ImVec2 p = ImGui::GetCursorScreenPos();
  float h = ts * 2.0f;
  ImGui::InvisibleButton("s", ImVec2(width, h));
  bool active = ImGui::IsItemActive(), hov = ImGui::IsItemHovered();
  int n = (int)levels.size();
  float x0 = p.x + S(10), x1 = p.x + width - S(10);
  int newv = cur;
  static int dragged = -1;  // on the release frame the slider isn't active any more
  if (active) {
    float t = std::clamp((ImGui::GetIO().MousePos.x - x0) / (x1 - x0), 0.0f, 1.0f);
    newv = dragged = (int)std::round(t * (n - 1));
  }
  bool released = ImGui::IsItemDeactivated();
  if (released && dragged >= 0) newv = std::clamp(dragged, 0, n - 1);
  if (hov && ImGui::GetIO().MouseWheel != 0)
    newv = std::clamp(cur + (ImGui::GetIO().MouseWheel > 0 ? 1 : -1), 0, n - 1);
  auto* dl = ImGui::GetWindowDrawList();
  float cy = p.y + h * 0.71f;
  dl->AddRectFilled(ImVec2(x0, cy - S(2)), ImVec2(x1, cy + S(2)), alpha(text, 0.12f), S(2));
  float fx = x0 + (x1 - x0) * (n > 1 ? (float)newv / (n - 1) : 0);
  dl->AddRectFilled(ImVec2(x0, cy - S(2)), ImVec2(fx, cy + S(2)), accent, S(2));
  for (int i = 0; i < n; i++) {
    float x = x0 + (x1 - x0) * (n > 1 ? (float)i / (n - 1) : 0);
    dl->AddCircleFilled(ImVec2(x, cy), S(2.6f), i <= newv ? accent : mix(panel2, text, 0.3f));
  }
  dl->AddCircleFilled(ImVec2(fx, cy), S(6), text);
  dl->AddCircleFilled(ImVec2(fx, cy), S(3.8f), accent);
  std::string lab = levels[newv] == "xhigh" ? "Extra high" : levels[newv];
  lab[0] = (char)toupper((unsigned char)lab[0]);
  float fs = ts * 0.72f, lw = ui::text_w(lab.c_str(), F.semi, fs), ew = ui::text_w("Effort", F.ui, fs), ly = p.y + h * 0.3f;
  if (x1 - x0 + S(8) > lw + ew + S(8)) {
    ui::dtext(dl, ImVec2(x0 - S(4), ly), "Effort", F.ui, fs, faint);
    ui::dtext(dl, ImVec2(x1 + S(4) - lw, ly), lab.c_str(), F.semi, fs, hov || active ? text : dim);
  } else ui::dtext(dl, ImVec2((x0 + x1 - lw) * 0.5f, ly), lab.c_str(), F.semi, fs, hov || active ? text : dim);
  if (hov && !active) ui::tooltip("Effort: how hard Claude thinks. Drag or scroll.");
  ImGui::PopID();
  bool changed = newv != cur && (!active || ImGui::IsMouseReleased(0) || !ImGui::IsMouseDown(0));
  if (active && newv != cur) {
    static std::string pending;
    pending = levels[newv];
  }
  if (released || (hov && ImGui::GetIO().MouseWheel != 0)) {
    dragged = -1;
    if (levels[newv] != effort) {
      effort = levels[newv];
      return true;
    }
  }
  (void)changed;
  return false;
}

static void draw_toolbar(App& app, Session* s, float w) {
  float ts = text_size();
  float h = S(50), row_y = 0;
  ImVec2 p = ImGui::GetCursorScreenPos();
  auto* dl = ImGui::GetWindowDrawList();
  ImGui::SetCursorScreenPos(ImVec2(p.x + S(19), p.y + (h - ts * 2.0f) * 0.5f));
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(S(10), (ts * 2.0f - ts * 0.9f) * 0.5f));
  ImGui::PushFont(F.medium, ts * 0.9f);

  json models = s->init.value("models", json::array());
  {
    json& cached = app.store.cfg["models_cache"];
    if (!models.empty() && cached != models) cached = models;
    if (models.empty())
      models = cached.is_array() && !cached.empty() ? cached
             : json::array({{{"value", "opus"}, {"displayName", "Opus"}, {"description", "Most capable"}},
                            {{"value", "sonnet"}, {"displayName", "Sonnet"}, {"description", "Fast and capable, uses less of the limit"}},
                            {{"value", "haiku"}, {"displayName", "Haiku"}, {"description", "Fastest, cheapest"}}});
  }
  std::string mlabel = s->model;
  json levels;
  for (auto& m : models)
    if (jstr(m, "value") == s->model) {
      mlabel = jstr(m, "displayName");
      levels = m.value("supportedEffortLevels", json());
    }
  if (mlabel.empty()) mlabel = s->model_resolved.empty() ? "Model" : s->model_resolved;
  if (size_t c = mlabel.find(" ("); c != std::string::npos) mlabel = mlabel.substr(0, c);
  std::string mbtn = std::string(IC_SPARKLE "  ") + mlabel + "  " IC_CHEV_DOWN;
  struct PM {
    const char* v;
    const char* label;
    const char* desc;
  } modes[] = {{"default", "Ask first", "Ask before edits and commands"},
               {"acceptEdits", "Accept edits", "Edit files without asking"},
               {"plan", "Plan", "Read and plan only, no changes"},
               {"auto", "Auto", "Claude decides what is safe to run"},
               {"dontAsk", "Don't ask", "Deny anything not pre-approved"},
               {"bypassPermissions", "Bypass", "Never ask (dangerous)"}};
  const char* plabel = s->perm_mode.c_str();
  for (auto& m : modes)
    if (s->perm_mode == m.v) plabel = m.label;
  std::string pbtn = std::string(IC_SHIELD "  ") + plabel + "  " IC_CHEV_DOWN;

  auto tw = [&](const std::string& t) { return ui::text_w(t.c_str(), F.medium, ts * 0.9f); };
  auto& nm = app.store.session_meta(s->id);
  bool night_on = app.overnight_on(s), ac_on = app.auto_continue(s);
  std::string night_full = night_on ? std::string(IC_MOON "  ") + util::fmt_duration(nm.overnight_until - util::now()) + " left"
                           : ac_on  ? std::string(IC_CLOCK "  Auto-continue")
                                    : std::string(IC_MOON "  Overnight");
  std::string night_icon = night_on ? IC_MOON : ac_on ? IC_CLOCK : IC_MOON;
  const char* uc_full = s->ultracode ? "Ultracode on" : "Ultracode";
  std::string rl_remote = s->rc_wanted ? IC_PHONE "  Remote on" : IC_PHONE "  Remote";
  std::vector<std::pair<std::string, bool>> rbs = {{IC_LIST "  More", true},
                                                   {rl_remote, app.store.cfg.value("tb_remote", true)},
                                                   {IC_PLAY "  Run", app.store.cfg.value("tb_run", true)},
                                                   {IC_FORWARD "  Fresh", app.store.cfg.value("tb_fresh", true)},
                                                   {IC_COMMENTS "  Status report", app.store.cfg.value("tb_progress", true)},
                                                   {IC_BOOK "  Update docs", app.store.cfg.value("tb_docs", true)},
                                                   {IC_CHECK "  Review", app.store.cfg.value("tb_review", false)},
                                                   {IC_SEARCH "  Research", app.store.cfg.value("tb_research", false)},
                                                   {IC_TARGET "  Goal", app.store.cfg.value("tb_goal", false)},
                                                   {IC_ROBOT "  Subagents", app.store.cfg.value("tb_swarm", false)},
                                                   {IC_INBOX "  Compact", !s->busy && app.store.cfg.value("tb_compact", false)}};
  auto icon_of = [](const std::string& l) { return l.substr(0, l.find("  ")); };
  float OUT = S(13), PX = S(20);
  const float IN = S(2), EDGE = S(19);
  float x_end = p.x + w - EDGE;
  float eff_w = S(170);
  bool team = app.team_on(s);
  bool night_long = true, names = true, few = false, fewer = false;
  const std::string sw_long[] = {IC_FILE "  Handoff", IC_TASKS "  To-do", IC_USERS "  Team", IC_NONSTOP "  Nonstop"};
  auto sw_label = [&](int i) { return names ? sw_long[i] : icon_of(sw_long[i]); };
  auto left_w = [&]() {
    float x = EDGE + tw(mbtn) + PX + IN + eff_w + IN + (fewer ? 0 : tw(uc_full) + PX) + OUT + tw(pbtn) + PX + OUT;
    for (int i = 0; i < 4; i++)
      if (!(few && i < 3)) x += tw(sw_label(i)) + PX + IN;
    return x + (few ? 0 : OUT - IN) + tw(night_long ? night_full : night_icon) + PX + OUT;
  };
  auto always = [](const std::string& l) { return l.find("More") != std::string::npos || l.find("Fresh") != std::string::npos || l.find("Remote") != std::string::npos; };
  float rgap = PX + IN, min_right = 0;
  for (auto& [l, on] : rbs)
    if (on && always(l)) min_right += tw(icon_of(l)) + rgap;
  auto fits = [&]() { return p.x + left_w() + min_right <= x_end; };
  float all_right = 0;
  for (auto& [l, on] : rbs)
    if (on) all_right += tw(icon_of(l)) + rgap;
  auto fits_all = [&]() { return p.x + left_w() + all_right <= x_end; };
  if (!fits_all()) eff_w = S(120);
  if (!fits_all()) names = false;
  if (!fits_all()) night_long = false;
  if (!fits()) eff_w = S(90);
  if (!fits()) pbtn = std::string(IC_SHIELD "  ") + IC_CHEV_DOWN;
  if (!fits()) eff_w = S(70);
  if (!fits()) uc_full = "UC";
  std::string mfull = mbtn;
  if (size_t c = mbtn.find("  "); !fits() && c != std::string::npos) mbtn = mbtn.substr(c + 2);
  if (!fits()) pbtn = IC_SHIELD;
  if (!fits()) mbtn = mfull.substr(0, mfull.find("  ")) + "  " IC_CHEV_DOWN;
  if (!fits()) {
    PX = S(12), OUT = S(9), eff_w = S(56), rgap = PX + IN, min_right = 0;
    for (auto& [l, on] : rbs)
      if (on && l.find("More") != std::string::npos) min_right += tw(icon_of(l)) + rgap;
  }
  if (!fits()) few = true;
  if (!fits()) fewer = true, eff_w = S(44);
  float spare = x_end - p.x - left_w() + IN;
  std::set<std::string> rb_shown, rb_long;
  const char* prio[] = {"More", "Fresh", "Remote", "Update docs", "Status report", "Run", "Review", "Research", "Goal", "Subagents", "Compact"};
  for (const char* pick : prio)
    for (auto& [l, on] : rbs)
      if (on && l.find(pick) != std::string::npos && !rb_shown.count(l) && tw(icon_of(l)) + rgap <= spare)
        spare -= tw(icon_of(l)) + rgap, rb_shown.insert(l);
  for (const char* pick : prio)
    for (auto& l : rb_shown)
      if (l.find(pick) != std::string::npos && !rb_long.count(l) && tw(l) - tw(icon_of(l)) <= spare)
        spare -= tw(l) - tw(icon_of(l)), rb_long.insert(l);
  spare = std::max(0.0f, spare);
  float grow = std::min(spare, std::max(0.0f, S(220) - eff_w));
  eff_w += grow, spare -= grow;
  int n_btn = (fewer ? 4 : few ? 5 : 8) + (int)rb_shown.size();
  float pad = spare / n_btn;

  dl->ChannelsSplit(2);
  dl->ChannelsSetCurrent(1);
  float gx0 = p.x + EDGE;
  auto group_end = [&](float x1) {
    float top = p.y + (S(50) - ts * 2.0f) * 0.5f - S(3), bot = top + ts * 2.0f + S(6);
    dl->ChannelsSetCurrent(0);
    dl->AddRectFilled(ImVec2(gx0 - S(3), top), ImVec2(x1 + S(3), bot), panel2, S(10));
    dl->AddRect(ImVec2(gx0 - S(3), top), ImVec2(x1 + S(3), bot), alpha(border, 0.8f), S(10), 0, S(1));
    dl->ChannelsSetCurrent(1);
    gx0 = x1 + OUT;
  };
  ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(0, 0, 0, 0));
  ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, S(8));
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(S(2), ImGui::GetStyle().FramePadding.y));
  std::vector<std::pair<std::string, std::string>> late;
  auto toggle = [&](const char* id, const std::string& label, const char* name, bool on, ImU32 col, const std::string& tip, bool can_move = false) {
    if (few && can_move) {
      late.push_back({(label == "UC" ? IC_MAGIC : label) + "  " + name + (on ? " (on)" : ""), tip});
      if (app.tb_click != late.back().first) return false;
      app.tb_click.clear();
      return true;
    }
    ImVec2 q = ImGui::GetCursorScreenPos();
    float lw = tw(label), bw = lw + PX + pad, bh = ts * 2.0f;
    bool r = ImGui::InvisibleButton(id, ImVec2(bw, bh)), hv = ImGui::IsItemHovered();
    if (on) dl->AddRectFilled(q, ImVec2(q.x + bw, q.y + bh), alpha(col, hv ? 0.3f : 0.2f), S(8));
    else if (hv) dl->AddRectFilled(q, ImVec2(q.x + bw, q.y + bh), hover, S(8));
    dl->AddText(F.medium, ts * 0.9f, ImVec2(q.x + (bw - lw) * 0.5f, q.y + (bh - ts * 0.9f) * 0.5f), on ? col : hv ? text : dim, label.c_str());
    if (hv) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand), ui::tooltip((std::string(name) + (on ? " is on\n" : "\n") + tip).c_str());
    return r;
  };

  auto tbw = [&](const std::string& t, float pad) {
    return ImVec2(ui::text_w(t.c_str(), F.medium, ts * 0.9f) + PX + pad, 0);
  };
  if (ImGui::Button(mbtn.c_str(), tbw(mbtn, pad))) ImGui::OpenPopup("##models");
  float row_top = ImGui::GetItemRectMin().y;
  if (ImGui::BeginPopup("##models")) {
    if (models.empty()) ui::text("Loading models…", F.ui, ts * 0.85f, dim);
    for (auto& m : models) {
      std::string v = jstr(m, "value");
      ImGui::PushID(v.c_str());
      bool on = v == s->model;
      std::string dn = jstr(m, "displayName"), ds = jstr(m, "description"), key = util::lower(v + " " + dn);
      ImU32 mc = key.find("opus") != std::string::npos ? accent : key.find("sonnet") != std::string::npos ? ui::tint(0) : key.find("haiku") != std::string::npos ? ui::tint(3) : key.find("fable") != std::string::npos ? ui::tint(2) : ui::tint(6);
      if (ui::row("##m", dn.c_str(), {.icon = IC_SPARKLE, .col = mc, .sel = on, .right = on ? IC_CHECK : nullptr, .right_col = mc, .w = S(300), .tip = ds.c_str()})) {
        if (!on) app.request_switch(s, v, s->effort);
        ImGui::CloseCurrentPopup();
      }
      ImGui::PopID();
    }
    ImGui::EndPopup();
  }

  ImGui::SameLine(0, IN);
  {
    std::string before = s->effort, e = s->effort;
    if (effort_slider("effort", e, levels, eff_w) && e != before) app.request_switch(s, s->model, e);
  }
  ImGui::SameLine(0, IN);
  ImGui::SetCursorScreenPos(ImVec2(ImGui::GetCursorScreenPos().x, row_top));
  {
    bool on = s->ultracode;
    if (toggle("##uc", uc_full, "Ultracode", on, accent, "Claude works through coding tasks more thoroughly. Uses more of your limit.", fewer)) {
      s->ultracode = !on;
      s->request("apply_flag_settings", {{"settings", {{"ultracode", s->ultracode}}}});
    }
  }
  group_end(ImGui::GetItemRectMax().x);
  ImGui::SameLine(0, OUT);
  {
    bool risky = s->perm_mode == "bypassPermissions";
    if (risky) ImGui::PushStyleColor(ImGuiCol_Text, warn);
    if (ImGui::Button(pbtn.c_str(), tbw(pbtn, pad))) ImGui::OpenPopup("##perm");
    if (risky) ImGui::PopStyleColor();
    if (ImGui::IsItemHovered()) ui::tooltip((std::string("What Claude may do without asking: ") + plabel).c_str());
    group_end(ImGui::GetItemRectMax().x);
  }
  if (ImGui::BeginPopup("##perm")) {
    for (auto& m : modes) {
      ImGui::PushID(m.v);
      std::string v = m.v;
      ImU32 pc = v == "bypassPermissions" ? bad : v == "plan" ? ui::tint(0) : v == "acceptEdits" ? ui::tint(3) : v == "auto" ? ui::tint(2) : v == "dontAsk" ? ui::tint(1) : ui::tint(5);
      const char* pi = v == "bypassPermissions" ? IC_WARN : v == "plan" ? IC_LIST : v == "acceptEdits" ? IC_PENCIL : v == "auto" ? IC_MAGIC : v == "dontAsk" ? IC_LOCK : IC_HAND;
      bool on = s->perm_mode == v;
      if (ui::row("##pm", m.label, {.icon = pi, .col = pc, .sel = on, .right = on ? IC_CHECK : nullptr, .right_col = pc, .w = S(280), .tip = m.desc})) s->set_perm_mode(v), ImGui::CloseCurrentPopup();
      ImGui::PopID();
    }
    ImGui::EndPopup();
  }
  ImGui::SameLine(0, OUT);
  if (toggle("##handoff", sw_label(0), "Handoff", s->handoff, ui::tint(0),
             s->handoff ? "Claude keeps " + util::tilde(s->handoff_path) + " updated as it works"
                        : "Have Claude keep a handoff document up to date as it works, so a fresh session can pick up "
                          "exactly where this one is.", true))
    app.set_handoff(s, !s->handoff);
  ImGui::SameLine(0, IN);
  {
    bool on = app.todo_on(s);
    if (toggle("##todo", sw_label(1), "To-do list", on, ui::tint(3),
               on ? "Claude keeps a task list; the side panel shows progress and what's left. Click to turn off."
                  : "Have Claude keep a task list as it works, so the side panel shows progress and what's left. "
                    "Costs only a few tokens per step.", true))
      app.set_todo(s, !on);
  }
  ImGui::SameLine(0, IN);
  if (toggle("##team", sw_label(2), "Team", team, ui::tint(4),
             team ? "Opus is the main agent; Sonnet and Haiku subagents do the bulk work. Click to turn off here and for new "
                    "sessions in this project."
                  : "One click sets up a main agent with cheaper helpers:\n\n"
                    "Opus, extra high: thinking, decisions, final check\nSonnet: big code changes\n"
                    "Haiku: logs, results, docs and reports\n\nSeparate questions run at the same time. Turns Auto off. "
                    "Remembered for this project.", true))
    app.set_team(s, !team);
  float sw_end = ImGui::GetItemRectMax().x;
  ImGui::SameLine(0, IN);
  if (!few) group_end(sw_end);
  ImGui::SetCursorScreenPos(ImVec2(sw_end + OUT, row_top));
  auto away_choice = [&](const char* id, float w) {
    auto& m = app.store.session_meta(s->id);
    bool away = app.unattended(s), own = away ? !m.limit_how.empty() && m.limit_how != "ask" : app.away_pick.count(s->id) > 0;
    std::string how = away ? app.limit_how(s) : own ? app.away_pick[s->id] : app.store.cfg.value("limit_how_away", std::string("here_fresh"));
    if (app.limit_how_ui(id, how, nullptr, s->account, w)) (away ? m.limit_how : app.away_pick[s->id]) = how, app.save_config();
    ImGui::PushID(id);
    if (own && back_to_default(ts)) {
      if (away) m.limit_how.clear();
      else app.away_pick.erase(s->id);
      app.save_config();
    }
    ImGui::PopID();
  };
  auto limit_head = [&] {
    ui::text("At a usage limit", F.semi, ts * 0.85f, dim);
    ui::info("What this chat does when an account's limit is used up. The default comes from Settings; a change here is for this chat only.");
  };
  {
    bool ns = app.nonstop_on(s);
    if (toggle("##nonstop", sw_label(3), "Nonstop", ns, ui::tint(1),
               ns ? "Claude doesn't ask you anything and carries on until everything is done. Press Stop to pause it; click for its options or to turn it off."
                  : "Claude never stops to ask you: it decides by itself, bypasses permissions and carries on until everything is done."))
      ImGui::OpenPopup("##nonstoppop");
    if (ImGui::BeginPopup("##nonstoppop")) {
      auto& m = app.store.session_meta(s->id);
      ImGui::PushFont(F.ui, ts * 0.9f);
      ui::text(IC_NONSTOP "  Nonstop", F.semi, ts * 0.92f);
      ui::info("Claude never asks you anything, bypasses permissions and carries on until everything is done. No time limit: Overnight is the same with an end time.");
      ImGui::Dummy(ImVec2(0, S(4)));
      limit_head();
      bool away = app.unattended(s);
      away_choice("ns", S(440));
      ImGui::Dummy(ImVec2(0, S(6)));
      if (ui::button(ns ? "Turn Nonstop off" : IC_NONSTOP "  Turn Nonstop on", ImVec2(S(440), 0), !ns)) {
        app.set_nonstop(s, !ns);
        if (!away) m.limit_how = app.away_pick.count(s->id) ? app.away_pick[s->id] : "", app.away_pick.erase(s->id), app.save_config();
        ImGui::CloseCurrentPopup();
      }
      if (!ns && !s->busy && s->bg_live.empty() && ImGui::IsItemHovered()) ui::tooltip("In an idle chat it starts with your next message.");
      ImGui::PopFont();
      ImGui::EndPopup();
    }
  }
  ImGui::SameLine(0, IN);
  {
    auto& m = app.store.session_meta(s->id);
    bool night = app.overnight_on(s), ac = app.auto_continue(s);
    std::string lab = night_long ? night_full : night_icon;
    if (toggle("##night", lab, night ? "Overnight mode" : "Auto-continue", night || ac, ui::tint(2),
               night ? "Until " + util::fmt_clock(m.overnight_until) + " Claude works on its own. Click for options."
                     : app.limit_how_text(ac ? app.limit_how(s) : "off", s->account) + "\n\nClick to change it, or to start Overnight mode."))
      ImGui::OpenPopup("##nightpop");
    group_end(ImGui::GetItemRectMax().x);
    if (ImGui::BeginPopup("##nightpop")) {
      static int hours = 8;
      ImGui::PushFont(F.ui, ts * 0.9f);
      if (!night) {
        ui::text(IC_CLOCK "  Auto-continue at a usage limit", F.semi, ts * 0.92f);
        ui::info("What this chat does when an account's limit is used up. The default comes from Settings; a change here is for this chat only.");
        ImGui::Dummy(ImVec2(0, S(4)));
        bool acv = ac;
        std::string how = app.limit_how(s);
        if (app.limit_how_ui("ac", how, app.nonstop_on(s) ? nullptr : &acv, s->account, S(440))) {
          m.auto_continue = acv ? "on" : "off";
          m.limit_how = how;
          app.save_config();
        }
        if (!app.nonstop_on(s) && (!m.auto_continue.empty() || !m.limit_how.empty())) {
          if (back_to_default(ts)) m.auto_continue.clear(), m.limit_how.clear(), app.save_config();
        }
        ImGui::Dummy(ImVec2(0, S(6)));
        ImGui::Separator();
        ImGui::Dummy(ImVec2(0, S(4)));
      }
      ui::text(IC_MOON "  Overnight mode", F.semi, ts * 0.92f);
      ui::info("Nonstop with an end time: Claude never asks, bypasses permissions and keeps your effort until then. Your settings come back after.");
      ImGui::Dummy(ImVec2(0, S(4)));
      limit_head();
      away_choice("night", S(440));
      std::string away_how = app.unattended(s) ? "" : app.away_pick.count(s->id) ? app.away_pick[s->id] : "default";
      ImGui::Dummy(ImVec2(0, S(6)));
      if (night) {
        ui::text(("Working on its own until " + util::fmt_clock(m.overnight_until) + "  (" +
                  util::fmt_until(m.overnight_until) + ")").c_str(), F.ui, ts * 0.85f, dim);
        ImGui::Dummy(ImVec2(0, S(4)));
        if (ui::button("Stop overnight mode", ImVec2(S(300), 0))) {
          app.stop_overnight(s, false);
          ImGui::CloseCurrentPopup();
        }
      } else {
        ui::text("How long will you be away?", F.ui, ts * 0.85f);
        float hf = (float)hours;
        ImGui::SetNextItemWidth(S(320));
        if (sui::slider(&hf, 1, 14, true, (std::to_string(hours) + (hours == 1 ? " hour, to " : " hours, to ") + util::fmt_clock(util::now() + hours * 3600.0)).c_str()))
          hours = (int)std::lround(hf);
        ImGui::Dummy(ImVec2(0, S(4)));
        bool history = false;
        for (auto& it : s->items) history |= it.kind == ItemKind::User;
        bool idle = !s->busy && s->bg_live.empty();
        if (ui::button(idle ? IC_MOON "  Start with my next message" : IC_MOON "  Start overnight mode", ImVec2(S(320), 0), true)) {
          app.start_overnight(s, hours, false, away_how);
          ImGui::CloseCurrentPopup();
        }
        if (idle && history) {
          ImGui::Dummy(ImVec2(0, S(2)));
          if (ui::button(IC_PLAY "  Carry on now with what's here", ImVec2(S(320), 0))) {
            app.start_overnight(s, hours, true, away_how);
            ImGui::CloseCurrentPopup();
          }
        }
      }
      ImGui::PopFont();
      ImGui::EndPopup();
    }
  }

  float bx = x_end;
  auto rbtn = [&](const char* label_full, const char* tip, bool always = false) {
    std::string lf = label_full;
    bool compact = !rb_long.count(lf);
    std::string label = compact ? icon_of(lf) + "##" + lf : lf;
    float bw = tw(compact ? icon_of(lf) : lf) + PX;
    bw += pad;
    (void)always;
    if (!rb_shown.count(lf)) {
      app.tb_overflow.push_back({lf, tip});
      if (app.tb_click == lf) {
        app.tb_click.clear();
        return true;
      }
      return false;
    }
    bx -= bw;
    ImGui::SetCursorScreenPos(ImVec2(bx, p.y + row_y + (S(50) - ts * 2.0f) * 0.5f));
    bx -= IN;
    bool r = ImGui::Button(label.c_str(), ImVec2(bw, 0));
    if (ImGui::IsItemHovered()) ui::tooltip(compact ? (lf.substr(lf.find("  ") + 2) + ": " + tip).c_str() : tip);
    return r;
  };
  if (rbtn(IC_LIST "  More", "Every important command as a button: compact, branch, retry, undo, review, export…", true))
    ImGui::OpenPopup("##cmds");
  app.draw_commands_menu(s);
  app.tb_overflow = late;
  {
    std::string rl = s->rc_wanted ? IC_PHONE "  Remote on" : IC_PHONE "  Remote";
    if (s->rc_wanted) ImGui::PushStyleColor(ImGuiCol_Text, ok);
    bool r = app.store.cfg.value("tb_remote", true) && rbtn(rl.c_str(), "Remote Control: continue this session from your phone");
    if (s->rc_wanted) ImGui::PopStyleColor();
    if (r) ImGui::OpenPopup("##remote");
    app.draw_remote_popup(s);
  }
  if (app.store.cfg.value("tb_run", true) && rbtn(IC_PLAY "  Run", "Project actions: build, test… (output can go straight to Claude)"))
    ImGui::OpenPopup("##actions");
  app.draw_actions_menu(s);
  if (app.store.cfg.value("tb_fresh", true) && rbtn(IC_FORWARD "  Fresh", "Continue in a new session with clean context (uses the handoff)"))
    app.ask_fresh(s);
  if (app.store.cfg.value("tb_progress", true) && rbtn(IC_COMMENTS "  Status report", "Claude answers on the side what's done and what's left, without stopping (Ctrl+P)")) app.progress_report(s);
  if (app.store.cfg.value("tb_docs", true) && rbtn(IC_BOOK "  Update docs", "Claude writes what was found, tried and what's next into this project's notes. Sent after the current turn. Edit the message in the project's settings"))
    app.update_docs(s);
  if (app.store.cfg.value("tb_review", false) && rbtn(IC_CHECK "  Review", "Review & test the last change, this session, today or the whole project (subagents)"))
    app.open_review();
  if (app.store.cfg.value("tb_research", false) && rbtn(IC_SEARCH "  Research", "Research a topic with parallel subagents and sources")) app.open_research("");
  if (app.store.cfg.value("tb_goal", false) && rbtn(IC_TARGET "  Goal", "Keep Claude working until a goal is met (/goal), or repeat a prompt (/loop)"))
    app.open_goal();
  if (app.store.cfg.value("tb_swarm", false) && rbtn(IC_ROBOT "  Subagents", "Split a task across parallel subagents on a model you choose")) app.show_swarm = true;
  if (!s->busy && app.store.cfg.value("tb_compact", false) && rbtn(IC_INBOX "  Compact", "Summarize the conversation to free up context (/compact)")) {
    app.compact_session(s);
  }
  gx0 = bx + IN;
  if (!rb_shown.empty()) group_end(x_end);
  ImGui::PopStyleVar(2);
  ImGui::PopStyleColor();
  dl->ChannelsMerge();
  ImGui::PopFont();
  ImGui::PopStyleVar();
  dl->AddLine(ImVec2(p.x, p.y + h - 1), ImVec2(p.x + w, p.y + h - 1), alpha(border, 0.5f));
  ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + h));
  ImGui::Dummy(ImVec2(0, 0));
}

struct SlashItem {
  std::string name, desc, hint;
  bool native;
  std::vector<std::string> aliases;
};

static std::vector<SlashItem> slash_items(Session* s, bool multi) {
  std::vector<SlashItem> v;
  static const SlashItem natives[] = {
      {"progress", "Progress report without stopping Claude", "", true},
      {"btw", "Ask something on the side without interrupting", "<question>", true},
      {"handoff", "Toggle the self-updating handoff document", "", true},
      {"fresh", "Continue in a new session with clean context", "", true},
      {"account", "Move this session to another account", "<number>", true},
      {"swarm", "Split a task across parallel subagents", "<task>", true},
      {"docs", "Update this project's notes with what was found and what's next", "", true},
      {"retry", "Ask the last message again: the chat goes back to it", "", true},
      {"research", "Research a topic thoroughly with subagents and sources", "<topic>", true},
      {"export-md", "Export this conversation as Markdown", "", true},
      {"export-html", "Export this conversation as a web page", "", true},
      {"undo", "Undo Claude's file changes from the last message", "", true},
      {"redo", "Redo the last undo", "", true},
      {"branch", "Branch a new session from this point", "", true},
      {"terminal", "Show or hide the terminal pane", "", true},
      {"search", "Search all conversations", "", true},
      {"prompts", "Open the prompt library", "", true},
      {"nonstop", "Never ask, carry on until everything is done (on/off)", "[on|off]", true},
      {"overnight", "Work unattended for some hours", "<hours>|off", true},
      {"remote", "Remote Control: continue from your phone", "", true},
      {"help", "Keyboard shortcuts and commands", "", true}};
  for (auto& n : natives)
    if (multi || n.name != "account") v.push_back(n);
  if (s && s->init.contains("commands"))
    for (auto& c : s->init["commands"]) {
      std::string n = jstr(c, "name");
      std::string d = jstr(c, "description");
      if (n.empty()) continue;
      v.push_back({n, d, jstr(c, "argumentHint"), false, {}});
      if (c.contains("aliases") && c["aliases"].is_array())
        for (auto& a : c["aliases"])
          if (a.is_string()) v.back().aliases.push_back(a.get<std::string>());
    }
  return v;
}

static bool leading_command(Session* s, bool multi, const std::string& text, SlashItem& it, size_t& len) {
  if (text.size() < 2 || text[0] != '/') return false;
  len = std::min(text.size(), text.find_first_of(" \n"));
  std::string n = text.substr(1, len - 1);
  if (n.empty() || n.size() > 100) return false;
  for (auto& i : slash_items(s, multi))
    if (i.name == n || std::find(i.aliases.begin(), i.aliases.end(), n) != i.aliases.end()) return it = i, true;
  return false;
}

static int composer_cb(ImGuiInputTextCallbackData* d) {
  auto* c = (Composer*)d->UserData;
  if (d->EventFlag == ImGuiInputTextFlags_CallbackHistory && !c->history.empty()) {
    if (d->EventKey == ImGuiKey_UpArrow) {
      if (c->hist_pos < 0) c->hist_pos = (int)c->history.size();
      if (c->hist_pos > 0) c->hist_pos--;
    } else if (d->EventKey == ImGuiKey_DownArrow) {
      if (c->hist_pos >= 0) c->hist_pos++;
      if (c->hist_pos >= (int)c->history.size()) c->hist_pos = -1;
    }
    d->DeleteChars(0, d->BufTextLen);
    if (c->hist_pos >= 0) d->InsertChars(0, c->history[c->hist_pos].c_str());
  }
  if (d->EventFlag == ImGuiInputTextFlags_CallbackAlways && c->focus) {
    d->CursorPos = d->SelectionEnd = d->BufTextLen;
    d->SelectionStart = c->select_all ? 0 : d->BufTextLen;
    c->focus = c->select_all = c->refocus = false;
  }
  if (d->EventFlag == ImGuiInputTextFlags_CallbackAlways) {
    if (c->refocus) {
      d->CursorPos = d->SelectionStart = d->SelectionEnd = c->caret_len == d->BufTextLen ? c->caret : d->BufTextLen;
      c->refocus = false;
    }
    c->caret = d->CursorPos, c->caret_len = d->BufTextLen;
  }
  return 0;
}

// typing goes to the message box, also after a click on the chat
static void keep_typing(App& app, Session* s, Composer& c, ImGuiID box) {
  ImGuiContext& g = *ImGui::GetCurrentContext();
  ImGuiIO& io = ImGui::GetIO();
  auto& in = io.InputQueueCharacters;
  if (g.ActiveId == box) {
    c.active_t = g.Time;
    if (!c.pending.empty() && !c.refocus && !c.focus) {
      c.pending.insert(c.pending.end(), in.begin(), in.end());
      in.resize(0);
      for (ImWchar ch : c.pending) in.push_back(ch);
      c.pending.clear();
    }
    return;
  }
  if (s != app.cur() || app.terminal_focused || g.ActiveId || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) {
    c.active_t = -1, c.pending.clear();
    return;
  }
  if (c.active_t >= 0 && !c.focus && !c.refocus) {
    bool meant = std::max(io.MouseClickedTime[0], io.MouseClickedTime[1]) >= c.active_t - 0.3;
    for (ImGuiKey k : {ImGuiKey_Escape, ImGuiKey_Enter, ImGuiKey_KeypadEnter, ImGuiKey_Tab}) meant |= ImGui::IsKeyDown(k) || ImGui::IsKeyReleased(k);
    if (!meant) c.refocus = true;
    c.active_t = -1;
  }
  // a space on its own presses the button used last
  bool letters = !in.empty() && !(io.KeyCtrl && !io.KeyAlt) && !io.KeySuper && (in[0] > ' ' || !c.pending.empty() || !g.NavId);
  if (letters) {
    for (ImWchar ch : in)
      if (ch >= ' ' && ch != 127) c.pending.push_back(ch);
    in.resize(0);
    if (!c.pending.empty() && !c.focus) c.refocus = true;
  }
}

static float edit_note_h() { return text_size() * 1.9f; }
void Composer::edit(const std::string& t, const std::vector<std::string>& images) {
  if (editing) {
    text += (util::trim(text).empty() ? "" : "\n\n") + t;
    attachments.insert(attachments.end(), images.begin(), images.end());
  } else {
    put_by.swap(text), put_by_attachments.swap(attachments), put_by_files.swap(files);
    text = t, attachments = images, files.clear();
  }
  editing = focus = true;
}
void Composer::end_edit() {
  editing = false, replaces.clear();
  text = std::exchange(put_by, {}), attachments = std::exchange(put_by_attachments, {}), files = std::exchange(put_by_files, {});
}

void App::take_back(Session* s, const std::string& uuid, bool edit) {
  std::string t;
  std::vector<std::string> images;
  for (auto& it : s->items)
    if (it.uuid == uuid && it.kind == ItemKind::User) t = it.text, images = it.images;
  std::string id = s->id;
  s->withdraw(uuid, [this, id, t, images, edit](bool taken) mutable {
    Session* s = find(id);
    if (!s) return;
    if (!taken) return toast("Too late: Claude already has that message", warn);
    undo_notes(s, t);
    if (edit) composers[s].edit(t, images);
    else toast("Taken back. Claude never got it.");
  });
}

static void draw_input(App& app, Session* s, float w) {
  float ts = text_size();
  Composer& c = app.composers[s];
  ImGuiIO& io = ImGui::GetIO();
  bool busy = s->busy;

  if (c.editing) {
    bool sent = c.text.empty() && c.attachments.empty() && c.files.empty() && ImGui::GetActiveID() != ImGui::GetID("##input");
    float cx = ImGui::GetCursorPosX(), cy = ImGui::GetCursorPosY();
    ImGui::AlignTextToFramePadding();
    bool back = !c.replaces.empty(), files = false;
    for (auto& it : s->items) files |= back && it.uuid == c.replaces && !it.snap.empty();
    ui::text(!back   ? IC_PENCIL "  Editing your queued message. Claude gets it only when you send it."
             : files ? IC_PENCIL "  Editing an earlier message. Sending it replaces everything after it and puts the files back to then."
                     : IC_PENCIL "  Editing an earlier message. Sending it replaces everything after it.",
             F.medium, ts * 0.82f, accent);
    ImGui::SameLine();
    ImGui::PushFont(F.medium, ts * 0.8f);
    if (ui::ghost_button(back ? "Cancel" : "Discard it") || (sent && !back)) c.end_edit();
    ImGui::PopFont();
    if (ImGui::IsItemHovered()) ui::tooltip(back ? "Leave the chat as it is" : c.put_by.empty() ? "Don't send it at all" : "Don't send it at all. What you were typing before comes back.");
    ImGui::SetCursorPos(ImVec2(cx, cy + edit_note_h()));
  }

  {
    float cx = ImGui::GetCursorPosX();
    app.draw_attachments(c, w);
    ImGui::SetCursorPosX(cx);
  }

  std::vector<SlashItem> matches;
  bool slash_mode = c.text.starts_with("/") && c.text.find(' ') == std::string::npos &&
                    c.text.find('\n') == std::string::npos;
  if (slash_mode) {
    std::string q = c.text.substr(1);
    for (auto& it : slash_items(s, app.multi()))
      if (util::icontains(it.name, q)) matches.push_back(it);
    std::stable_sort(matches.begin(), matches.end(),
                     [&](auto& a, auto& b) { return util::starts_with(a.name, q) > util::starts_with(b.name, q); });
    if (matches.size() > 60) matches.resize(60);
    c.slash_sel = std::clamp(c.slash_sel, 0, std::max(0, (int)matches.size() - 1));
  }
  bool popup = slash_mode && !matches.empty() && !(matches.size() == 1 && "/" + matches[0].name == c.text);
  bool accept = false;
  bool input_active = ImGui::GetActiveID() == ImGui::GetID("##input");
  if (popup && input_active) {
    if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) c.slash_sel = std::min((int)matches.size() - 1, c.slash_sel + 1);
    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) c.slash_sel = std::max(0, c.slash_sel - 1);
    if (ImGui::IsKeyPressed(ImGuiKey_Tab, false) || (ImGui::IsKeyPressed(ImGuiKey_Enter, false) && !io.KeyShift))
      accept = true;
  }

  float line_h = ts * 1.38f;
  int lines = std::max(1, count_lines(c.text) + (c.text.ends_with("\n") ? 1 : 0));
  float box_h = std::clamp(lines * line_h + S(64), S(96), std::max(S(96), std::min(S(600), ImGui::GetWindowHeight() * 0.45f)));
  ImVec2 p = ImGui::GetCursorScreenPos();

  if (popup) {
    float row = ts * 2.3f;
    float ph = std::min(row * matches.size() + S(12), S(400));
    ImGui::SetNextWindowPos(ImVec2(p.x, p.y - ph - S(8)));
    ImGui::SetNextWindowSize(ImVec2(w, ph));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(6), S(6)));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, S(12));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, panel2);
    ImGui::Begin("##slashpop", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav |
                     ImGuiWindowFlags_NoSavedSettings);
    ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
    for (int i = 0; i < (int)matches.size(); i++) {
      auto& m = matches[i];
      ImVec2 r0 = ImGui::GetCursorScreenPos();
      float rw = ImGui::GetContentRegionAvail().x;
      ImGui::PushID(i);
      if (ImGui::InvisibleButton("m", ImVec2(rw, row))) {
        c.slash_sel = i;
        accept = true;
      }
      bool hv = ImGui::IsItemHovered();
      ImGui::PopID();
      auto* pdl = ImGui::GetWindowDrawList();
      if (i == c.slash_sel || hv) pdl->AddRectFilled(r0, ImVec2(r0.x + rw, r0.y + row), i == c.slash_sel ? hover : alpha(hover, 0.5f), S(7));
      if (i == c.slash_sel && (ImGui::IsKeyPressed(ImGuiKey_DownArrow) || ImGui::IsKeyPressed(ImGuiKey_UpArrow)))
        ImGui::SetScrollHereY();
      std::string nm = "/" + m.name;
      pdl->AddText(F.mono, ts * 0.88f, ImVec2(r0.x + S(10), r0.y + (row - ts * 0.88f) * 0.5f), accent, nm.c_str());
      float nx = r0.x + S(10) + std::max(S(190), ui::text_w(nm.c_str(), F.mono, ts * 0.88f) + S(16));
      float room = r0.x + rw - nx - S(8), fs = ts * 0.82f, cy = r0.y + row * 0.5f;
      float hw = m.hint.empty() ? 0 : std::min(ui::text_w(m.hint.c_str(), F.ui, fs) + S(16), m.desc.empty() ? room : room * 0.6f);
      float dw = std::min(ui::text_w(m.desc.c_str(), F.ui, fs) + 1, room - hw);
      ui::dtext(pdl, ImVec2(nx, cy), util::replace_all(m.desc, "\n", " ").c_str(), F.ui, fs, dim, dw);
      if (hw > 0) ui::dtext(pdl, ImVec2(nx + (m.desc.empty() ? 0 : dw + S(16)), cy), m.hint.c_str(), F.ui, fs, alpha(accent, 0.75f), hw - S(16) + 1);
    }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
  }
  if (accept && c.slash_sel < (int)matches.size()) {
    c.text = "/" + matches[c.slash_sel].name + (matches[c.slash_sel].hint.empty() && !matches[c.slash_sel].native ? "" : " ");
    c.focus = true;
    if (matches[c.slash_sel].hint.empty() && ImGui::IsKeyPressed(ImGuiKey_Enter, false) &&
        matches[c.slash_sel].name != "btw" && matches[c.slash_sel].name != "account") {
      app.submit(s, c, "");
      accept = false;
    }
  }

  auto* dl = ImGui::GetWindowDrawList();
  bool focused_box = input_active;
  dl->AddRectFilled(p, ImVec2(p.x + w, p.y + box_h), panel2, S(16));
  dl->AddRect(p, ImVec2(p.x + w, p.y + box_h), focused_box ? alpha(accent, 0.45f) : border, S(16), 0, S(1.2f));

  float bar_h = S(40);
  ImGui::SetCursorScreenPos(ImVec2(p.x + S(4), p.y + S(4)));
  ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(0, 0, 0, 0));
  ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, IM_COL32(0, 0, 0, 0));
  ImGui::PushStyleColor(ImGuiCol_FrameBgActive, IM_COL32(0, 0, 0, 0));
  ImGui::PushStyleColor(ImGuiCol_ScrollbarBg, IM_COL32(0, 0, 0, 0));
  ImGui::PushStyleColor(ImGuiCol_NavCursor, IM_COL32(0, 0, 0, 0));
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(S(12), S(10)));
  ImGui::PushFont(F.ui, ts);
  {
    ImGuiID iid = ImGui::GetID("##input");
    if (!popup && !io.WantTextInput && io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_A, false) && !c.text.empty() &&
        !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
      c.focus = c.select_all = true;
    // the active field keeps its own copy of the text
    if (ImGuiInputTextState* st = ImGui::GetInputTextState(iid); st && ImGui::GetActiveID() == iid &&
        std::string_view(st->TextA.Data ? st->TextA.Data : "", st->TextLen) != c.text) {
      st->ReloadUserBufAndMoveToEnd();
    }
  }
  keep_typing(app, s, c, ImGui::GetID("##input"));
  if ((c.focus || c.refocus) && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) ImGui::SetKeyboardFocusHere();
  bool alt_enter = input_active && io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_Enter, false);
  ImGuiInputTextFlags fl = ImGuiInputTextFlags_WordWrap | ImGuiInputTextFlags_CallbackAlways;
  if (accept || !popup) fl |= ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CtrlEnterForNewLine;
  if (!popup && (c.text.empty() || c.hist_pos >= 0)) fl |= ImGuiInputTextFlags_CallbackHistory;
  SlashItem cmd;
  size_t cmd_len = 0;
  bool known = leading_command(s, app.multi(), c.text, cmd, cmd_len);
  float cmd_w = known ? ImMin(ui::text_w(c.text.substr(0, cmd_len).c_str(), F.ui, ts), w - S(40)) : 0;
  ImGuiWindow* in_win = nullptr;
  for (ImGuiWindow* cw : ImGui::GetCurrentWindow()->DC.ChildWindows)
    if (cw->ChildId == ImGui::GetID("##input")) in_win = cw;
  float in_scroll = in_win ? in_win->Scroll.y : 0;
  ImVec2 cmd_p(p.x + S(16), p.y + S(14) - in_scroll);
  if (known && in_scroll < ts)
    dl->AddRectFilled(ImVec2(cmd_p.x - S(4), cmd_p.y - S(2)), ImVec2(cmd_p.x + cmd_w + S(4), cmd_p.y + ts + S(3)), alpha(accent, 0.2f), S(5));
  bool entered = ImGui::InputTextMultiline("##input", &c.text, ImVec2(w - S(8), box_h - bar_h - S(4)), fl, composer_cb, &c);
  if (accept) c.focus = true;  // the Enter that picked a command must not add a line break
  if (known) {
    // recolour the letters the field just drew
    for (ImGuiWindow* cw : ImGui::GetCurrentWindow()->DC.ChildWindows)
      if (cw->ChildId == ImGui::GetID("##input"))
        for (ImDrawVert& v : cw->DrawList->VtxBuffer)
          if (v.col == ImGui::GetColorU32(ImGuiCol_Text) && v.pos.y < cmd_p.y + ts * 1.2f && v.pos.x < cmd_p.x + cmd_w + 0.5f) v.col = accent;
    if (!cmd.hint.empty() && c.text.find_first_not_of(' ', cmd_len) == std::string::npos && in_scroll < 1) {
      float hx = cmd_p.x + ui::text_w((c.text + (c.text.size() == cmd_len ? " " : "")).c_str(), F.ui, ts) + S(3);
      ui::dtext(dl, ImVec2(hx, cmd_p.y + ts * 0.5f), cmd.hint.c_str(), F.ui, ts, faint, p.x + w - S(16) - hx);
    }
  }
  if (c.text.empty() && !ImGui::IsItemActive()) {
    const char* hint = busy ? "Add to what Claude is doing — it picks this up without stopping…"
                            : "Message Claude…   ( / for commands )";
    dl->AddText(F.ui, ts, ImVec2(p.x + S(16), p.y + S(14)), faint, hint);
  } else if (c.text.empty() && busy) {
    dl->AddText(F.ui, ts, ImVec2(p.x + S(16), p.y + S(14)), faint, "Add to what Claude is doing…");
  }
  ImGui::PopFont();
  ImGui::PopStyleVar();
  ImGui::PopStyleColor(5);
  if (ImGui::IsItemActive() && io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_V, false)) {
    std::string clip = util::get_clipboard();
    if (clip.empty()) {
      std::string img = app.paste_clipboard_image();
      if (!img.empty()) c.attachments.push_back(img);
    }
  }

  float by = p.y + box_h - bar_h;
  ImGui::SetCursorScreenPos(ImVec2(p.x + S(10), by + (bar_h - ts * 1.9f) * 0.5f));
  if (ui::icon_button("attach", IC_PLUS, "Attach photos, files, a screenshot, a saved prompt… (or drop files on the window)",
                      false, ts * 0.95f))
    ImGui::OpenPopup("##attachmenu");
  app.attach_menu(s, c);
  ImGui::SameLine(0, S(2));
  {
    bool rec = app.voice.rec != nullptr;
    std::string tip = rec ? "Stop and transcribe (" + util::fmt_duration(util::now() - app.voice.started) + ")"
                          : "Dictate (local Whisper, nothing leaves this computer)";
    if (ui::icon_button("mic", rec ? IC_STOP : IC_MIC, tip.c_str(), rec, ts * 0.95f)) app.toggle_voice(s);
  }
  ImGui::SameLine(0, S(2));
  if (ui::icon_button("term", IC_TERMINAL, app.term_open ? "Hide the terminal (Ctrl+`)" : "Terminal in this project (Ctrl+`)",
                      app.term_open, ts * 0.95f))
    app.term_open = !app.term_open;
  ImGui::SameLine(0, S(2));
  app.draw_mode_button(s);
  float bh = ts * 1.95f;
  bool has = !util::trim(c.text).empty() || !c.attachments.empty() || !c.files.empty();
  bool can_ask = busy && has && s->alive && c.attachments.empty() && c.files.empty() && util::trim(c.text)[0] != '/';
  bool slim = w < S(720);
  auto pill_w = [&](const char* label) { return ui::text_w(label, F.semi, ts * 0.86f) + S(26); };
  const char *l_later = slim ? IC_CLOCK : IC_CLOCK "  After", *l_ask = slim ? IC_COMMENTS : IC_COMMENTS "  Ask";
  float pills = S(18) + pill_w(busy ? IC_SEND "  Add" : IC_SEND "  Send") + (busy ? pill_w(IC_STOP "  Stop") + S(8) : 0) + (busy && has ? pill_w(l_later) + S(8) : 0) + (can_ask ? pill_w(l_ask) + S(8) : 0);
  ImGui::SameLine(0, S(8));
  {
    ImVec2 q = ImGui::GetCursorScreenPos();
    dl->AddLine(ImVec2(q.x, by + bar_h * 0.5f - S(8)), ImVec2(q.x, by + bar_h * 0.5f + S(8)), border, S(1));
    ImGui::SetCursorScreenPos(ImVec2(q.x + S(9), by + (bar_h - ts * 1.5f) * 0.5f));
    app.draw_status_chips(s, p.x + w - pills);
  }

  float bx = p.x + w - S(10);
  auto pill = [&](const char* id, const char* label, ImU32 bgc, ImU32 fg, const char* tip) {
    float bw = pill_w(label);
    bx -= bw;
    ImVec2 q(bx, by + (bar_h - bh) * 0.5f);
    bx -= S(8);
    ImGui::SetCursorScreenPos(q);
    bool r = ImGui::InvisibleButton(id, ImVec2(bw, bh));
    bool hv = ImGui::IsItemHovered();
    if (hv) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    dl->AddRectFilled(q, ImVec2(q.x + bw, q.y + bh), hv ? mix(bgc, theme::text, 0.1f) : bgc, S(10));
    dl->AddText(F.semi, ts * 0.86f, ImVec2(q.x + S(13), q.y + (bh - ts * 0.86f) * 0.5f), fg, label);
    if (hv && tip) ui::tooltip(tip);
    return r;
  };
  bool do_send = false, do_later = false;
  if (busy) {
    if (pill("stop", IC_STOP "  Stop", alpha(bad, 0.22f), bad, "Interrupt Claude")) s->interrupt();
    if (has && pill("later", l_later, raised, text, "After: queue for after the current task (Alt+Enter)"))
      do_later = true;
    if (pill("send", IC_SEND "  Add", has ? accent : raised, has ? on_accent : faint,
             "Claude reads this at its next step and keeps going (Enter)"))
      do_send = has;
    if (can_ask && !util::trim(c.text).empty() &&
        pill("ask", l_ask, raised, text,
             "Ask: get an answer right away while Claude keeps working. The task itself doesn't see the question (same as /btw)")) {
      std::string q = util::trim(c.text);
      c.history.push_back(q);
      c.hist_pos = -1;
      c.text.clear();
      c.focus = true;
      s->ask_side(q, q);
    }
  } else {
    if (pill("send", IC_SEND "  Send", has ? accent : raised, has ? on_accent : faint, "Enter"))
      do_send = has;
  }
  if ((entered && !accept && !popup) || alt_enter) {
    if (alt_enter && busy) do_later = true;
    else do_send = true;
  }
  if (do_later || do_send) c.focus = true;
  if (do_later) app.submit(s, c, "later");
  else if (do_send) app.submit(s, c, busy ? "next" : "");
  // Esc never stops Claude, only Stop does
  ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + box_h));
  ImGui::Dummy(ImVec2(0, 0));
}

static void hover_actions(App& app, const std::string& src, ImVec2 tl, ImVec2 br, const char* id,
                          const std::vector<std::string>* imgs = nullptr) {
  if (!ImGui::IsMouseHoveringRect(tl, br) || !ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) return;
  ImVec2 keep = ImGui::GetCursorScreenPos();
  float ts = text_size();
  ImGui::SetCursorScreenPos(ImVec2(br.x - S(64), tl.y - S(2)));
  ImGui::PushID(id);
  static ImGuiID copied_id = 0;
  static double copied_t = -10;
  ImGuiID cid = ImGui::GetID("c");
  bool just = copied_id == cid && util::now() - copied_t < 1.5;
  if (ui::icon_button("c", just ? IC_CHECK : IC_COPY, just ? "Copied" : "Copy", just, ts * 0.8f)) {
    std::string img;
    if (imgs)
      for (auto& i : *imgs)
        if (i != "[image]" && util::exists(i)) img = i;
    if (!img.empty() && util::trim(src).empty())
      app.copy_picture(img);
    else util::set_clipboard(src);
    copied_id = cid, copied_t = util::now();
  }
  ImGui::SameLine(0, 0);
  if (ui::icon_button("s", IC_EYE, "Select text", false, ts * 0.8f)) {
    app.select_text = src;
    app.show_select = true;
  }
  ImGui::PopID();
  ImGui::SetCursorScreenPos(keep);
}

static void draw_item(App& app, Session* s, int idx, float w) {
  Item& it = s->items[idx];
  float ts = text_size();
  auto* dl = ImGui::GetWindowDrawList();
  ImGui::PushID(idx);
  switch (it.shown()) {
    case ItemKind::User: {
      float maxw = w * 0.78f;
      int nlines = count_lines(it.text);
      float tw = 0;
      for (auto& l : util::split(it.text, '\n')) tw = std::max(tw, ui::text_w(l.c_str(), F.ui, ts));
      if (nlines <= 40) tw = std::max(tw, md::fit_width(it.text, it.version, it.cache, maxw - S(36), md::Opts{ts, text, true, true}));  // a list is wider than its plain text
      float bw = std::min(maxw, tw + S(36));
      bw = std::max(bw, S(60));
      float x = w - bw;
      ImVec2 p0 = ImGui::GetCursorScreenPos();
      ImGui::SetCursorScreenPos(ImVec2(p0.x + x + S(18), p0.y + S(12)));
      ImGui::BeginGroup();
      dl->ChannelsSplit(2);
      dl->ChannelsSetCurrent(1);
      static std::map<std::pair<Session*, int>, bool> expanded;
      bool& ex = expanded[{s, idx}];
      if (nlines > 40 && !ex) {
        size_t cut = 0;
        for (int l = 0; l < 30 && cut != std::string::npos; l++) cut = it.text.find('\n', cut + 1);
        static std::map<std::pair<Session*, int>, std::shared_ptr<void>> pcache;
        md::render(it.text.substr(0, cut) + "\n…", it.version, pcache[{s, idx}], bw - S(36), md::Opts{ts, text, true, true});
      } else {
        md::render(it.text, it.version, it.cache, bw - S(36), md::Opts{ts, text, true, true});
      }
      if (nlines > 40) {
        std::string lbl = ex ? std::string(IC_CHEV_DOWN "  Show less") : std::string(IC_CHEV_RIGHT "  Show all ") + std::to_string(nlines) + " lines";
        if (ImGui::SmallButton(lbl.c_str())) ex = !ex;
      }
      for (auto& img : it.images) {
        if (img == "[image]") {
          ui::text(IC_IMAGE "  image", F.ui, ts * 0.85f, dim);
          continue;
        }
        const Tex* t = images::file(img);
        if (t && !t->failed) {
          float iw = std::min(bw - S(36), (float)t->w);
          ImGui::Image((ImTextureID)t->imid(), ImVec2(iw, t->h * iw / t->w));
          if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand), ui::tooltip("Click to enlarge");
          if (ImGui::IsItemClicked()) app.view_img = img;
        }
      }
      ImGui::EndGroup();
      ImVec2 e = ImGui::GetItemRectMax();
      dl->ChannelsSetCurrent(0);
      dl->AddRectFilled(ImVec2(p0.x + x, p0.y), ImVec2(p0.x + w, e.y + S(12)), user_bubble, S(16));
      dl->ChannelsMerge();
      ImGui::SetCursorScreenPos(ImVec2(p0.x, e.y + S(12)));
      ImGui::Dummy(ImVec2(w, 0));
      if (it.remote) {
        std::string q = IC_PHONE "  Sent from your phone";
        float qw = ui::text_w(q.c_str(), F.ui, ts * 0.75f);
        ImGui::SetCursorScreenPos(ImVec2(p0.x + w - qw - S(4), ImGui::GetCursorScreenPos().y));
        ui::text(q.c_str(), F.ui, ts * 0.75f, faint);
      }
      if (it.queued) {
        std::string q = "Queued";
        float qw = ui::text_w(q.c_str(), F.ui, ts * 0.75f);
        bool can_now = s->busy && s->alive;
        const char* lb[] = {IC_PENCIL " Edit", IC_UNDO " Undo", IC_FORWARD " Send now"};
        int nb = can_now ? 3 : 2;
        float bw = 0;
        for (int k = 0; k < nb; k++) bw += ui::text_w(lb[k], F.medium, ts * 0.78f) + S(18) + S(6);
        float ry = ImGui::GetCursorScreenPos().y;
        ImGui::SetCursorScreenPos(ImVec2(p0.x + w - qw - bw - S(4), ry + S(3)));
        ui::text(q.c_str(), F.ui, ts * 0.75f, faint);
        ImGui::SetCursorScreenPos(ImVec2(p0.x + w - bw + S(4), ry));
        ImGui::PushID("queued");
        ImGui::PushFont(F.medium, ts * 0.78f);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(S(9), S(3)));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(S(6), ImGui::GetStyle().ItemSpacing.y));
        std::string uuid = it.uuid;
        if (ui::button(lb[0])) app.take_back(s, uuid, true);
        if (ImGui::IsItemHovered()) ui::tooltip("Take it back and change it in the message box. Claude doesn't get it until you send it again.");
        ImGui::SameLine();
        if (ui::button(lb[1])) app.take_back(s, uuid, false);
        if (ImGui::IsItemHovered()) ui::tooltip("Take it back: Claude never gets it");
        if (can_now) {
          // interrupt; the CLI then runs the queued message
          ImGui::SameLine();
          if (ui::button(lb[2], ImVec2(0, 0), true)) {
            s->interrupt();
            s->status = "Sending your message now…";
          }
          if (ImGui::IsItemHovered()) ui::tooltip("Stop the current step and send this message right away");
        }
        ImGui::PopStyleVar(2);
        ImGui::PopFont();
        ImGui::PopID();
      }
      if (!it.images.empty() && util::trim(it.text).empty())
        hover_actions(app, it.text, ImVec2(p0.x + x, p0.y), ImVec2(p0.x + w, e.y + S(12)), "u", &it.images);
      {
        static float row_w[2] = {0, 0};
        float& rw_ = row_w[it.snap.empty() ? 0 : 1];
        if (rw_ <= 0) rw_ = S(it.snap.empty() ? 96 : 128);
        float rowy = e.y + S(14), rowh = ts * 0.8f + S(10);
        float bx = std::max(p0.x, p0.x + w - rw_);
        ImVec2 mp = ImGui::GetIO().MousePos;
        bool near = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
                    mp.y >= p0.y && mp.y <= rowy + rowh + S(2) && mp.x >= std::min(p0.x + x, bx) - S(8) && mp.x <= p0.x + w + S(4);
        if (near && !s->busy && !it.queued) {
          ImVec2 keep = ImGui::GetCursorScreenPos();
          ImGui::SetCursorScreenPos(ImVec2(bx, rowy));
          ImGui::PushID("ua");
          ImGui::BeginGroup();
          bool first = true;
          auto gap = [&] {
            if (!first) ImGui::SameLine(0, S(2));
            first = false;
          };
          if (!it.snap.empty()) {
            gap();
            if (ui::icon_button("undo", IC_UNDO, "Undo file changes back to before this message", false, ts * 0.8f))
              app.restore_snapshot(s, it.snap, false);
          }
          gap();
          if (ui::icon_button("edit", IC_PENCIL, "Edit and resend: this chat goes back to here", false, ts * 0.8f))
            app.edit_message(s, idx);
          gap();
          if (ui::icon_button("br", IC_BRANCH, "Branch a new session from here", false, ts * 0.8f))
            app.branch_from(s, idx, false);
          gap();
          if (ui::icon_button("pin", IC_PIN, "Remember this for the project (Claude always sees it, even after compacting or in new sessions)", false, ts * 0.8f))
            app.remember_fact(s, it.text);
          ImGui::EndGroup();
          rw_ = ImGui::GetItemRectSize().x;
          ImGui::PopID();
          ImGui::SetCursorScreenPos(keep);
        }
      }
      break;
    }
    case ItemKind::Text: {
      ImVec2 p0 = ImGui::GetCursorScreenPos();
      md::render(it.text, it.version, it.cache, w);
      ImVec2 e(p0.x + w, ImGui::GetCursorScreenPos().y);
      if (it.streaming) {
        float t = (float)ImGui::GetTime();
        dl->AddCircleFilled(ImVec2(p0.x + S(6), e.y + S(4)), S(3.5f), alpha(accent, 0.5f + 0.5f * sinf(t * 6)));
        ImGui::Dummy(ImVec2(0, S(8)));
      }
      break;
    }
    case ItemKind::Thinking: {
      bool& open = g_think_open[{s, idx}];
      ImVec2 p0 = ImGui::GetCursorScreenPos();
      std::string label = it.streaming ? "Thinking…" : "Thought";
      if (it.streaming && s->thinking_est > 0) label += "  ·  ~" + util::fmt_tokens(s->thinking_est) + " tokens";
      if (ImGui::InvisibleButton("th", ImVec2(w, ts * 1.45f)) && !it.text.empty()) open = !open;
      ImU32 c = ImGui::IsItemHovered() ? text : faint;
      dl->AddText(F.ui, ts * 0.85f, ImVec2(p0.x + S(4), p0.y + S(4)), it.streaming ? accent : c, IC_BRAIN);
      dl->AddText(F.medium, ts * 0.85f, ImVec2(p0.x + S(28), p0.y + S(4)), c, label.c_str());
      if (!it.text.empty())
        dl->AddText(F.ui, ts * 0.7f,
                    ImVec2(p0.x + S(36) + ui::text_w(label.c_str(), F.medium, ts * 0.85f), p0.y + S(6)), faint,
                    open ? IC_CHEV_DOWN : IC_CHEV_RIGHT);
      if (open && !it.text.empty()) {
        ImGui::Indent(S(28));
        ImVec2 q = ImGui::GetCursorScreenPos();
        md::render(it.text, it.version, it.cache, w - S(36), md::Opts{ts * 0.9f, dim, true});
        dl->AddLine(ImVec2(q.x - S(14), q.y), ImVec2(q.x - S(14), ImGui::GetCursorScreenPos().y), border, S(2));
        ImGui::Unindent(S(28));
      }
      break;
    }
    case ItemKind::Tool: {
      if (it.tool >= 0 && it.tool < (int)s->tools.size()) {
        ToolCall& t = s->tools[it.tool];
        if (t.name != "SendUserFile" || !draw_sent(app, s, t, w - S(8))) draw_tool(app, s, t, w);
      }
      break;
    }
    case ItemKind::Side: {
      ImVec2 p0 = ImGui::GetCursorScreenPos();
      ImGui::SetCursorScreenPos(ImVec2(p0.x + S(16), p0.y + S(12)));
      ImGui::BeginGroup();
      dl->ChannelsSplit(2);
      dl->ChannelsSetCurrent(1);
      ui::text((std::string(IC_LIGHTBULB "  ") + util::ellipsize(it.label, 90)).c_str(), F.semi, ts * 0.85f, theme::link);
      ImGui::Dummy(ImVec2(0, S(2)));
      if (it.streaming) {
        ui::spinner(S(7), theme::link);
      } else {
        md::render(it.text, it.version, it.cache, w - S(32), md::Opts{ts * 0.95f, 0, true});
      }
      ImGui::EndGroup();
      ImVec2 e = ImGui::GetItemRectMax();
      dl->ChannelsSetCurrent(0);
      dl->AddRectFilled(p0, ImVec2(p0.x + w, e.y + S(12)), alpha(theme::link, 0.06f), S(12));
      dl->AddRect(p0, ImVec2(p0.x + w, e.y + S(12)), alpha(theme::link, 0.3f), S(12));
      dl->ChannelsMerge();
      ImGui::SetCursorScreenPos(ImVec2(p0.x, e.y + S(12)));
      ImGui::Dummy(ImVec2(w, 0));
      break;
    }
    case ItemKind::Local: {
      ImVec2 p0 = ImGui::GetCursorScreenPos();
      std::string clean = strip_ansi(it.text);
      ImGui::SetCursorScreenPos(ImVec2(p0.x + S(14), p0.y + S(10)));
      ImGui::BeginGroup();
      dl->ChannelsSplit(2);
      dl->ChannelsSetCurrent(1);
      md::render(clean, it.version, it.cache, w - S(28), md::Opts{ts * 0.9f, mix(text, dim, 0.2f), true});
      ImGui::EndGroup();
      ImVec2 e = ImGui::GetItemRectMax();
      dl->ChannelsSetCurrent(0);
      dl->AddRectFilled(p0, ImVec2(p0.x + w, e.y + S(10)), alpha(text, 0.03f), S(10));
      dl->AddRectFilled(p0, ImVec2(p0.x + S(3), e.y + S(10)), alpha(dim, 0.5f), S(2));
      dl->ChannelsMerge();
      ImGui::SetCursorScreenPos(ImVec2(p0.x, e.y + S(10)));
      ImGui::Dummy(ImVec2(w, 0));
      break;
    }
    case ItemKind::Error: {
      if (is_limit_error(it.text)) {
        ImVec2 p0 = ImGui::GetCursorScreenPos();
        std::string line = IC_CLOCK "  " + util::first_line(strip_ansi(it.text), 120);
        float fs = ts * 0.78f, tw = ui::text_w(line.c_str(), F.ui, fs);
        ImGui::SetCursorScreenPos(ImVec2(p0.x + (w - tw) * 0.5f, p0.y + S(4)));
        ui::text(line.c_str(), F.ui, fs, faint);
        ImGui::Dummy(ImVec2(w, S(4)));
        break;
      }
      ImVec2 p0 = ImGui::GetCursorScreenPos();
      ImGui::SetCursorScreenPos(ImVec2(p0.x + S(14), p0.y + S(10)));
      ImGui::BeginGroup();
      dl->ChannelsSplit(2);
      dl->ChannelsSetCurrent(1);
      ImGui::PushTextWrapPos(p0.x + w - S(14) - ImGui::GetWindowPos().x);
      ui::text(IC_EXCL_CIRCLE "  Something went wrong", F.semi, ts * 0.9f, bad);
      ui::text(strip_ansi(it.text).c_str(), F.ui, ts * 0.85f, mix(text, bad, 0.25f));
      ImGui::PopTextWrapPos();
      ImGui::EndGroup();
      ImVec2 e = ImGui::GetItemRectMax();
      dl->ChannelsSetCurrent(0);
      dl->AddRectFilled(p0, ImVec2(p0.x + w, e.y + S(10)), alpha(bad, 0.08f), S(10));
      dl->ChannelsMerge();
      ImGui::SetCursorScreenPos(ImVec2(p0.x, e.y + S(10)));
      ImGui::Dummy(ImVec2(w, 0));
      break;
    }
    case ItemKind::Compact:
    case ItemKind::Note: {
      ImVec2 p0 = ImGui::GetCursorScreenPos();
      std::string t = it.kind == ItemKind::Compact ? std::string(IC_INBOX "  ") + it.text : it.text;
      float fs = ts * 0.8f;
      std::string line = util::first_line(t, 160);
      float tw = ui::text_w(line.c_str(), F.ui, fs);
      float cx = p0.x + (w - tw) * 0.5f;
      float cy = p0.y + fs * 0.6f;
      if (tw < w - S(80)) {
        dl->AddLine(ImVec2(p0.x + S(20), cy + fs * 0.5f), ImVec2(cx - S(12), cy + fs * 0.5f), alpha(border, 0.8f));
        dl->AddLine(ImVec2(cx + tw + S(12), cy + fs * 0.5f), ImVec2(p0.x + w - S(20), cy + fs * 0.5f),
                    alpha(border, 0.8f));
      }
      dl->AddText(F.ui, fs, ImVec2(std::max(p0.x, cx), cy), faint, line.c_str());
      ImGui::Dummy(ImVec2(w, fs * 2.2f));
      break;
    }
  }
  ImGui::PopID();
}

static void draw_find_bar(Session* s, FindState& fd, ChatState& st, int item, float item_y, float w, float list_h) {
  float ts = text_size();
  // current match: the n-th highlight drawn for its item this frame
  if (item >= 0) {
    int occ = fd.m[fd.cur].second, n = 0;
    const md::FindHit* h = nullptr;
    for (auto& fh : md::find_hits())
      if (fh.item == item && n++ == occ) { h = &fh; break; }
    if (h) {
      auto* dl = ImGui::GetWindowDrawList();
      bool many = scheme().icons <= IconsSoft;
      dl->AddRectFilled(h->a, h->b, many ? IM_COL32(0xff, 0x8c, 0x1a, 0xd0) : alpha(accent, 0.6f), S(2));
      dl->AddRect(h->a, h->b, many ? IM_COL32(0xf0, 0x8a, 0x2c, 0xff) : text, S(2), 0, S(1.5f));
    }
    if (fd.jump) {
      st.stick = false;
      float top = ImGui::GetWindowPos().y, sy = ImGui::GetScrollY();
      float target = h ? h->a.y - top + sy : item_y;
      if (!h || h->a.y < top + list_h * 0.15f || h->b.y > top + list_h * 0.85f)
        ImGui::SetScrollY(std::max(0.0f, target - list_h * 0.35f));
      fd.jump = !h;
    }
  }
  ImVec2 wp = ImGui::GetWindowPos();
  float bw = std::min(S(380), w - S(32)), bh = ts * 1.5f + S(14);
  ImGui::SetCursorScreenPos(ImVec2(wp.x + w - bw - S(22), wp.y + S(8)));
  ImGui::PushStyleColor(ImGuiCol_ChildBg, panel2);
  ImGui::PushStyleColor(ImGuiCol_Border, border);
  ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, S(8));
  ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, S(1));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(8), S(7)));
  ImGui::BeginChild("##findbar", ImVec2(bw, bh), ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding,
                    ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  ImGuiIO& io = ImGui::GetIO();
  auto step = [&](int d) {
    if (fd.m.empty()) return;
    fd.cur = (fd.cur + d + (int)fd.m.size()) % (int)fd.m.size();
    fd.jump = true;
  };
  char cnt[48];
  if (!fd.q[0]) cnt[0] = 0;
  else if (fd.m.empty()) snprintf(cnt, sizeof cnt, "No results");
  else snprintf(cnt, sizeof cnt, "%d of %d", fd.cur + 1, (int)fd.m.size());
  float cw = ui::text_w(cnt, F.ui, ts * 0.8f), btns = S(26) * 3 + S(6);
  if (fd.focus || fd.refocus) ImGui::SetKeyboardFocusHere();
  ImGui::SetNextItemWidth(bw - S(16) - cw - btns - S(12));
  ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(0, 0, 0, 0));
  bool entered = ImGui::InputTextWithHint("##findq", "Find in chat", fd.q, sizeof fd.q, ImGuiInputTextFlags_EnterReturnsTrue);
  ImGui::PopStyleColor();
  bool active = ImGui::IsItemActive();
  if (fd.refocus && active)  // Enter re-activates the field: keep the text, don't select it all
    if (auto* ist = ImGui::GetInputTextState(ImGui::GetItemID())) ist->ClearSelection();
  if (active) fd.focus = false, fd.refocus = false;
  if (entered) step(io.KeyShift ? -1 : 1), fd.refocus = true;
  ImGui::SameLine(0, S(6));
  ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (ts * 1.5f - ts * 0.8f) * 0.5f - S(1));
  ui::text(cnt, F.ui, ts * 0.8f, fd.q[0] && fd.m.empty() ? warn : dim);
  ImGui::SameLine(0, S(6));
  ImGui::SetCursorPosY(S(7));
  if (ui::icon_button("fprev", IC_CHEV_UP, "Previous  (Shift+Enter)", false, ts * 0.8f)) step(-1);
  ImGui::SameLine(0, S(2));
  if (ui::icon_button("fnext", IC_CHEV_DOWN, "Next  (Enter)", false, ts * 0.8f)) step(1);
  ImGui::SameLine(0, S(2));
  bool close = ui::icon_button("fclose", IC_TIMES, "Close  (Esc)", false, ts * 0.8f);
  if (close || (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && (active || ImGui::IsWindowFocused()))) fd.open = false;
  ImGui::EndChild();
  ImGui::PopStyleVar(3);
  ImGui::PopStyleColor(2);
}

void App::draw_chat(Session* s, float w, float h) {
  ImGui::BeginChild("##chat", ImVec2(w, h), ImGuiChildFlags_None,
                    ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  float ts = text_size();
  static int cf_frame = -1, cf_calls = 0, cf_prev = 1;
  if (cf_frame != ImGui::GetFrameCount()) cf_prev = cf_frame == ImGui::GetFrameCount() - 1 ? cf_calls : 1, cf_calls = 0, cf_frame = ImGui::GetFrameCount();
  cf_calls++;
  FindState& fd = g_finds[s];
  {
    ImGuiIO& io = ImGui::GetIO();
    bool mine = cf_prev <= 1 || ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows);
    if (mine && io.KeyCtrl && !io.KeyShift && !io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_F, false))
      fd.open = true, fd.focus = true;
  }
  draw_toolbar(*this, s, w);
  float tb_h = ImGui::GetCursorPosY();

  float col_w = std::min(w - S(56), S(880));
  float x_pad = (w - col_w) * 0.5f;
  Composer& comp = composers[s];
  float input_h = std::clamp(std::max(1, count_lines(comp.text) + (comp.text.ends_with("\n") ? 1 : 0)) * ts * 1.38f + S(64),
                             S(96), std::max(S(96), std::min(S(600), h * 0.45f))) +
                  attachments_height(comp) + (comp.editing ? edit_note_h() : 0);
  float status_h = ts * 1.9f;
  float bottom_h = input_h + status_h + S(28);
  float perms_h = 0;
  if (!s->perms.empty()) perms_h = std::min(h * 0.6f, S(80) + S(280));

  float list_h = ImGui::GetContentRegionAvail().y - bottom_h - perms_h;
  auto& st = g_chat[s];
  ImGui::BeginChild("##msgs", ImVec2(w, list_h), ImGuiChildFlags_None);
  ui::vscroll_only();
  md::sel_begin();
  float scroll_y = ImGui::GetScrollY(), scroll_max = ImGui::GetScrollMaxY();
  // Only going up lets go of the end; output that arrives meanwhile doesn't.
  if (ImGui::GetIO().MouseWheel > 0 && scroll_max > 0 && ImGui::IsWindowHovered()) st.stick = st.held_stick = false;
  const bool at_end = std::min(scroll_max, st.last_max) - scroll_y < S(30);
  st.last_max = scroll_max;
  const bool on_bar = ImGui::GetActiveID() != 0 && ImGui::GetActiveID() == ImGui::GetWindowScrollbarID(ImGui::GetCurrentWindow(), ImGuiAxis_Y);
  if (md::sel_dragging()) {  // following new text would undo the scrolling a drag past the edge does
    if (!st.held) st.held = true, st.held_stick = st.stick;
    st.stick = false;
  } else {
    if (std::exchange(st.held, false) && st.held_stick && !md::sel_any()) st.stick = true;
    if (on_bar) st.stick = false;
    else if (at_end && !ui::wheel_up()) st.stick = true;
  }
  ImGui::Dummy(ImVec2(0, S(18)));
  ImGui::Indent(x_pad);

  if (s->items.empty()) {
    ImGui::Dummy(ImVec2(0, list_h * 0.25f));
    const char* t = s->alive && !s->ready ? "Starting Claude Code…" : "Ready when you are.";
    float tw = ui::text_w(t, F.semi, ts * 1.3f);
    ImGui::SetCursorPosX(x_pad + (col_w - tw) * 0.5f);
    ui::text(t, F.semi, ts * 1.3f, dim);
    std::string sub = util::tilde(s->cwd) + (multi() ? "  ·  " + acc.list[std::clamp(s->account, 0, (int)acc.list.size() - 1)].name : "");
    float sw = ui::text_w(sub.c_str(), F.ui, ts * 0.85f);
    ImGui::SetCursorPosX(x_pad + (col_w - sw) * 0.5f);
    ui::text(sub.c_str(), F.ui, ts * 0.85f, faint);
  }

  ImVec2 clip_min = ImGui::GetWindowDrawList()->GetClipRectMin(), clip_max = ImGui::GetWindowDrawList()->GetClipRectMax();
  if (fd.open) {
    int ver = s->items.empty() ? 0 : s->items.back().version;
    if (fd.mq != fd.q || fd.mn != s->items.size() || fd.mver != ver) {
      bool new_q = fd.mq != fd.q;
      fd.mq = fd.q, fd.mn = s->items.size(), fd.mver = ver;
      fd.m.clear();
      for (int i = 0; i < (int)s->items.size(); i++) {
        if (!findable(s->items[i])) continue;
        int k = 0;
        for (size_t at = md::find_in(s->items[i].text, fd.mq, 0); at != std::string::npos;
             at = md::find_in(s->items[i].text, fd.mq, at + fd.mq.size()))
          fd.m.push_back({i, k++});
      }
      if (new_q) {
        fd.cur = 0;
        float top = ImGui::GetScrollY();
        for (int j = 0; j < (int)fd.m.size(); j++) {
          auto yp = st.ypos.find(fd.m[j].first);
          if (yp != st.ypos.end() && yp->second >= top) { fd.cur = j; break; }
        }
        fd.jump = !fd.m.empty();
      }
      if (fd.want_ts > 0 && !fd.m.empty()) {
        double best = 1e18;
        for (int j = 0; j < (int)fd.m.size(); j++)
          if (double d = std::abs(s->items[fd.m[j].first].ts - fd.want_ts); d < best) best = d, fd.cur = j;
        fd.jump = true, fd.want_ts = 0;
      }
      if (fd.cur >= (int)fd.m.size()) fd.cur = 0;
    }
  }
  md::find_set(fd.open ? std::string(fd.q) : std::string());
  int find_item = fd.open && !fd.m.empty() ? fd.m[fd.cur].first : -1;
  float find_y = -1;
  ItemKind prev = ItemKind::Note;
  if (s->hist_) {
    ImGui::Dummy(ImVec2(0, S(40)));
    ImGui::SetCursorPosX(x_pad + col_w * 0.5f - S(60));
    ui::spinner(S(8), accent);
    ImGui::SameLine(0, S(10));
    ui::text("Loading chat", F.medium, text_size() * 0.9f, dim);
  }
  float shift = 0;
  const double measure_until = util::now() + 0.003;
  for (int i = 0; i < (int)s->items.size() && !s->hist_; i++) {
    Item& it = s->items[i];
    if (!it.parent.empty()) continue;
    if (it.kind == ItemKind::Note && it.text.empty()) continue;
    auto step = [](ItemKind k) { return k == ItemKind::Tool || k == ItemKind::Thinking; };
    float gap = step(it.shown()) && step(prev) ? 0 : it.kind == ItemKind::User ? S(16) : S(6);
    if (i > 0 && gap > 0) ImGui::Dummy(ImVec2(0, gap));
    prev = it.shown();
    // virtualize: skip far off-screen items whose height we know
    float y = ImGui::GetCursorScreenPos().y;
    st.ypos[i] = ImGui::GetCursorPosY();
    if (i == find_item) find_y = ImGui::GetCursorPosY();
    md::sel_item(i, y);
    auto hit = st.heights.find(i);
    const bool met = hit != st.heights.end(), known = met && hit->second.w == col_w && hit->second.ts == ts;
    bool force = (fd.jump && i == find_item) || md::sel_needs(y, met ? hit->second.h : -1);
    bool live = it.streaming || (it.kind == ItemKind::Tool && it.tool >= 0 && (!s->tools[it.tool].has_result || s->tools[it.tool].open));
    // never drawn: estimate, since laying out a long chat takes seconds
    float slot = met ? hit->second.h
                 : it.kind == ItemKind::Tool ? ts * 1.7f
                 : it.shown() == ItemKind::Thinking ? ts * 1.45f
                 : ts * 1.6f * (1 + (float)it.text.size() / std::max(20.0f, col_w / (ts * 0.5f))) + (it.kind == ItemKind::User ? S(30) : 0);
    const bool above = y + slot <= clip_min.y;
    // going up, the next few screens get their real height early, a few ms per frame
    bool far_off = y + slot < clip_min.y - S(400) || y > clip_max.y + S(400);
    bool ahead = above && !known && y + slot > clip_min.y - S(4000) && util::now() < measure_until;
    if (far_off && !ahead && !force && !live) {
      ImGui::Dummy(ImVec2(col_w, std::max(0.0f, slot - ImGui::GetStyle().ItemSpacing.y)));
      continue;
    }
    float y0 = ImGui::GetCursorPosY();
    md::find_item(findable(it) ? i : -1);
    if (above && !known) ImGui::PushClipRect(clip_min, clip_min, false);
    draw_item(*this, s, i, col_w);
    if (above && !known) ImGui::PopClipRect();
    md::find_item(-1);
    float got = ImGui::GetCursorPosY() - y0;
    st.heights[i] = {got, col_w, ts};
    if (above && got != slot) {  // keep what you're reading where it is
      shift += got - slot;
      ImGui::SetCursorPosY(y0 + slot);
    }
  }
  draw_limit_card(s, col_w);
  if (s->busy) {
    ImGui::Dummy(ImVec2(0, S(12)));
    ui::spinner(S(8), accent);
    ImGui::SameLine(0, S(10));
    std::string stt = s->status.empty() || s->status == "requesting" ? "Working" : s->status;
    stt += "  ·  " + util::fmt_duration(util::now() - s->busy_since);
    int running = 0;
    for (auto& t : s->tools)
      if (!t.has_result && (t.name == "Task" || t.name == "Agent")) running++;
    if (running) stt += "  ·  " + std::to_string(running) + " agent" + (running > 1 ? "s" : "") + " running";
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + S(1));
    ui::text(stt.c_str(), F.medium, ts * 0.85f, dim);
  }
  ImGui::Dummy(ImVec2(0, S(26)));
  ImGui::Unindent(x_pad);
  if (st.stick) ImGui::SetScrollY(1e9f);
  if (fd.open) draw_find_bar(s, fd, st, find_item, find_y, w, list_h);
  md::sel_end();
  if (shift != 0) {
    if (shift > 0) ImGui::Dummy(ImVec2(0, shift));
    ImGuiWindow* win = ImGui::GetCurrentWindow();
    win->Scroll.y = std::max(0.0f, win->Scroll.y + shift);
    if (win->ScrollTarget.y < 1e9f) win->ScrollTarget.y = std::max(0.0f, win->ScrollTarget.y + shift);
    st.last_max += shift;
    wake_output();
  }
  ImGui::EndChild();

  if (!st.stick && !at_end) {
    ImVec2 wp = ImGui::GetWindowPos();
    ImGui::SetCursorScreenPos(ImVec2(wp.x + w * 0.5f - S(18), wp.y + tb_h + list_h - S(48)));
    ImGui::PushStyleColor(ImGuiCol_Button, panel2);
    if (ui::icon_button("bottom", IC_CHEV_DOWN, "Jump to latest")) st.stick = true;
    ImGui::PopStyleColor();
    ImGui::SetCursorScreenPos(ImVec2(wp.x, wp.y + tb_h + list_h));
    ImGui::Dummy(ImVec2(0, 0));
  }

  if (!s->perms.empty()) {
    ImGui::SetCursorPosX(x_pad);
    ImGui::BeginChild("##perms", ImVec2(col_w + S(8), perms_h), ImGuiChildFlags_None);
    ui::vscroll_only();
    for (size_t i = 0; i < s->perms.size(); i++) {
      draw_permission(*this, s, i, col_w);
      ImGui::Dummy(ImVec2(0, S(6)));
      if (i >= s->perms.size()) break;
    }
    ImGui::EndChild();
  }

  ImGui::SetCursorPosX(x_pad);
  ImGui::Dummy(ImVec2(0, S(2)));
  ImGui::SetCursorPosX(x_pad);
  {
    ImVec2 p = ImGui::GetCursorScreenPos();
    auto* dl = ImGui::GetWindowDrawList();
    double pct = s->context.is_object() ? s->context.value("percentage", 0.0) : 0;
    double used = s->context.is_object() ? s->context.value("totalTokens", 0.0) : 0;
    double maxt = s->context.is_object() ? s->context.value("maxTokens", 0.0) : 0;
    std::string ctx = maxt > 0 ? util::fmt_tokens(used) + " of " + util::fmt_tokens(maxt) + " context" : s->alive ? "Measuring context" : "Context not known";
    float cy = p.y + status_h * 0.5f - S(1), fs = ts * 0.78f, bw = S(80);
    ImU32 cc = pct > 80 ? warn : pct > 60 ? ui::tint(6) : ui::tint(0);
    ui::dtext(dl, ImVec2(p.x + S(4), cy), IC_BRAIN, F.ui, fs, cc);
    float x = p.x + S(4) + fs + S(9);
    dl->AddRectFilled(ImVec2(x, cy - S(2.5f)), ImVec2(x + bw, cy + S(2.5f)), alpha(text, 0.1f), S(3));
    if (pct > 0) dl->AddRectFilled(ImVec2(x, cy - S(2.5f)), ImVec2(x + std::max(S(5), bw * (float)std::clamp(pct / 100, 0.0, 1.0)), cy + S(2.5f)), cc, S(3));
    x += bw + S(9);
    ui::dtext(dl, ImVec2(x, cy), ctx.c_str(), F.ui, fs, dim);
    x += ui::text_w(ctx.c_str(), F.ui, fs);
    ImGui::SetCursorScreenPos(ImVec2(p.x, cy - ts * 0.8f));
    if (ImGui::InvisibleButton("##ctxmeter", ImVec2(x - p.x, ts * 1.6f))) right_panel = true, right_tab = 0;
    std::string tk = util::fmt_tokens(s->tok.total() + s->live.total()) + " tokens this chat";
    if (ImGui::IsItemHovered()) {
      ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
      double out = s->tok.output + s->live.output;
      ui::tooltip(((maxt > 0 ? std::to_string((int)std::round(pct)) + "% of what Claude can hold at once is used.\n" : std::string()) + tk + (out > 0 ? ", " + util::fmt_tokens(out) + " of them written by Claude" : "") + "\n\nClick to see what fills it").c_str());
    }
    float right = p.x + col_w;
    if (!s->alive && !s->items.empty()) {
      const char* rl = IC_PLAY "  Reconnect";
      ImGui::PushFont(F.medium, ts * 0.8f);
      ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(S(10), S(4)));
      ImVec2 bs(ui::text_w(rl, F.medium, ts * 0.8f) + S(20), ts * 0.8f + S(8));
      ImGui::SetCursorScreenPos(ImVec2(right - bs.x, cy - bs.y * 0.5f));
      if (ImGui::Button(rl, bs)) start(s);
      ImGui::PopStyleVar();
      ImGui::PopFont();
      float rw = ui::text_w("Not running", F.ui, fs);
      ui::dtext(dl, ImVec2(right - bs.x - S(10) - rw, cy), "Not running", F.ui, fs, faint);
    } else if (!draw_activity(s, x + S(18), right, cy)) {
      float tkw = ui::text_w(tk.c_str(), F.ui, fs);
      if (right - tkw > x + S(18)) ui::dtext(dl, ImVec2(right - tkw - S(4), cy), tk.c_str(), F.ui, fs, faint);
    }
    ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + status_h));
    ImGui::Dummy(ImVec2(0, 0));
  }
  ImGui::SetCursorPosX(x_pad);
  draw_input(*this, s, col_w);
  ImGui::EndChild();
}
