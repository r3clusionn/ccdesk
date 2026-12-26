#include <GLFW/glfw3.h>

#include <algorithm>
#include <cstring>
#include <regex>

#include "app.h"
#include "imgui_stdlib.h"
#include "qrcodegen.hpp"

using namespace theme;

static const char* kHandoffPrompt =
    "Write a complete handoff document so a brand-new session with no memory of this conversation can continue the "
    "work. Output only the document, in Markdown, with these sections: Goal; Current state; Done so far; In "
    "progress; Next steps (concrete, ordered); Key files and commands; Decisions and gotchas; How to verify. Be "
    "specific: file paths, commands, exact errors, values. Do not use any tools.";

namespace {
std::string slug(const std::string& s) {
  std::string o;
  for (char c : util::lower(s)) {
    if (isalnum((unsigned char)c)) o += c;
    else if (!o.empty() && o.back() != '-') o += '-';
    if (o.size() > 40) break;
  }
  while (!o.empty() && o.back() == '-') o.pop_back();
  return o.empty() ? "session" : o;
}

std::pair<double, double> transcript_ctx(const std::string& path) {
  int64_t sz = util::fsize(path);
  if (sz <= 0) return {0, 0};
  FILE* f = fopen(path.c_str(), "rb");
  if (!f) return {0, 0};
  int64_t take = std::min<int64_t>(sz, 4 << 20);
  fseeko(f, sz - take, SEEK_SET);
  std::string buf(take, '\0');
  buf.resize(fread(buf.data(), 1, take, f));
  fclose(f);
  auto lines = util::split(buf, '\n');
  for (int i = (int)lines.size() - 1; i >= 0; i--) {
    auto& l = lines[i];
    if (l.find("\"type\":\"assistant\"") == std::string::npos || l.find("\"usage\"") == std::string::npos) continue;
    try {
      json j = json::parse(l);
      if (j.value("isSidechain", false)) continue;
      auto& u = j["message"]["usage"];
      double c = u.value("input_tokens", 0.0) + u.value("cache_read_input_tokens", 0.0) +
                 u.value("cache_creation_input_tokens", 0.0);
      if (c > 0) return {c, util::parse_iso(j.value("timestamp", std::string()))};
    } catch (...) {
    }
  }
  return {0, 0};
}

std::string strip_fences(std::string t) {
  t = util::trim(t);
  for (const char* open : {"```markdown\n", "```md\n", "```\n"}) {
    auto p = t.find(open);
    if (p == std::string::npos || p > 600) continue;
    auto start = p + strlen(open);
    auto end = t.rfind("\n```");
    if (end == std::string::npos || end < start) end = t.size();
    std::string inner = util::trim(t.substr(start, end - start));
    if (inner.size() > t.size() / 2) return inner;
  }
  return t;
}

}  // namespace

std::pair<std::string, double> transcript_model(const std::string& path) {
  int64_t sz = util::fsize(path);
  if (sz <= 0) return {"", 0};
  FILE* f = fopen(path.c_str(), "rb");
  if (!f) return {"", 0};
  int64_t take = std::min<int64_t>(sz, 4 << 20);
  fseeko(f, sz - take, SEEK_SET);
  std::string buf(take, '\0');
  buf.resize(fread(buf.data(), 1, take, f));
  fclose(f);
  auto lines = util::split(buf, '\n');
  for (int i = (int)lines.size() - 1; i >= 0; i--) {
    auto& l = lines[i];
    if (l.find("\"type\":\"assistant\"") == std::string::npos || l.find("\"model\":\"claude-") == std::string::npos) continue;
    try {
      json j = json::parse(l);
      if (j.value("isSidechain", false)) continue;
      auto& msg = j["message"];
      std::string m = msg.value("model", std::string());
      if (m.rfind("claude-", 0) != 0) continue;
      auto& u = msg["usage"];
      double c = u.is_object() ? u.value("input_tokens", 0.0) + u.value("cache_read_input_tokens", 0.0) +
                                     u.value("cache_creation_input_tokens", 0.0)
                               : 0.0;
      return {m, c};
    } catch (...) {
    }
  }
  return {"", 0};
}

void App::run_job(const std::string& label, const std::vector<std::string>& argv, int account, const std::string& cwd,
                  std::function<void(bool, const std::string&)> done) {
  auto j = std::make_unique<Job>();
  j->label = label;
  j->done = std::move(done);
  j->started = util::now();
  j->proc = std::make_unique<Proc>();
  std::vector<std::string> env = {"CLAUDECODE=", "CLAUDE_CODE_ENTRYPOINT=", "CLAUDE_CODE_SSE_PORT="};
  std::string dir = acc.list[std::clamp(account, 0, (int)acc.list.size() - 1)].config_dir();
  env.push_back("CLAUDE_CONFIG_DIR=" + dir);
  std::string err;
  if (!j->proc->start(argv, env, cwd, &err)) {
    if (j->done) j->done(false, err);
    return;
  }
  j->proc->close_stdin();
  jobs.push_back(std::move(j));
}

void App::after(double seconds, std::function<void()> fn) { timers.push_back({util::now() + seconds, std::move(fn)}); }

