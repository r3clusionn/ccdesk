#include <algorithm>
#include <map>
#include <regex>
#include <set>
#include "app.h"
#include "imgui_stdlib.h"
using namespace theme;

namespace {
struct Tip {
  std::string key;
  int level;
  std::string title, why;
  std::vector<std::pair<std::string, std::function<void()>>> acts;
};
std::map<std::string, std::set<std::string>> g_dismissed;
std::map<std::string, std::set<std::string>> g_toasted;
std::map<std::string, std::string> g_handoff;
std::set<std::string> g_writing;
bool is_image(const std::string& p) {
  std::string l = util::lower(p);
  for (auto e : {".png", ".jpg", ".jpeg", ".webp", ".gif"})
    if (util::ends_with(l, e)) return true;
  return false;
}
std::string k(double t) { return std::to_string((int)(t / 1000)) + "k"; }
std::string light_work(const std::string& text) {
  std::string t = " " + util::lower(text) + " ";
  auto has = [&](std::initializer_list<const char*> words) {
    for (auto w : words) {
      std::regex re(std::string("[^a-z]") + w + "[^a-z]");
      if (std::regex_search(t, re)) return true;
    }
    return false;
  };
  std::string head = util::trim(t).substr(0, 60);
  for (const char* w : {"resume", "continue", "carry on", "keep going", "pick up", "you're continuing"})
    if (head.starts_with(w)) return "";
  if (has({"plan", "design", "architect", "architecture", "approach", "strategy", "brainstorm", "how should",
           "tradeoffs?", "trade-offs?", "roadmap", "spec", "proposal"}))
    return "";
  if (has({"debug", "bug", "error", "errors", "crash", "crashes", "broken", "fails?", "failing", "traceback",
           "stack trace", "segfault", "exception", "not working", "doesn'?t work", "why does", "why is", "regression"}))
    return "";
  if (has({"review", "audit", "look over", "check my", "critique", "security"})) return "";
  if (text.size() < 400 && has({"readme", "docs", "documentation", "docstrings?", "comments?", "changelog", "rewrite this text",
           "write up", "summari[sz]e"}))
    return "docs";
  if (has({"implement", "add", "write", "create", "build", "refactor", "rename", "make", "change", "update",
           "fix", "port", "convert", "migrate", "test", "tests", "function", "class", "feature", "endpoint"}))
    return "";
  bool question = text.find('?') != std::string::npos && text.size() < 200;
  if (question || has({"what is", "what's", "how do i", "where is", "which", "explain"})) return "question";
  return "";
}
}  // namespace

std::string App::continue_prompt(const std::string& id, const std::string& path) {
  return "You're continuing work from a previous Claude Code session (" + id.substr(0, 8) +
         "). Its handoff document is at `" + path +
         "`. Read it first, check the current state of the files it mentions, then carry on from where it left off. "
         "Start with a two-line summary of where things stand and what you'll do next.";
}

