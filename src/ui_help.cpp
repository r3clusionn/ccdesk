#include <algorithm>

#include "app.h"
#include "imgui_internal.h"
#include "imgui_stdlib.h"
#include "util.h"

using namespace theme;
std::vector<std::string> wrap_lines(std::string s, ImFont* f, float size, float w, int lines);

namespace {
struct Sec {
  const char *key, *icon, *title, *sub;
  int tint;
};
const Sec kSecs[] = {
    {"pages", IC_COLUMNS, "What's where", "Every page, in one sentence", 0},
    {"quick", IC_BOLT, "Quick actions (Ctrl+K)", "Do anything by typing a few letters", 6},
    {"which", IC_QUESTION, "Which button do I use?", "Fresh, Compact, Goal, Nonstop…", 2},
    {"keys", IC_KEYBOARD, "Keyboard shortcuts", "All of them, on one page", 5},
    {"commands", IC_TERMINAL, "Commands you can type", "/btw, /fresh, /undo and more", 3},
    {"tokens", IC_GAUGE, "Spend fewer tokens", "The token-saving workflow", 1},
    {"fix", IC_WRENCH, "Something isn't working", "Greyed-out buttons and other problems", 7},
};

struct PageInfo {
  View v;
  const char *icon, *name, *what;
};
const PageInfo kPages[] = {
    {View::Chat, IC_COMMENTS, "Chat", "Talk with Claude. The buttons above the messages act on the open chat."},
    {View::Today, IC_SUN, "Today", "What's running, what needs you, and how much of your limits is left."},
    {View::Board, IC_COLUMNS, "Task board", "Things to do for every project. Start one and Claude works on it."},
    {View::Projects, IC_FOLDER, "Projects", "Your folders with their chats, files and own settings."},
    {View::Models, IC_CUBE, "3D models", "Your CAD: turn it, pick parts, hide groups, cut it open."},
    {View::Search, IC_SEARCH, "Search", "Find anything you or Claude ever said, in any chat."},
    {View::Library, IC_BOOKMARK, "Prompt library", "Prompts you use often, prompts that start by themselves, and past notifications."},
    {View::Usage, IC_GAUGE, "Usage & limits", "What each account has left and where your usage went."},
    {View::Agents, IC_ROBOT, "Agents", "Helpers with their own job and model, which Claude can call."},
    {View::Commands, IC_TERMINAL, "Slash commands", "Your own / commands and the built-in ones."},
    {View::Plugins, IC_PUZZLE, "Plugins & MCP", "Extra tools and add-ons for Claude."},
    {View::Settings, IC_GEAR, "Settings", "Everything you can change, with a search box."},
};

struct KV {
  const char *k, *v;
};
struct KeyGroup {
  const char* name;
  std::vector<KV> rows;
};
const std::vector<KeyGroup>& key_groups() {
  static const std::vector<KeyGroup> g = {
      {"Anywhere",
       {{"Ctrl+K", "Quick actions: find and run anything"},
        {"Ctrl+N", "New chat"},
        {"Ctrl+Tab", "Next open chat"},
        {"Ctrl+Shift+F", "Search all chats"},
        {"Ctrl+B", "Show or hide the right side bar"},
        {"Ctrl+Shift+B", "Show or hide the left side bar"},
        {"Ctrl+`", "Terminal"},
        {"Ctrl+= / Ctrl+-", "Bigger or smaller"},
        {"F8", "Switch between this computer and the linked one (My PC)"},
        {"F1", "This page"}}},
      {"Writing a message",
       {{"Enter", "Send. While Claude works, it adds to what it's doing"},
        {"Shift+Enter", "New line"},
        {"Alt+Enter", "Send after the current task is done"},
        {"Ctrl+V", "Paste text or a picture"},
        {"/", "Pick a command"},
        {"@", "Name a file"}}},
      {"In a chat",
       {{"Ctrl+F", "Find in this chat"},
        {"Ctrl+P", "Status report, without stopping Claude"},
        {"Ctrl+Shift+Z", "Put undone file changes back"},
        {"Ctrl+Alt+1 to 5", "Move this chat to that account"},
        {"Ctrl+C", "Copy the selected text"}}},
  };
  return g;
}
const KV kCommands[] = {
    {"/btw question", "Ask something on the side. Claude keeps working and the chat doesn't grow."},
    {"/fresh", "Go on in a new, small chat. Claude writes a handoff first."},
    {"/compact", "Shorten this chat to a summary and stay in it."},
    {"/progress", "Status report without stopping Claude."},
    {"/handoff", "Keep a handoff document up to date for this chat, or stop doing that."},
    {"/undo", "Undo the last file changes. /redo puts them back."},
    {"/branch", "Copy this chat and go another way in the copy."},
    {"/retry", "Send your last message again."},
    {"/account 2", "Move this chat to another account."},
    {"/model, /effort", "Change the model or how hard it thinks."},
    {"/nonstop, /overnight", "Keep working by itself until everything is done, or until a time you set."},
    {"/swarm", "Split one task over several agents."},
    {"/research topic", "Let agents look something up and write a report."},
    {"/docs", "Update the project's notes."},
    {"/remote", "Use this chat from your phone."},
    {"/prompts", "Open the prompt library."},
    {"/search", "Search all chats."},
    {"/anything else", "Goes to Claude Code, exactly like in the terminal. The Slash commands page lists them all."},
};
struct Which {
  const char *want, *use, *what;
};
struct WhichGroup {
  const char* name;
  const char* icon;
  int tint;
  std::vector<Which> rows;
};
const std::vector<WhichGroup>& which_groups() {
  static const std::vector<WhichGroup> g = {
      {"The chat got big, or you want to stop", IC_COMPRESS, 1,
       {{"Go on, but cheaper", "Fresh", "A new chat that starts from a short handoff"},
        {"Stay in this chat", "Compact", "The history becomes a summary"},
        {"Stop now, lose nothing", "Wrap up now", "Updates the notes, writes a handoff, commits, stops"},
        {"Try another direction", "Branch", "A copy with the whole history. Fresh is cheaper for a big chat"}}},
      {"Claude should keep going by itself", IC_NONSTOP, 2,
       {{"Past a usage limit", "Auto-continue", "Waits for the reset, or moves to an account with room"},
        {"Until all of it is done", "Nonstop", "Never stops to ask, permissions included"},
        {"While I sleep", "Overnight", "Nonstop until the time you set"},
        {"Until something is true", "Goal", "Checks your condition after every turn"},
        {"Every so many minutes", "Loop", "Sends the same prompt again and again"},
        {"Next to what I'm doing", "New background job", "A separate chat in Nonstop"}}},
      {"Ask without disturbing the work", IC_QUESTION, 5,
       {{"Anything, on the side", "/btw", "Claude keeps working; the chat doesn't grow"},
        {"How far is it?", "Ctrl+P", "A ready-made side question"},
        {"A short, cheap answer", "Quick answer", "For your next message only"}}},
      {"More than one Claude", IC_ROBOT, 3,
       {{"Always, in this project", "Team", "Claude hands work to helpers by itself"},
        {"Split one big task", "Subagents", "Parts run at the same time"},
        {"Pick the best of several", "Try it several ways", "The same prompt 2 or 3 times"}}},
  };
  return g;
}
const KV kFixes[] = {
    {"A button is grey", "Point at it: it tells you why. Usually Claude is still working (wait, or press Stop), or the chat isn't running (send a message)."},
    {"Claude doesn't answer", "Look at the line under the message box. If it says stopped or disconnected, send a message or press Reconnect. The chat is saved."},
    {"It says I hit a limit", "Pick in the popup: wait for the reset, or go on with another account. Settings > Usage limits sets what happens by itself."},
    {"A message costs a lot", "After about an hour Claude's memory of the chat expires and it's read again in full. For a big chat, use Fresh."},
    {"Undo is grey", "Undo needs checkpoints (Settings > Git & undo). They don't work in your home folder, system folders, or very big folders."},
    {"A page closed by itself", "It hit an error. Your chats keep running. Open the page again; if it keeps happening, tell Claude what you clicked."},
    {"An MCP server fails", "Plugins & MCP shows why. The round arrow connects it again."},
    {"I can't find an old chat", "Search looks inside every chat, also closed ones. Projects lists all chats per folder."},
    {"Something looks too big or small", "Ctrl+= and Ctrl+- zoom. Settings > Look has a compact mode too."},
};
std::string g_sec = "pages", g_q;

float keycap(ImDrawList* dl, ImVec2 mid, const char* s) {
  float ts = text_size(), fs = ts * 0.8f, w = ui::text_w(s, F.semi, fs) + S(14), h = ts * 1.5f;
  w = std::max(w, h);
  ImVec2 a(mid.x, mid.y - h * 0.5f), b(mid.x + w, mid.y + h * 0.5f);
  dl->AddRectFilled(ImVec2(a.x, a.y + S(1.5f)), ImVec2(b.x, b.y + S(1.5f)), alpha(border, 1.0f), S(5));
  dl->AddRectFilled(a, b, raised, S(5));
  dl->AddRect(a, b, mix(border, text, 0.12f), S(5), 0, S(1));
  ui::dtext(dl, ImVec2(a.x + (w - ui::text_w(s, F.semi, fs)) * 0.5f, mid.y), s, F.semi, fs, text);
  return w;
}

void keys_row(const char* combo, const char* what, float w, float kw) {
  float ts = text_size(), h = ts * 2.2f;
  ImVec2 p = ImGui::GetCursorScreenPos();
  auto* dl = ImGui::GetWindowDrawList();
  float x = p.x + S(4), cy = p.y + h * 0.5f;
  std::string c = combo, part;
  auto flush = [&] {
    if (part.empty()) return;
    x += keycap(dl, ImVec2(x, cy), part.c_str()) + S(5);
    part.clear();
  };
  for (size_t i = 0; i < c.size(); i++) {
    if (c[i] == '+' && !part.empty() && i + 1 < c.size() && c[i + 1] != ' ') flush();
    else if (c.compare(i, 3, " / ") == 0) {
      flush();
      ui::dtext(dl, ImVec2(x, cy), "or", F.ui, ts * 0.8f, faint);
      x += ui::text_w("or", F.ui, ts * 0.8f) + S(6), i += 2;
    } else part += c[i];
  }
  flush();
  ui::dtext(dl, ImVec2(p.x + kw, cy), what, F.ui, ts * 0.9f, text, w - kw - S(6));
  ImGui::Dummy(ImVec2(w, h));
  dl->AddLine(ImVec2(p.x, p.y + h + S(1)), ImVec2(p.x + w, p.y + h + S(1)), alpha(border, 0.55f));
}

void para(const char* s, ImU32 col = 0, float k = 0.92f) {
  ImGui::PushTextWrapPos(0);
  ui::text(s, F.ui, text_size() * k, col ? col : mix(text, dim, 0.3f));
  ImGui::PopTextWrapPos();
}

bool hit(const std::string& a, const std::string& b) {
  if (g_q.empty()) return true;
  std::string l = util::lower(a + " " + b);
  for (auto& w : util::split(util::lower(util::trim(g_q)), ' '))
    if (!w.empty() && l.find(w) == std::string::npos) return false;
  return true;
}
}  // namespace