bool App::pump_jobs() {
  bool changed = false;
  for (size_t i = 0; i < jobs.size();) {
    auto& j = *jobs[i];
    std::string line;
    while (j.proc->next_line(line)) j.out += line + "\n";
    if (j.proc->exited()) {
      while (j.proc->next_line(line)) j.out += line + "\n";
      bool ok = j.proc->exit_code() == 0;
      std::string text = j.out;
      if (!ok) text = j.proc->stderr_tail().empty() ? j.out : j.proc->stderr_tail();
      auto done = std::move(j.done);
      job_exit = j.proc->exit_code();
      job_out = j.out;
      job_err = j.proc->stderr_tail();
      jobs.erase(jobs.begin() + (long)i);
      if (done) done(ok, text);
      changed = true;
      continue;
    }
    i++;
  }
  double now = util::now();
  for (size_t i = 0; i < timers.size();) {
    if (timers[i].first <= now) {
      auto fn = std::move(timers[i].second);
      timers.erase(timers.begin() + (long)i);
      fn();
      changed = true;
    } else {
      i++;
    }
  }
  return changed;
}

HandoffPlan App::plan_handoff(const HandoffSrc& src) {
  HandoffPlan p;
  std::string pref = store.cfg.value("handoff_model", std::string("auto"));
  double ctx = 0, last = 0;
  if (src.live && src.live->last_ctx > 0) {
    ctx = src.live->last_ctx;
    last = src.live->last_api;
  } else {
    std::tie(ctx, last) = transcript_ctx(store.transcript_path(src.cwd, src.id));
  }
  p.ctx = ctx;
  bool live = src.live && src.live->alive && !acc_limited(src.live->account);
  // Claude Code caches prompts for an hour; a cached read costs about a tenth
  bool warm = live && last > 0 && util::now() - last < 55 * 60;
  if (pref == "same" || (pref == "auto" && warm)) {
    if (live) {
      p.side = true;
      p.model = src.live->model_resolved.empty() ? src.live->model : src.live->model_resolved;
      p.why = warm ? "prompt cache is warm, so re-reading the conversation is cheapest on the same model"
                   : "set to use the session's own model";
      return p;
    }
  }
  if (pref == "haiku" || pref == "sonnet" || pref == "opus") {
    p.model = pref;
  } else {
    // Haiku has a 200k window; leave room for its own prompt
    p.model = ctx > 0 && ctx <= 150000 ? "haiku" : "sonnet";
    if (ctx <= 0) p.model = "sonnet";
  }
  p.effort = "low";
  p.why = "cold cache, " + util::fmt_tokens(ctx) + " tokens of context";
  return p;
}

std::string handoff_topic(const std::string& doc) {
  static const std::string sep = R"((?:[\s:,.()|/-]|\xe2\x80[\x93\x94]|\xc2\xb7)*)";
  static const std::string when = R"((?:\d{4}-\d{2}-\d{2}(?:[T -]?\d{1,2}:?\d{2}(?::\d{2})?(?!\d))?|\d{1,2}:\d{2}(?::\d{2})?))";
  static const std::regex front("^" + sep + "(?:hand-?off\\b" + sep + ")?(?:" + when + sep + ")*(?:for\\b" + sep + ")?", std::regex::icase);
  static const std::regex back("(?:" + sep + when + ")+" + sep + "$");
  bool fence = false;
  for (auto& l : util::split(doc, '\n')) {
    if (l.rfind("```", 0) == 0) fence = !fence;
    if (fence || l.rfind("# ", 0) != 0) continue;
    std::string t = std::regex_replace(l.substr(2, 300), front, "", std::regex_constants::format_first_only);
    t = util::trim(std::regex_replace(t, back, ""));
    return t.size() >= 4 ? t : "";
  }
  return "";
}

bool looks_like_handoff(const std::string& doc) {
  std::string t = util::lower(util::trim(doc));
  while (!t.empty() && (t[0] == '(' || t[0] == '*')) t.erase(0, 1);
  for (const char* bad_start : {"api error", "you've hit your", "claude usage limit", "couldn't get an answer", "no answer (",
                                "prompt is too long", "credit balance", "invalid api key", "please run /login"})
    if (t.starts_with(bad_start)) return false;
  return doc.size() >= 200 && (doc.find('#') != std::string::npos || doc.find("**") != std::string::npos);
}

static double pct_now(double pct, double reset) { return reset > 0 && reset < util::now() ? 0 : pct; }

bool App::acc_limited(int a) const {
  if (a < 0 || a >= (int)acc.list.size()) return false;
  auto& u = acc.list[a].usage;
  return pct_now(u.five, u.five_reset) >= 99 || pct_now(u.week, u.week_reset) >= 99;
}

int App::handoff_account(int preferred, int skip) const {
  if (preferred != skip && !acc_limited(preferred)) return preferred;
  int best = -1;
  double best_used = 1e9;
  for (int i = 0; i < (int)acc.list.size(); i++) {
    auto& u = acc.list[i].usage;
    if (i == skip || (u.known && !u.logged_in) || acc_limited(i)) continue;
    double used = !u.known ? 200 : std::max(pct_now(u.five, u.five_reset), pct_now(u.week, u.week_reset));
    if (used < best_used) best = i, best_used = used;
  }
  return best;
}