void App::draw_coach(Session* s, float w) {
  if (!s || !feat("ft_coach")) return;
  float ts = text_size();
  auto& hidden = g_dismissed[s->id];
  std::vector<Tip> tips;
  double ctx = s->last_ctx, win = context_window(s), frac = ctx > 0 && win > 0 ? ctx / win : 0;
  double fk = store.cfg.value("fresh_k", 150) * 1000.0;
  bool warm = cache_warm(s);
  double left = warm ? 3600 - (util::now() - s->last_api) : 0;
  Composer& c = composers[s];
  std::string draft = util::trim(c.text);
  bool opus = util::lower(s->model).find("opus") != std::string::npos || (s->model.empty() && util::lower(store.cfg.value("model", std::string())).find("opus") != std::string::npos);

  struct Counts {
    size_t nt = (size_t)-1, ni = (size_t)-1;
    int images = 0, sleeps = 0, users = 0;
    size_t big = 0;
    std::string big_tool, last_user;
  };
  static std::map<std::string, Counts> cache;
  Counts& C = cache[s->id];
  if (C.nt != s->tools.size() || C.ni != s->items.size()) {
    C = Counts{s->tools.size(), s->items.size()};
    static const std::regex sleep_re("(^|[;&|\\s])sleep\\s+([0-9]+)");
    for (size_t i = 0; i < s->tools.size(); i++) {
      auto& t = s->tools[i];
      if (!t.images.empty()) C.images += (int)t.images.size();
      else if (t.name == "Read" && is_image(t.input.value("file_path", std::string()))) C.images++;
      if (t.name == "Bash") {
        std::string cmd = t.input.value("command", std::string());
        std::smatch m;
        if (cmd.find("sleep") != std::string::npos && std::regex_search(cmd, m, sleep_re) && std::stoi(m[2]) >= 30 &&
            !t.input.value("run_in_background", false))
          C.sleeps++;
      }
      if (i + 20 >= s->tools.size() && t.result.size() > C.big) C.big = t.result.size(), C.big_tool = t.name;
    }
    for (auto& it : s->items)
      if (it.kind == ItemKind::User) C.users++, C.last_user = it.text;
  }
  int images = C.images, sleeps = C.sleeps, users = C.users;
  size_t big = C.big;
  std::string big_tool = C.big_tool, last_user = C.last_user;

  auto fresh = [this, s] { ask_fresh(s); };
  auto handoff_only = [this, s] {
    if (g_writing.count(s->id)) return;
    g_writing.insert(s->id);
    HandoffSrc src{s->id, s->cwd, s->title, s->account, s->model, s->effort, false, "", s};
    std::string id = s->id;
    write_handoff(src, [this, id](const std::string& path) {
      g_writing.erase(id);
      g_handoff[id] = path;
      toast("Handoff written. The coach shows what to say in the new session.", ok);
    }, [id] { g_writing.erase(id); });
  };

  if (ctx >= fk || frac >= store.cfg.value("fresh_pct", 70) / 100.0)
    tips.push_back({"fresh", 2, "Start a fresh session",
                    "This chat is " + k(ctx) + " and every step re-reads all of it. A fresh session carries a short handoff "
                    "(a few k) instead. Same task, same files, much cheaper from here.",
                    {{"Continue fresh", fresh}, {"Handoff only", handoff_only}}});
  if (std::string f = forecast_text(s->account); !f.empty())
    tips.push_back({"limit", 2, "Limit ahead",
                    "Usage " + f + ". Finish this task without side quests, keep messages batched, and run the next "
                    "tasks on Sonnet (pick it before the first message).",
                    {}});
  if (!warm && ctx > 40000 && !s->busy)
    tips.push_back({"cold", 2, "Cache expired",
                    "It's been over an hour, so your next message re-reads " + k(ctx) + " at full price. Same task: "
                    "Fresh is cheaper. Different task: start a new session.",
                    {{"Continue fresh", fresh},
                     {"New session", [this, s] { new_session(s->cwd); }}}});
  if (!draft.empty() && ctx > 30000 && !s->busy) {
    static const std::regex topic("\\b(new task|unrelated|different (thing|project|topic)|another (thing|task|project)|switch(ing)? to|now let'?s|next,? (can you|let'?s)|separate(ly)?|also,? can you)\\b",
                                  std::regex::icase);
    static std::string last_draft;
    static bool last_hit = false;
    if (draft != last_draft) last_draft = draft, last_hit = std::regex_search(draft, topic);
    if (last_hit)
      tips.push_back({"topic", 1, "Looks like a new task",
                      "Sending it here makes every step of it re-read this " + k(ctx) + " chat. A new session starts "
                      "near 20k.",
                      {{"Send in new session", [this, s, &c, draft] {
                          new_session(s->cwd, draft, s->account, s->model, s->effort);
                          c.text.clear();
                        }}}});
  }
  if (s->busy && !draft.empty())
    tips.push_back({"steer", 0, "Enter adds it for free",
                    "Enter: Claude reads it at its next step; costs only these words. Alt+Enter waits until it's done, "
                    "which adds a whole extra round. Wrong direction? Press Stop now, before more steps.",
                    {}});
  if (warm && left < 600 && ctx > 60000 && !s->busy)
    tips.push_back({"expiring", 1, "Cache expires in " + util::fmt_duration(left),
                    "Send your next message before then. If you're stepping away, press Fresh when you come back "
                    "instead of continuing here.",
                    {}});
  if (opus && ctx > 0 && ctx < 25000 && !last_user.empty()) {
    static std::map<std::string, std::pair<std::string, std::string>> cc;
    auto& e = cc[s->id];
    if (e.first != last_user) e = {last_user, light_work(last_user)};
    std::string cat = e.second;
    if (cat == "question" || cat == "docs")
      tips.push_back({"sonnet", 1, "Sonnet is enough",
                      "This looks like a " + std::string(cat == "question" ? "quick question" : "writing job") +
                      ". The chat is still small, so switching now is cheap; Sonnet uses far less of the limit.",
                      {{"Switch to Sonnet", [this, s] { request_switch(s, "sonnet", s->effort); }}}});
  }
  if (images >= 6)
    tips.push_back({"images", 1, std::to_string(images) + " images in this chat",
                    "Each stays in context and is re-read every step. Crop screenshots to what matters, ask for "
                    "measurements instead of renders, and start Fresh to drop the old ones.",
                    {{"Continue fresh", fresh}}});
  if (big > 30000)
    tips.push_back({"output", 1, "A tool dumped " + k(big / 3.5) + " tokens",
                    big_tool + " output went straight into the chat and is re-read every step. Ask for errors only "
                    "(grep, tail), or install context-mode (Settings > Token saving).",
                    {{"Ask for short output", [s] {
                        s->send("From now on keep command output short: pipe through tail/grep and show only errors or the lines that matter.", "next");
                      }}}});
  if (sleeps >= 2 && !(token_saver_on() && store.cfg.value("ft_nosleep", true)))
    tips.push_back({"sleep", 1, "Claude waited with sleep " + std::to_string(sleeps) + " times",
                    "Each wait is a full step re-reading the chat. Blocking it makes Claude run long jobs in the "
                    "background and wait for the done notice.",
                    {{"Block it", [this] { store.cfg["token_saver"] = true, store.cfg["ft_nosleep"] = true, save_config(); }}}});
  if (users >= 30 && ctx > 80000 && ctx < fk)
    tips.push_back({"long", 0, "Long chat (" + std::to_string(users) + " messages)",
                    "If the topic changed since the start, a fresh session is cheaper.",
                    {{"Continue fresh", fresh}}});
  if (!token_saver_on() || store.cfg.value("compact_k", 0) <= 0 || store.cfg.value("subagent_model", std::string()).empty())
    tips.push_back({"settings", 0, "Recommended settings off",
                    "Fresh at 150k, auto-compact at 200k, Haiku subagents, Opus advisor, no sleep-polling, each image once. Applies "
                    "to new sessions.",
                    {{"Turn them on", [this] {
                        store.cfg["token_saver"] = true, store.cfg["fresh_k"] = 150, store.cfg["compact_k"] = 200;
                        store.cfg["subagent_model"] = "haiku", store.cfg["opus_advisor"] = true, store.cfg["ft_nosleep"] = true, store.cfg["ft_imgonce"] = true;
                        store.cfg["no_api_key"] = true;
                        save_config();
                        toast("Recommended token settings on.", ok);
                      }}}});

  tips.erase(std::remove_if(tips.begin(), tips.end(), [&](const Tip& t) { return hidden.count(t.key); }), tips.end());
  std::stable_sort(tips.begin(), tips.end(), [](const Tip& a, const Tip& b) { return a.level > b.level; });
  for (auto& t : tips)
    if (t.level == 2 && g_toasted[s->id].insert(t.key).second) toast(t.title, warn);

  ImGui::PushID("coach");
  static bool open = true;
  int urgent = 0;
  for (auto& t : tips) urgent += t.level == 2;
  (void)open;
  ui::box_begin("tips", w);
  w = ImGui::GetContentRegionAvail().x;
  open = ui::fold("coach", "Usage tips", tips.empty() ? -1 : (int)tips.size(), true, urgent ? warn : 0, w);
  if (open) {
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(S(9), S(3)));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(S(6), S(3)));
    if (tips.empty()) {
      ui::text((IC_CHECK "  All good" + std::string(ctx > 0 ? "  ·  " + k(ctx) : "")).c_str(), F.ui, ts * 0.82f, ok);
      if (ctx > 0) ui::info(warm ? ("Cache warm for " + util::fmt_duration(left) + ".").c_str() : "Cache expired.");
    }
    static bool more = false;
    int shown = 0;
    for (auto& t : tips) {
      if (shown >= 3 && !more) break;
      shown++;
      ImGui::PushID(t.key.c_str());
      ImU32 col = t.level == 2 ? warn : t.level == 1 ? accent : dim;
      ImGui::Dummy(ImVec2(0, S(2)));
      ui::dot(col, S(3.5f));
      ImGui::SameLine(0, S(8));
      ui::text(t.title.c_str(), F.medium, ts * 0.85f, t.level == 2 ? text : dim);
      ui::info(t.why.c_str());
      ImGui::SameLine(w - S(14));
      if (ui::icon_button("hide", IC_TIMES, "Hide for this chat", false, ts * 0.75f)) hidden.insert(t.key);
      if (!t.acts.empty()) {
        float x0 = ImGui::GetCursorPosX() + S(15), right = x0 + w - S(20);
        ImGui::SetCursorPosX(x0);
        for (size_t i = 0; i < t.acts.size(); i++) {
          const char* lb = t.acts[i].first.c_str();
          if (i) {
            ImGui::SameLine(0, S(6));
            if (ImGui::GetCursorPosX() + ImGui::CalcTextSize(lb).x + S(28) > right) ImGui::NewLine(), ImGui::SetCursorPosX(x0);
          }
          ImGui::PushFont(F.ui, ts * 0.8f);
          bool hit = ui::button(lb, ImVec2(0, 0), t.level == 2 && i == 0);
          ImGui::PopFont();
          if (hit) t.acts[i].second();
        }
      }
      ImGui::Dummy(ImVec2(0, S(2)));
      ImGui::PopID();
    }
    if ((int)tips.size() > 3 && ui::ghost_button(more ? "Fewer" : ("+" + std::to_string(tips.size() - 3) + " more").c_str())) more = !more;

    ImGui::PopStyleVar(2);
  }
  ui::box_end();
  ImGui::PopID();
}