void App::open_help(const std::string& section) {
  view = View::Help;
  g_q.clear();
  if (!section.empty()) g_sec = section;
}

void App::draw_help(float W0, float H0) {
  float ts = text_size();
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(22), S(16)));
  ImGui::BeginChild("##help", ImVec2(W0, H0), ImGuiChildFlags_AlwaysUseWindowPadding);
  ui::vscroll_only();
  float W = ImGui::GetContentRegionAvail().x, H = ImGui::GetContentRegionAvail().y, lw = S(262);
  std::function<void()> act;

  ImGui::BeginChild("##hnav", ImVec2(lw, H));
  ui::vscroll_only();
  ui::search_box("hq", "Search the help", &g_q);
  ImGui::Dummy(ImVec2(0, S(2)));
  for (auto& s : kSecs)
    if (ui::row(s.key, s.title, {.icon = s.icon, .col = ui::tint(s.tint), .sel = g_q.empty() && g_sec == s.key})) g_sec = s.key, g_q.clear();
  ImGui::EndChild();
  ImGui::SameLine(0, S(26));

  ImGui::BeginChild(("##hbody" + (g_q.empty() ? g_sec : "q")).c_str(), ImVec2(0, H));
  ui::vscroll_only();
  float w = std::min(ImGui::GetContentRegionAvail().x - S(4), S(900));
  bool find = !util::trim(g_q).empty();
  int found = 0;
  auto on = [&](const char* key) { return find || g_sec == key; };
  auto title = [&](const char* key, const char* intro) {
    for (auto& s : kSecs) {
      if (strcmp(s.key, key)) continue;
      if (find) {
        ui::heading(s.title, ui::tint(s.tint), s.icon);
        return;
      }
      ui::tile(s.icon, ui::tint(s.tint), ts * 2.1f);
      ImGui::SameLine(0, S(12));
      ui::text(s.title, F.bold, ts * 1.4f);
      ui::info(intro);
      ImGui::Dummy(ImVec2(0, S(4)));
    }
  };
  auto any = [&](auto& list, auto f) {
    if (!find) return true;
    for (auto& x : list)
      if (f(x)) return found++, true;
    return false;
  };

  if (on("pages") && any(kPages, [](auto& p) { return hit(p.name, p.what); })) {
    title("pages", "The pages in the left side bar. Click one to go there.");
    int cols = std::max(1, (int)((w + S(10)) / S(290))), k = 0, ti = 0;
    float cw = (w - S(10) * (cols - 1)) / cols, ch = ts * 5.5f;
    for (auto& p : kPages) {
      ImU32 c = ui::tint(ti++);
      if (!hit(p.name, p.what) || (p.v == View::Board && !feat("ft_board"))) continue;
      if (k++ % cols) ImGui::SameLine(0, S(10));
      ImGui::PushID(p.name);
      ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + cw, a.y + ch);
      if (ImGui::InvisibleButton("p", ImVec2(cw, ch))) act = [this, v = p.v] { view = v; };
      bool hov = ImGui::IsItemHovered();
      auto* dl = ImGui::GetWindowDrawList();
      dl->AddRectFilled(a, b, hov ? raised : panel, S(10));
      dl->AddRect(a, b, hov ? alpha(c, 0.6f) : border, S(10), 0, S(1));
      float tz = ts * 1.8f;
      ui::tile_at(dl, ImVec2(a.x + S(12), a.y + S(11)), tz, p.icon, c);
      ui::dtext(dl, ImVec2(a.x + S(22) + tz, a.y + S(11) + tz * 0.5f), p.name, F.semi, ts * 0.98f, text);
      float y = a.y + S(17) + tz;
      for (auto& l : wrap_lines(p.what, F.ui, ts * 0.82f, cw - S(26), 2)) dl->AddText(F.ui, ts * 0.82f, ImVec2(a.x + S(13), y), dim, l.c_str()), y += ts * 1.08f;
      if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
      ImGui::PopID();
    }
  }

  static const KV tries[] = {{"usage", "Opens Usage & limits"},
                             {"fresh", "Goes on in a new, cheaper chat"},
                             {"terminal", "Shows the terminal"},
                             {"review", "Reviews the last change"},
                             {"website", "Any chat with “website” in its name"}};
  if (on("quick") && (!find || hit("Quick actions command palette Ctrl+K", "find run anything type"))) {
    found++;
    title("quick", nullptr);
    para("Instead of looking for a button, press Ctrl+K anywhere, type a few letters of what you want, and press Enter. It finds pages, buttons and your chats. "
         "Other programs call this a “command palette”, and so did CCDesk until now.");
    ImGui::Dummy(ImVec2(0, S(4)));
    if (ui::button(IC_BOLT "  Try it now", ImVec2(S(150), 0), true)) show_palette = true;
    ImGui::SameLine(0, S(12));
    ui::text("or press", F.ui, ts * 0.9f, dim);
    ImGui::SameLine(0, S(8));
    {
      ImVec2 p = ImGui::GetCursorScreenPos();
      float fh = ImGui::GetFrameHeight(), x = p.x;
      x += keycap(ImGui::GetWindowDrawList(), ImVec2(x, p.y + fh * 0.5f), "Ctrl") + S(5);
      x += keycap(ImGui::GetWindowDrawList(), ImVec2(x, p.y + fh * 0.5f), "K");
      ImGui::Dummy(ImVec2(x - p.x, fh));
    }
    ui::heading("For example, type");
    for (auto& t : tries) keys_row(t.k, t.v, w, S(130));
  }

  if (on("which")) {
    bool head = false;
    for (auto& g : which_groups()) {
      if (!any(g.rows, [&](auto& r) { return hit(std::string(r.want) + " " + r.use, r.what); })) continue;
      if (!head) title("which", "Find what you want on the left; the button for it is in the middle."), head = true;
      ui::heading(g.name, ui::tint(g.tint), g.icon);
      for (auto& r : g.rows) {
        if (!hit(std::string(r.want) + " " + r.use, r.what)) continue;
        ImVec2 p = ImGui::GetCursorScreenPos();
        float h = ts * 2.3f, cy = p.y + h * 0.5f, c1 = w * 0.29f, c2 = w * 0.51f;
        auto* dl = ImGui::GetWindowDrawList();
        ui::dtext(dl, ImVec2(p.x + S(4), cy), r.want, F.ui, ts * 0.9f, text, c1 - S(12));
        float bw = ui::text_w(r.use, F.semi, ts * 0.84f) + S(18);
        dl->AddRectFilled(ImVec2(p.x + c1, cy - ts * 0.8f), ImVec2(p.x + c1 + bw, cy + ts * 0.8f), alpha(ui::tint(g.tint), 0.17f), S(6));
        ui::dtext(dl, ImVec2(p.x + c1 + S(9), cy), r.use, F.semi, ts * 0.84f, ui::tint(g.tint));
        ui::dtext(dl, ImVec2(p.x + c2, cy), r.what, F.ui, ts * 0.86f, dim, w - c2 - S(4));
        ImGui::Dummy(ImVec2(w, h));
        if (ImGui::IsItemHovered() && ui::text_w(r.what, F.ui, ts * 0.86f) > w - c2 - S(4)) ui::tooltip(r.what);
        dl->AddLine(ImVec2(p.x, p.y + h + S(1)), ImVec2(p.x + w, p.y + h + S(1)), alpha(border, 0.55f));
      }
    }
  }

  if (on("keys")) {
    bool head = false;
    for (auto& g : key_groups()) {
      if (!any(g.rows, [](auto& r) { return hit(r.k, r.v); })) continue;
      if (!head) title("keys", nullptr), head = true;
      ui::heading(g.name);
      for (auto& r : g.rows)
        if (hit(r.k, r.v)) keys_row(r.k, r.v, w, S(190));
    }
  }

  if (on("commands") && any(kCommands, [](auto& r) { return hit(r.k, r.v); })) {
    title("commands", "Type these in the message box. Typing / shows a list to pick from.");
    for (auto& r : kCommands) {
      if (!hit(r.k, r.v)) continue;
      ImVec2 p = ImGui::GetCursorScreenPos();
      float h = ts * 2.2f, kw = S(210);
      auto* dl = ImGui::GetWindowDrawList();
      ui::dtext(dl, ImVec2(p.x + S(4), p.y + h * 0.5f), r.k, F.mono_bold, ts * 0.84f, ui::tint(3), kw - S(10));
      ui::dtext(dl, ImVec2(p.x + kw, p.y + h * 0.5f), r.v, F.ui, ts * 0.88f, text, w - kw - S(4));
      ImGui::Dummy(ImVec2(w, h));
      if (ImGui::IsItemHovered() && ui::text_w(r.v, F.ui, ts * 0.88f) > w - kw - S(4)) ui::tooltip(r.v);
      dl->AddLine(ImVec2(p.x, p.y + h + S(1)), ImVec2(p.x + w, p.y + h + S(1)), alpha(border, 0.55f));
    }
    if (!find) {
      ImGui::Dummy(ImVec2(0, S(6)));
      if (ui::button(IC_TERMINAL "  See all slash commands")) act = [this] { view = View::Commands; };
    }
  }

  struct Step {
    const char *icon, *head, *body;
    int tint;
  };
  static const Step steps[] = {
      {IC_COMMENTS, "One chat per task", "New subject, new chat (Ctrl+N). Claude reads the whole chat again at every step, so the size of the chat is what costs.", 0},
      {IC_FORWARD, "Chat got big? Fresh", "It writes a short handoff and goes on in a new chat. That starts at about 40k tokens instead of 150k or more.", 1},
      {IC_BRAIN, "Pick the model first", "Choose model and effort before your first message. Switching later means the whole chat is read again at full price.", 2},
      {IC_TARGET, "Say what “done” looks like", "Which files, what result. One clear message is cheaper than five rounds of guessing.", 3},
      {IC_PENCIL, "Add things while it works", "Just type and press Enter. It reaches Claude at its next step and costs only your words.", 5},
      {IC_QUESTION, "Quick question? /btw", "It stays out of the chat, so later steps don't get more expensive.", 4},
      {IC_STOP, "Wrong way? Stop, early", "Every wasted step reads the whole chat again.", 7},
      {IC_CLOCK, "Back after an hour?", "Claude's cheap memory of the chat has expired, and the next message reads all of it at full price. For a big chat, use Fresh.", 6},
  };
  if (on("tokens") && any(steps, [](auto& s) { return hit(s.head, s.body); })) {
    title("tokens", "The one rule: one chat per task. The rest helps, in this order.");
    if (!find) {
      if (ui::button(IC_GEAR "  Token saving settings")) act = [this] { open_settings("tokens"); };
      ImGui::Dummy(ImVec2(0, S(4)));
    }
    int cols = w > S(520) ? 2 : 1, k = 0;
    float cw = (w - S(10) * (cols - 1)) / cols, ch = ts * 6.5f;
    for (auto& s : steps) {
      if (!hit(s.head, s.body)) continue;
      if (k++ % cols) ImGui::SameLine(0, S(10));
      ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + cw, a.y + ch);
      ImGui::Dummy(ImVec2(cw, ch));
      auto* dl = ImGui::GetWindowDrawList();
      dl->AddRectFilled(a, b, panel, S(10));
      dl->AddRect(a, b, border, S(10), 0, S(1));
      float tz = ts * 1.8f;
      ui::tile_at(dl, ImVec2(a.x + S(12), a.y + S(11)), tz, s.icon, ui::tint(s.tint));
      ui::dtext(dl, ImVec2(a.x + S(22) + tz, a.y + S(11) + tz * 0.5f), s.head, F.semi, ts * 0.96f, text, cw - tz - S(34));
      float y = a.y + S(17) + tz;
      for (auto& l : wrap_lines(s.body, F.ui, ts * 0.82f, cw - S(26), 3)) dl->AddText(F.ui, ts * 0.82f, ImVec2(a.x + S(13), y), dim, l.c_str()), y += ts * 1.08f;
    }
    if (!find) {
      ui::heading("CCDesk helps with this by itself");
      para("It suggests Fresh when a chat gets big, warns before a switch that reads everything again, blocks waiting loops, and uses cheap models for its own small jobs.");
    }
  }

  if (on("fix") && any(kFixes, [](auto& r) { return hit(r.k, r.v); })) {
    title("fix", nullptr);
    for (auto& r : kFixes) {
      if (!hit(r.k, r.v)) continue;
      ImGui::PushID(r.k);
      ui::card_begin("f", ImVec2(w, 0), panel);
      ui::text(r.k, F.semi, ts * 0.96f);
      para(r.v, dim, 0.88f);
      ui::card_end();
      ImGui::PopID();
    }
  }

  if (find && !found) ui::empty(IC_QUESTION, "Nothing in the help about that", "Try one simple word, like “limit” or “undo”. You can also just ask Claude in a chat.");
  ImGui::Dummy(ImVec2(0, S(24)));
  ImGui::EndChild();
  ImGui::EndChild();
  ImGui::PopStyleVar();
  (void)W;
  if (act) act();
}