void App::write_handoff(const HandoffSrc& src, std::function<void(const std::string&)> done, std::function<void()> fail) {
  std::string path = store.handoff_dir(src.cwd) + "/" + util::fmt_date(util::now(), "%Y-%m-%d-%H%M") + "-" +
                     slug(src.title.empty() ? src.id.substr(0, 8) : src.title) + ".md";
  HandoffPlan p = plan_handoff(src);
  std::string stamp = store.handoff_dir(src.cwd) + "/" + util::fmt_date(util::now(), "%Y-%m-%d-%H%M") + "-";
  auto save = [path0 = path, stamp, done](const std::string& text) {
    std::string doc = strip_fences(text), path = path0;
    if (!looks_like_handoff(doc)) return false;
    if (std::string t = handoff_topic(doc); !t.empty()) path = stamp + slug(t) + ".md";
    util::mkdirs(util::dirname(path));
    util::write_file(path, doc + "\n");
    done(path);
    return true;
  };
  if (p.side) {
    toast("Writing the handoff on " + p.model + " (" + p.why + ")…");
    HandoffSrc again = src;
    again.live = nullptr;
    src.live->ask_side(kHandoffPrompt, "Handoff for a fresh session", [this, save, again, done, fail](const std::string& text) {
      if (save(text)) return;
      write_handoff_job(again, plan_handoff(again), save, fail, -1);
    });
    return;
  }
  write_handoff_job(src, p, save, fail, -1);
}

void App::write_handoff_job(const HandoffSrc& src, const HandoffPlan& p, std::function<bool(const std::string&)> save,
                            std::function<void()> fail, int skip) {
  int a = handoff_account(src.account, skip);
  if (a < 0) {
    toast("Couldn't write a handoff: every account is at its limit.", bad);
    if (fail) fail();
    return;
  }
  std::string nice = p.model == "haiku" ? "Haiku" : p.model == "sonnet" ? "Sonnet" : p.model;
  std::string on = a != src.account ? " on " + acc.list[a].name : "";
  toast("Writing the handoff with " + nice + on + " · low effort (" + p.why + ")…");
  if (src.live) src.live->add_note("Writing a handoff with " + nice + on + " at low effort in the background…");
  std::vector<std::string> argv = {claude, "-p", "--resume", src.id, "--fork-session", "--no-session-persistence",
                                   "--allow-account-switch", "--model", p.model, "--effort", p.effort, "--tools", "",
                                   "--strict-mcp-config", "--settings", "{\"disableAllHooks\":true}",
                                   "--output-format", "json", kHandoffPrompt};
  HandoffSrc again = src;
  again.live = nullptr;
  run_job("handoff", argv, a, src.cwd, [this, save, fail, nice, again, p, a, skip](bool good, const std::string& text) {
    std::string out = job_out.find("{\"type\":\"result\"") != std::string::npos ? job_out : text;
    std::string result;
    bool err = !good;
    try {
      auto nl = out.rfind("{\"type\":\"result\"");
      json j = json::parse(nl == std::string::npos ? util::trim(out) : out.substr(nl));
      err = err || j.value("is_error", false);
      result = j.value("result", std::string());
    } catch (...) {
      err = true;
    }
    if (!err && save(result)) return;
    std::string why = util::first_line(util::trim(result.empty() ? out : result), 160);
    if (skip < 0 && util::icontains(why, "limit") && handoff_account(again.account, a) >= 0) {
      write_handoff_job(again, p, save, fail, a);
      return;
    }
    toast("Handoff with " + nice + " failed: " + why, bad);
    if (fail) fail();
  });
}

bool App::docs_before_fresh(HandoffSrc& src) {
  if (src.docs) return false;
  if (auto it = docs_first.find(src.id); it != docs_first.end()) {  // pressed again: don't wait
    if (src.extra.empty()) src = it->second.src;
    src.live = find(src.id);
    src.docs = 1;
    docs_first.erase(it);
    return false;
  }
  src.docs = 1;
  Session* s = src.live;
  if (!store.cfg.value("docs_on_fresh", true) || (s && s->perm_mode == "plan")) return false;
  std::string ask = docs_prompt(src.cwd), last;
  bool failed = false;
  if (s)
    for (auto& it : s->items) {
      if (it.kind == ItemKind::User && it.parent.empty()) last = it.text, failed = false;
      else if (it.kind == ItemKind::Error || (it.kind == ItemKind::Note && it.text == "Stopped")) failed = true;
    }
  if (s && !failed && last.starts_with(ask)) {
    if (!s->busy) return false;
    docs_first[src.id] = {src, s->items.size(), true, util::now()};
    s->add_note(IC_BOOK "  The fresh session opens once the docs are updated. Press Fresh again to skip waiting.");
    return true;
  }
  if (!s || !s->alive || last.empty() || !(s->busy || cache_warm(s)) || acc_limited(s->account)) {
    src.docs = 2;
    return false;
  }
  docs_first[src.id] = {src, 0, false, util::now()};
  s->add_note(std::string(IC_BOOK "  Updating the docs first, then the fresh session opens") +
              (s->busy ? ", once Claude finishes this turn." : ".") + " Press Fresh again to skip this.");
  return true;
}