void App::draw_handoff_button(Session* s, float w) {
  if (g_writing.count(s->id)) {
    ui::button("Writing handoff…", ImVec2(w, 0), false, false);
    return;
  }
  if (auto it = g_handoff.find(s->id); it != g_handoff.end() && util::exists(it->second)) {
    std::string path = it->second, say = continue_prompt(s->id, path);
    if (ui::button(IC_FORWARD "  Start from handoff", ImVec2(w, 0), true)) {
      next_name = name_after(s->id, s->cwd, s->title);
      std::string from = s->id;
      board_follow(from, new_session(s->cwd, say, s->account, s->model, s->effort));
      g_handoff.erase(from);
    }
    if (ImGui::IsItemHovered()) ui::tooltip(("Handoff ready: " + util::tilde(path) + "\n\nThe new session is told:\n\n" + say).c_str());
    return;
  }
  if (ui::button(IC_FILE "  Write handoff", ImVec2(w, 0))) {
    g_writing.insert(s->id);
    HandoffSrc src{s->id, s->cwd, s->title, s->account, s->model, s->effort, false, "", s};
    std::string id = s->id;
    write_handoff(src, [this, id](const std::string& path) {
      g_writing.erase(id);
      g_handoff[id] = path;
      toast("Handoff written. Press Start from handoff in the Overview.", ok);
    }, [id] { g_writing.erase(id); });
  }
  if (ImGui::IsItemHovered()) ui::tooltip("Write a handoff document so a fresh, cheaper session can pick up exactly here");
}