std::string continued_title(std::string t) {
  while (t.rfind("Continued: ", 0) == 0) t.erase(0, 11);
  return "Continued: " + util::ellipsize(t.empty() ? "session" : t, 40);
}

bool own_handoff(const std::string& cwd) {
  std::string md = util::read_file(cwd + "/CLAUDE.md").value_or("");
  for (auto& c : md) c = (char)tolower((unsigned char)c);
  return md.find("resume here") != std::string::npos || md.find("handoff") != std::string::npos;
}

bool App::docs_behind(Session* s) {
  if (!s || !s->alive || s->perm_mode == "plan" || !store.cfg.value("docs_on_fresh", true)) return false;
  if (!(s->busy || cache_warm(s)) || acc_limited(s->account)) return false;
  std::string ask = docs_prompt(s->cwd).substr(0, 60);
  bool behind = false;
  for (auto& it : s->items)
    if (it.kind == ItemKind::User && it.parent.empty()) behind = it.text.find(ask) == std::string::npos;
  return behind;
}

void App::compact_session(Session* s) {
  if (!s) return;
  if (!s->alive) start(s);
  if (docs_first.count(s->id)) return;
  if (!docs_behind(s)) {
    s->send("/compact");
    return;
  }
  HandoffSrc src{s->id, s->cwd, s->title, s->account, s->model, s->effort, s->handoff, s->handoff_path, s};
  docs_first[s->id] = {src, 0, false, util::now(), 1};
  s->add_note(IC_BOOK "  Updating the docs first (compacting loses detail), then compacting.");
}

bool App::close_with_docs(Session* s) {
  if (!s) return false;
  if (auto it = docs_first.find(s->id); it != docs_first.end()) {
    docs_first.erase(it);
    return false;
  }
  if (!docs_behind(s)) return false;
  close_ask = s->id;
  return true;
}

void App::draw_close_ask() {
  if (!close_ask.empty() && !ImGui::IsPopupOpen("Update the docs first?")) ImGui::OpenPopup("Update the docs first?");
  ImGui::SetNextWindowSize(ImVec2(S(560), 0));
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(22), S(18)));
  if (ImGui::BeginPopupModal("Update the docs first?", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoTitleBar)) {
    Session* s = find(close_ask);
    ui::dialog_head(IC_BOOK, ui::tint(2), "Update the docs before closing?");
    ui::info("There's work in this chat that isn't in the project's docs yet. Claude can write it up now (one short "
             "turn, cheap while the chat's cache is warm) and the chat closes by itself when it's done. The next "
             "chat then starts from the docs instead of re-reading this one.");
    ImGui::Dummy(ImVec2(0, S(8)));
    auto close_it = [&] {
      for (int i = 0; i < (int)sessions.size(); i++)
        if (sessions[i].get() == s) close_session(i);
    };
    if (ui::button(IC_BOOK "  Update docs, then close", ImVec2(0, 0), true) && s) {
      HandoffSrc src{s->id, s->cwd, s->title, s->account, s->model, s->effort, s->handoff, s->handoff_path, s};
      docs_first[s->id] = {src, 0, false, util::now(), 2};
      s->add_note(IC_BOOK "  Updating the docs; this session closes when that's done. Close it again to close right away.");
      close_ask.clear();
      ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ui::ghost_button("Close without updating")) {
      if (s) close_it();
      close_ask.clear();
      ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ui::ghost_button("Cancel") || ui::esc() || !s) {
      close_ask.clear();
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
  }
  ImGui::PopStyleVar();
}

void App::ask_fresh(Session* s) {
  if (!s) return;
  auto d = docs_first.find(s->id);
  bool under_way = (d != docs_first.end() && d->second.then == 0) || (s->retired && s->retired_to.empty());
  if (under_way) continue_fresh(s);
  else ask_next(s, true, s->account, full_until(s->account, s) > 0);
}

// another account can't read this one's thinking blocks, so note the reasoning first
static const char* kCarryPrompt =
    "This conversation is about to move to another Claude account. Your earlier private reasoning won't carry over "
    "there (thinking only works on the account that wrote it), but this chat's visible messages will. In at most 25 "
    "lines, write down what that reasoning holds that isn't already visible in the chat: current hypotheses and how "
    "sure you are, the plan and the next step, numbers or file:line facts you were relying on, and what you ruled out "
    "and why. Plain text, no preamble, no tool calls. Don't continue the task in this turn.";

bool App::account_tied(Session* s) {
  if (!s) return false;
  std::string m = util::lower(s->model_resolved.empty() ? s->model : s->model_resolved);
  json list = store.cfg.value("account_tied_models", json::array({"opus-5-6", "fable-5-2", "mythos-5-2"}));
  if (!list.is_array()) return false;
  for (auto& t : list)
    if (t.is_string() && !t.get<std::string>().empty() && m.find(t.get<std::string>()) != std::string::npos) return true;
  return false;
}

bool App::can_carry(Session* s) {
  return s && s->alive && s->has_history && account_tied(s) && !acc_limited(s->account) && !docs_first.count(s->id) &&
         store.cfg.value("carry_reasoning", true);
}

void App::carry_then_switch(Session* s, int a) {
  if (!s || a < 0 || a >= (int)acc.list.size() || a == s->account) return;
  take_back(s);
  if (!can_carry(s)) {
    switch_account(s, a, true);
    return;
  }
  HandoffSrc src{s->id, s->cwd, s->title, s->account, s->model, s->effort, s->handoff, s->handoff_path, s};
  DocsFirst d{src, 0, false, util::now(), 3};
  d.to_account = a;
  docs_first[s->id] = d;
  s->add_note("Writing a carry-over note of Claude's reasoning before moving to " + acc.list[a].name + "…", ItemKind::Note);
  toast("Carry-over note first, then " + acc.list[a].name + " (press Stop to cancel the move)");
}

void App::docs_first_check() {
  for (auto it = docs_first.begin(); it != docs_first.end();) {
    auto& d = it->second;
    Session* s = find(it->first);
    bool go = false;
    if (d.then && (!s || !s->alive)) {
      int then = d.then, a = d.to_account;
      it = docs_first.erase(it);
      if (then == 3 && s) {
        switch_account(s, a, true);
        return;
      }
      continue;
    }
    if (!s || !s->alive) {
      d.src.docs = 2, go = true;
    } else if (s->busy) {
      d.idle = util::now();
    } else if (util::now() - d.idle > 1.5) {  // a queued message may start right after a turn ends
      if (!d.sent && !s->goal.empty()) {
        s->pause_goal();
      } else if (!d.sent) {
        d.sent = true;
        d.from = s->items.size();
        d.idle = util::now();
        if (d.then == 3) s->send(kCarryPrompt);
        else
        s->send(docs_prompt(s->cwd) + (d.then == 1 ? "\n\nThe chat gets compacted right after this, so finish the edits in this turn."
                                       : d.then == 2 ? "\n\nThis session closes right after this, so finish the edits in this turn; don't leave them to a background helper."
                                                     : "\n\nA fresh session starts right after this, so finish the edits in this turn; don't leave them "
                                                       "to a background helper."));
      } else {
        bool stopped = false;
        d.src.docs = 1;
        for (size_t i = d.from; i < s->items.size(); i++) {
          if (s->items[i].kind == ItemKind::Error) d.src.docs = 2;
          if (s->items[i].kind == ItemKind::Note && s->items[i].text == "Stopped") stopped = true;
        }
        if (stopped) {
          toast(d.then == 3 ? "Stopped, so it stays on this account." : d.then == 1 ? "Stopped, so it wasn't compacted." : d.then == 2 ? "Stopped, so the session stays open." : "Stopped, so the fresh session wasn't opened.", warn);
          it = docs_first.erase(it);
          go_on_there.erase(s->id);
          s->resume_auto();
          continue;
        }
        go = true;
      }
    }
    if (!go) {
      ++it;
      continue;
    }
    if (d.then == 3) {
      int a = d.to_account;
      bool wrote = false;
      for (size_t i = d.from; i < s->items.size(); i++)
        if (s->items[i].kind == ItemKind::Text && !util::trim(s->items[i].text).empty()) wrote = true;
      bool err = d.src.docs == 2;
      it = docs_first.erase(it);
      if (!wrote || err) toast("Couldn't write the carry-over note; switching without it.", warn);
      switch_account(s, a, true);
      return;
    }
    if (d.then) {
      int then = d.then;
      it = docs_first.erase(it);
      if (then == 1) s->send("/compact"), s->resume_auto();
      else
        for (int i = 0; i < (int)sessions.size(); i++)
          if (sessions[i].get() == s) close_session(i);
      return;
    }
    HandoffSrc src = d.src;
    src.live = s;
    it = docs_first.erase(it);
    continue_from(src);
    return;  // opening a session can change the list
  }
}

void App::continue_from(const HandoffSrc& from) {
  HandoffSrc src = from;
  Session* old = find(src.id);
  if (old && old->retired && old->retired_to.empty() && util::now() - old->retired_at < 600) {
    toast("Already moving to a fresh session: the handoff is being written.");
    return;
  }
  if (!util::exists(store.transcript_path(src.cwd, src.id)) && !(src.live && src.live->alive)) src.docs = 1;
  if (!src.ready.empty() && looks_like_handoff(util::read_file(src.ready).value_or(""))) {
    src.docs = 1;
    src.handoff = false;
    docs_first.erase(src.id);
  } else {
    src.ready.clear();
  }
  if (docs_before_fresh(src)) return;
  retire(old);
  auto launch = [this, src](const std::string& path) {
    std::string prompt = continue_prompt(src.id, path);
    if (path.empty())
      prompt = "You're continuing work from a previous Claude Code session (" + src.id.substr(0, 8) + "). Its handoff couldn't be written. The chat "
               "is saved as JSON lines at `" + store.transcript_path(src.cwd, src.id) + "`: read only the user and assistant text near its end, "
               "check the current state of the files it mentions, then carry on from where it left off.";
    prompt += handover_note(find(src.id));
    if (json open = open_tasks(src.id); !open.empty()) {
      prompt += "\n\nThe previous chat's to-do list moved here, with its numbers (TaskList shows it). Go on with these tasks through TaskUpdate "
                "instead of making a new list. Complete or delete the ones the handoff says are done or dropped:";
      for (auto& t : open)
        prompt += "\n- #" + t.value("id", std::string()) + (t.value("status", std::string()) == "in_progress" ? " (in progress) " : " ") + t.value("subject", std::string());
    }
    if (src.docs == 2)
      prompt += "\n\nFirst, bring the docs up to date from the handoff if they're behind it (keep anything in them that's newer than "
                "the handoff): " + docs_prompt(src.cwd);
    if (!src.note.empty()) prompt += "\n\n" + src.note;
    if (std::string low = low_note(src.account); !low.empty()) prompt += "\n\n" + low;
    if (src.wait)
      prompt += "\n\nDon't start working yet: read the handoff, say in two or three lines where things stand and what the next step is, then wait for the "
                "user's message.";
    if (!src.extra.empty()) prompt += "\n\nThen, the user's next message:\n\n" + src.extra;
    std::string topic = path.empty() ? "" : handoff_topic(util::read_file(path).value_or(""));
    next_name = name_after(src.id, src.cwd, topic.empty() ? src.title : topic);
    heir_of = src.id;
    Session* n = new_session(src.cwd, prompt, src.account, src.model, src.effort);
    heir_of.clear();
    if (src.handoff && !own_handoff(src.cwd)) {
      n->handoff = true;
      n->handoff_path = path;
      auto& m = store.session_meta(n->id);
      m.handoff = true;
      m.handoff_path = path;
      n->send(handoff_instructions(*n), "next", {}, false, false);
    }
    if (Session* o = find(src.id)) {
      if (o->rc_wanted && !n->rc_wanted) {
        n->ready ? n->set_remote(true) : void(n->rc_wanted = true);
        store.session_meta(n->id).remote = true;
      }
      o->retired = true, o->retired_to = n->id;
      n->carry_goal = o->carry_goal, n->carry_loop = o->carry_loop;
      o->carry_goal.clear(), o->carry_loop.clear();
      if (!src.wait) n->resume_auto();
      o->add_note(IC_FORWARD "  Handed over to a fresh session. This chat closes by itself once the new one is working and its background "
                             "jobs are done. You can reopen it under Recent.");
    }
    save_config();
  };
  if (!src.ready.empty()) {
    launch(src.ready);
    return;
  }
  if (src.handoff && looks_like_handoff(util::read_file(src.handoff_path).value_or(""))) {
    launch(src.handoff_path);
    return;
  }
  if (!util::exists(store.transcript_path(src.cwd, src.id)) && !(src.live && src.live->alive)) {
    toast("Nothing to continue from yet.", warn);
    if (old) old->retired = false, old->resume_auto();
    return;
  }
  write_handoff(src, launch, [this, src, launch] {
    if (!src.by_limit) {
      if (Session* o = find(src.id)) o->retired = false, o->resume_auto();
      return;
    }
    after(120, [this, src, launch] {
      HandoffSrc again = src;
      again.live = nullptr;
      write_handoff(again, launch, [launch] { launch(""); });
    });
  });
}

void App::continue_fresh(Session* s) {
  if (!s) return;
  HandoffSrc src{s->id, s->cwd, s->title, s->account, s->model, s->effort, s->handoff, s->handoff_path, s};
  if (auto it = wrap_file.find(s->id); it != wrap_file.end()) {
    bool asked = false;
    for (size_t i = it->second.second; i < s->items.size(); i++) asked |= s->items[i].kind == ItemKind::User;
    if (!asked) src.ready = it->second.first;
  }
  continue_from(src);
}

void App::pick_up(const SessionInfo& si) {
  auto& m = store.session_meta(si.id);
  Session* live = find(si.id);
  if (live) {
    ask_fresh(live);
    return;
  }
  ask_next_closed(si, m.account >= 0 && m.account < (int)acc.list.size() ? m.account : acc.active);
}

void App::launch_swarm(Session* s, const SwarmCfg& c) {
  if (!s || util::trim(c.task).empty()) return;
  std::string count = c.agents <= 0 ? "as many as the work naturally splits into (between 2 and 8)"
                                    : "exactly " + std::to_string(c.agents);
  std::string how =
      c.mode == 0
          ? "Split the task into " + count +
                " independent parts that can be done in parallel without stepping on each other (different files "
                "or areas). If parts depend on each other, run the dependency first, then the rest in parallel."
          : "Give the whole task to " + count +
                " agents in parallel, each taking a deliberately different approach. Then compare their results and "
                "keep the best one (or combine the best ideas).";
  std::string prompt = "Split this task across parallel subagents.\n\nTask: " + c.task + "\n\n" + how +
                       "\n\nLaunch all of them in a single message (several Agent tool calls at once) so they run "
                       "concurrently. On every Agent call set model: \"" + c.model + "\" and effort: \"" + c.effort +
                       "\"" + (c.worktrees ? " and isolation: \"worktree\"" : "") +
                       ". Give each agent a complete, self-contained brief: the goal, the exact scope it owns, what "
                       "it must not touch, and what to report back. When they are done, integrate their work, check "
                       "that everything builds/passes, fix conflicts, and give me a short summary of who did what.";
  if (!s->alive) start(s);
  s->send(prompt, s->busy ? "next" : "");
  right_tab = 1;
  toast("Subagents launched on " + c.model + " agents", ok);
}

void App::draw_swarm_modal() {
  if (show_swarm) {
    ImGui::OpenPopup("##swarm");
    show_swarm = false;
  }
  float ts = text_size();
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSize(ImVec2(S(760), 0));
  if (!ui::begin_dialog("##swarm", ImGuiWindowFlags_AlwaysAutoResize)) return;
  Session* s = cur();
  ui::dialog_head(IC_ROBOT, ui::tint(4), "Subagents");
  ui::info("Claude splits the work and runs several subagents at once on the model you pick. You can watch each "
           "one live in the Agents tab. More agents and bigger models use your limits faster: each agent reads its own context.");
  ImGui::Dummy(ImVec2(0, S(4)));
  if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
  ui::input_area("##task", "What should the agents do? e.g. add tests for every subsystem", &swarm.task, ImVec2(-1, S(90)));
  auto row = [&](const char* l) {
    ImGui::AlignTextToFramePadding();
    ui::text(l, F.medium, ts * 0.88f);
    ImGui::SameLine(S(190));
  };
  row("Mode");
  const char* modes[] = {"Split the work", "Compete on approaches"};
  ui::segmented("smode", &swarm.mode, modes, 2, S(540));
  row("Agents");
  ImGui::SetNextItemWidth(S(140));
  if (ImGui::InputInt("##sn", &swarm.agents)) swarm.agents = std::max(0, swarm.agents);
  ui::info("0 lets Claude decide. No upper limit.");
  row("Agent model");
  const char* ml[] = {"Haiku", "Sonnet", "Opus", "Fable"};
  const char* mv[] = {"haiku", "sonnet", "opus", "fable"};
  int mi = 1;
  for (int i = 0; i < 4; i++)
    if (swarm.model == mv[i]) mi = i;
  if (ui::segmented("smdl", &mi, ml, 4, S(540))) swarm.model = mv[mi];
  row("Agent effort");
  const char* el[] = {"Low", "Medium", "High", "Extra high", "Max"};
  const char* ev[] = {"low", "medium", "high", "xhigh", "max"};
  int ei = 1;
  for (int i = 0; i < 5; i++)
    if (swarm.effort == ev[i]) ei = i;
  if (ui::segmented("seff", &ei, el, 5, S(540))) swarm.effort = ev[ei];
  row("Worktrees");
  ui::check("Own git worktree per agent", &swarm.worktrees);
  ui::info("No edit conflicts between agents.");
  ImGui::Dummy(ImVec2(0, S(8)));
  bool ok_to_go = s && !util::trim(swarm.task).empty();
  if (ui::button(IC_PLAY "  Launch subagents", ImVec2(S(220), 0), true, ok_to_go)) {
    launch_swarm(s, swarm);
    swarm.task.clear();
    ImGui::CloseCurrentPopup();
  }
  ImGui::SameLine();
  if (ui::ghost_button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
  ImGui::EndPopup();
}

void ui::qr(const std::string& text, float size) {
  using qrcodegen::QrCode;
  static std::string last;
  static std::vector<bool> mods;
  static int n = 0;
  if (text != last) {
    QrCode q = QrCode::encodeText(text.c_str(), QrCode::Ecc::MEDIUM);
    n = q.getSize();
    mods.assign((size_t)n * n, false);
    for (int y = 0; y < n; y++)
      for (int x = 0; x < n; x++) mods[(size_t)y * n + x] = q.getModule(x, y);
    last = text;
  }
  ImVec2 p = ImGui::GetCursorScreenPos();
  auto* dl = ImGui::GetWindowDrawList();
  float quiet = 3, cell = std::floor(size / (n + quiet * 2));
  float total = cell * (n + quiet * 2);
  dl->AddRectFilled(p, ImVec2(p.x + total, p.y + total), IM_COL32_WHITE, S(6));
  for (int y = 0; y < n; y++)
    for (int x = 0; x < n; x++)
      if (mods[(size_t)y * n + x]) {
        ImVec2 a(p.x + (x + quiet) * cell, p.y + (y + quiet) * cell);
        dl->AddRectFilled(a, ImVec2(a.x + cell, a.y + cell), IM_COL32_BLACK);
      }
  ImGui::Dummy(ImVec2(total, total));
}

std::string App::limits_summary() {
  std::string out = "[CCDesk] Account limits:";
  for (int i = 0; i < (int)acc.list.size(); i++) {
    auto& a = acc.list[i];
    auto& u = a.usage;
    out += "\n" + std::to_string(i + 1) + ". " + a.name + ": ";
    if (!u.logged_in) {
      out += "not logged in";
      continue;
    }
    out += "5h " + (u.five >= 0 ? std::to_string((int)u.five) + "%" : std::string("?")) + ", week " +
           (u.week >= 0 ? std::to_string((int)u.week) + "%" : std::string("?"));
    if (u.five_reset > 0) out += " (5h resets " + util::fmt_until(u.five_reset) + ")";
  }
  out += "\nSend /account <number> to move this session to another account.";
  return out;
}

bool App::handle_remote_prompt(Session* s, const std::string& text) {
  std::string t = util::lower(util::trim(text));
  if (!t.starts_with("/")) return false;
  auto parts = util::split(t.substr(1), ' ');
  std::string cmd = parts.empty() ? "" : parts[0];
  std::string arg = parts.size() > 1 ? util::trim(t.substr(1 + cmd.size())) : "";
  auto reply = [s](const std::string& msg) { s->send(msg, s->busy ? "later" : "", {}, false, true); };
  if (cmd == "limits" || cmd == "accounts" || cmd == "usage-all") {
    acc.poll_all();
    std::string sid = s->id;
    after(6, [this, sid] {
      if (Session* ss = find(sid)) ss->send(limits_summary(), ss->busy ? "later" : "", {}, false, true);
    });
    return true;
  }
  if (cmd == "account" || cmd == "switch") {
    int target = -1;
    if (!arg.empty() && isdigit((unsigned char)arg[0])) target = atoi(arg.substr(0, 3).c_str()) - 1;
    if (target >= (int)acc.list.size()) target = -1;
    for (int i = 0; i < (int)acc.list.size() && target < 0; i++)
      if (util::icontains(acc.list[i].name, arg)) target = i;
    if (target < 0 || target >= (int)acc.list.size()) {
      reply(limits_summary());
      return true;
    }
    if (target == s->account) {
      reply("[CCDesk] Already on " + acc.list[target].name + ".");
      return true;
    }
    if (!acc.list[target].usage.logged_in) {
      reply("[CCDesk] " + acc.list[target].name + " isn't logged in on this computer yet.");
      return true;
    }
    if (s->busy) {
      reply("[CCDesk] Claude is mid-task. Send /account again when it's done, or send /stop first.");
      return true;
    }
    std::string name = acc.list[target].name;
    reply("[CCDesk] Moving this session to " + name +
          ". This remote link stops working in a moment. To keep going from your phone, open claude.ai/code "
          "signed in as " + name + " and pick the session “" + util::ellipsize(s->title, 50) +
          "” (Remote Control is turned back on for it automatically).");
    std::string id = s->id;
    after(3, [this, id, target] {
      if (Session* ss = find(id)) carry_then_switch(ss, target);
    });
    return true;
  }
  if (cmd == "stop") {
    s->interrupt();
    return true;
  }
  if (cmd == "progress") {
    progress_report(s);
    return false;
  }
  if (cmd == "ccdesk") {
    reply("[CCDesk] Phone commands: /limits (all accounts' usage), /account <n> (move this session), /stop "
          "(interrupt Claude). Anything else goes to Claude as usual.");
    return true;
  }
  return false;
}

void App::draw_remote_popup(Session* s) {
  float ts = text_size();
  if (!ImGui::BeginPopup("##remote")) return;
  ImGui::Dummy(ImVec2(S(420), 0));
  ui::text(IC_PHONE "  Remote Control", F.semi, ts * 1.1f);
  ui::info("Continue this session from the Claude app on your phone or claude.ai/code. It keeps running on this computer. "
           "From the phone you can also send: /limits (usage of all accounts), /account 2 (move this session to "
           "another account), /stop.");
  ImGui::Dummy(ImVec2(0, S(6)));
  bool on = s->rc_wanted;
  const char* opts[] = {"Off", "On"};
  int v = on ? 1 : 0;
  if (ui::segmented("rc", &v, opts, 2, S(200))) {
    if (!s->alive && v) start(s);
    s->set_remote(v == 1);
    store.session_meta(s->id).remote = v == 1;
    save_config();
  }
  if (s->rc_wanted) {
    ImGui::SameLine();
    std::string st = s->rc_url.empty() ? "connecting…" : s->rc_state.empty() ? "ready" : s->rc_state;
    ui::dot(s->rc_state == "connected" ? ok : warn, S(4));
    ImGui::SameLine();
    ui::text(st.c_str(), F.ui, ts * 0.82f, dim);
    ImGui::SameLine(0, S(12));
    if (ImGui::SmallButton(s->rc_pending ? "Reconnecting…" : "Reconnect") && !s->rc_pending) s->reconnect_remote();
    if (ImGui::IsItemHovered())
      ImGui::SetTooltip("Not showing on your phone or claude.ai? This re-registers the session (new link).");
  }
  if (!s->rc_url.empty()) {
    ImGui::Dummy(ImVec2(0, S(6)));
    ui::qr(s->rc_url, S(220));
    ImGui::SameLine(0, S(14));
    ImGui::BeginGroup();
    ui::text("Scan with your phone", F.semi, ts * 0.9f);
    ui::text(acc.list[std::clamp(s->account, 0, (int)acc.list.size() - 1)].name.c_str(), F.ui, ts * 0.8f, dim);
    ui::info("Your phone must be signed in to the same account.");
    ImGui::Dummy(ImVec2(0, S(6)));
    if (ui::button(IC_COPY "  Copy link", ImVec2(S(190), 0))) util::set_clipboard(s->rc_url);
    if (ui::button(IC_EXTERNAL "  Open", ImVec2(S(190), 0))) util::open_url(s->rc_url);
    ImGui::EndGroup();
    ImGui::Dummy(ImVec2(0, S(6)));
  }
  ImGui::Separator();
  bool all = store.cfg.value("remote_default", false);
  if (ui::check("Turn on for every new session", &all)) {
    store.cfg["remote_default"] = all;
    save_config();
  }
  ImGui::EndPopup();
}
