#include <algorithm>

#include "app.h"
#include "settings_ui.h"
#include "imgui_stdlib.h"

using namespace theme;

bool App::token_saver(Session* s) {
  if (s) {
    json d = project_defaults(s->cwd);
    if (d.contains("token_saver") && d["token_saver"].is_boolean()) return d["token_saver"];
  }
  return store.cfg.value("token_saver", true);
}

bool App::cache_warm(Session* s) { return s && s->last_api > 0 && util::now() - s->last_api < 3600 - 60; }

double App::context_window(Session* s) {
  if (s->context.is_object() && s->context.value("maxTokens", 0.0) > 0) return s->context.value("maxTokens", 0.0);
  std::string m = util::lower(s->model_resolved + s->model);
  return m.find("[1m]") != std::string::npos || m.find("1m") != std::string::npos ? 1000000.0 : 200000.0;
}

const char* App::kTokenNote =
    "Keep this conversation's context lean (the user pays per token re-read): for broad searches, exploring an "
    "unfamiliar codebase, or reading many files, use a subagent (Explore or general-purpose, a cheaper model is fine) "
    "and keep only its summary here. Read a file before editing it. Don't re-read files you just read unless they "
    "changed. Prefer targeted Grep/Read ranges over reading whole large files. Every tool call re-reads this whole "
    "conversation, so: batch related checks into one Bash call (chain with && or ;) or make parallel tool calls in one "
    "message instead of one small command per turn; for long runs (builds, tests) use run_in_background and wait "
    "for the completion notification instead of sleep-polling; trim long command output (grep for errors/FAIL, tail "
    "-40) rather than printing whole logs; don't re-read an image you've already seen unless it changed, and crop or "
    "downscale renders before viewing; convert PDFs with pdftotext before reading them.";

namespace {
struct Guard {
  int kind = 0;
  int account = 0;
  std::string sid, model, effort, old_model, old_effort, text, priority;
  std::vector<std::string> images, files;
  bool open = false, remember = false;
} g_guard;

struct HeldSend {
  std::string from, text, priority;
  std::vector<std::string> images, files;
  double since = 0;
};
std::map<std::string, HeldSend> g_held;
std::set<std::string> g_model_ok;

std::string bare_model(std::string m) {
  m = util::lower(m);
  if (auto b = m.find('['); b != std::string::npos) m.erase(b);
  return m;
}

// "claude-opus-5-6[1m]" -> "Opus 5.6"
std::string nice_model(const std::string& id) {
  std::string m = bare_model(id);
  if (m.rfind("claude-", 0) == 0) m.erase(0, 7);
  auto d = m.find('-');
  if (d == std::string::npos || m.empty()) return id;
  std::string fam = m.substr(0, d), ver = m.substr(d + 1);
  std::replace(ver.begin(), ver.end(), '-', '.');
  fam[0] = (char)std::toupper((unsigned char)fam[0]);
  return fam + " " + ver;
}

std::string resolve_model(const json& models, const std::string& alias) {
  if (util::lower(alias).rfind("claude-", 0) == 0) return alias;
  if (models.is_array())
    for (auto& m : models)
      if (m.is_object() && m.value("value", std::string()) == alias) return m.value("resolvedModel", std::string());
  return "";
}
}  // namespace

std::pair<std::string, double> transcript_model(const std::string& path);

// a new model has no cache for this chat
bool App::guard_new_model(Session* s, Composer& c, const std::string& priority) {
  if (!token_saver(s) || !store.cfg.value("guard_new_model", true) || s->busy || !s->has_history) return false;
  if (g_model_ok.count(s->id) || g_held.count(s->id)) return false;
  if (s->alive && !s->model_resolved.empty()) return false;
  auto [from, ctx] = transcript_model(store.transcript_path(s->cwd, s->id));
  if (from.empty() || std::max(ctx, s->last_ctx) < store.cfg.value("guard_ctx", 25000.0)) return false;
  if (s->ready) {
    std::string to = resolve_model(s->init.value("models", json::array()), s->model);
    if (to.empty() || bare_model(to) == bare_model(from)) return false;
  }
  HeldSend h;
  h.from = from, h.text = util::trim(c.text), h.priority = priority, h.images = c.attachments, h.files = c.files;
  h.since = util::now();
  g_held[s->id] = h;
  c.text.clear(), c.attachments.clear(), c.files.clear();
  if (!s->alive) start(s);
  return true;
}

void App::held_send_check() {
  for (auto it = g_held.begin(); it != g_held.end();) {
    Session* s = find(it->first);
    if (!s) {
      it = g_held.erase(it);
      continue;
    }
    HeldSend h = it->second;
    std::string to;
    bool known = s->ready;
    if (known) to = resolve_model(s->init.value("models", json::array()), s->model);
    if (!known && s->alive && util::now() - h.since < 20) {
      ++it;
      continue;
    }
    it = g_held.erase(it);
    if (!to.empty() && bare_model(to) != bare_model(h.from)) {
      g_guard = Guard{};
      g_guard.kind = 4;
      g_guard.sid = s->id;
      g_guard.model = to;
      g_guard.old_model = h.from;
      g_guard.text = h.text;
      g_guard.images = h.images;
      g_guard.files = h.files;
      g_guard.priority = h.priority;
      g_guard.open = true;
      return;
    }
    g_model_ok.insert(s->id);
    Composer tmp;
    tmp.text = h.text, tmp.attachments = h.images, tmp.files = h.files;
    submit(s, tmp, h.priority);
    return;
  }
}

bool App::request_switch(Session* s, const std::string& model, const std::string& effort) {
  bool costly = s->alive && cache_warm(s) && s->last_ctx > store.cfg.value("guard_ctx", 25000.0);
  if (!token_saver(s) || !costly || !store.cfg.value("guard_switch", true)) {
    if (model != s->model) s->set_model(model);
    if (effort != s->effort) s->set_effort(effort);
    auto& m = store.session_meta(s->id);
    m.model = s->model;
    m.effort = s->effort;
    save_config();
    return true;
  }
  g_guard = Guard{};
  g_guard.kind = 1;
  g_guard.sid = s->id;
  g_guard.model = model;
  g_guard.effort = effort;
  g_guard.open = true;
  return false;
}

bool App::guard_send(Session* s, Composer& c, const std::string& priority) {
  if (guard_new_model(s, c, priority)) return true;
  if (!token_saver(s) || s->busy || s->last_ctx <= 0 || cache_warm(s)) return false;
  if (s->last_ctx < store.cfg.value("cold_ctx", 60000.0)) return false;
  std::string mode = store.cfg.value("cold_default", std::string("ask"));
  if (mode == "send") return false;
  std::string t = util::trim(c.text);
  if (t.starts_with("/")) return false;
  if (mode == "ask") {
    g_guard = Guard{};
    g_guard.kind = 2;
    g_guard.sid = s->id;
    g_guard.text = t;
    g_guard.images = c.attachments;
    g_guard.files = c.files;
    g_guard.priority = priority;
    g_guard.open = true;
    return true;
  }
  std::string text = t;
  for (auto& f : c.files) text += " @" + f;
  if (mode == "fresh") {
    HandoffSrc src{s->id, s->cwd, s->title, s->account, s->model, s->effort, s->handoff, s->handoff_path, s};
    src.extra = text;
    continue_from(src);
  } else {
    if (!s->alive) start(s);
    s->send("/compact");
    before_send(s);
    s->send(text, "later", c.attachments);
  }
  c.text.clear();
  c.attachments.clear();
  c.files.clear();
  return true;
}

bool App::guard_switch_account(Session* s, int a) {
  if (!store.cfg.value("guard_account", true)) return false;
  if (!s->has_history && std::none_of(s->items.begin(), s->items.end(), [](const Item& i) { return i.kind == ItemKind::User; })) return false;
  ask_next(s, false, a, full_until(a, s) > 0, false, !s->busy && s->limited_until < util::now());
  return true;
}

void App::draw_guard_modal() {
  if (g_guard.open) {
    ImGui::OpenPopup("##guard");
    g_guard.open = false;
  }
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSize(ImVec2(S(640), 0));
  if (!ui::begin_dialog("##guard", ImGuiWindowFlags_AlwaysAutoResize)) return;
  Session* s = find(g_guard.sid);
  if (!s) {
    ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    return;
  }
  std::string ctx = util::fmt_tokens(s->last_ctx);
  auto close = [&] { ImGui::CloseCurrentPopup(); };
  ImGui::PushTextWrapPos(S(600));
  if (g_guard.kind == 1) {
    ui::dialog_head(IC_WARN, warn, ("Switching reads all " + ctx + " tokens again, at full price").c_str(), ("Changing the " + std::string(g_guard.model != s->model ? "model" : "effort") +
              " throws away the prompt cache, so the next message re-reads all " + ctx +
              " tokens at full price instead of about a tenth.").c_str());
    ImGui::Dummy(ImVec2(0, S(6)));
    if (ui::button((IC_FORWARD "  Start fresh on " + g_guard.model + " · " + g_guard.effort + " (recommended)").c_str(),
                   ImVec2(-1, 0), true)) {
      HandoffSrc src{s->id, s->cwd, s->title, s->account, g_guard.model, g_guard.effort, s->handoff, s->handoff_path, s};
      continue_from(src);
      close();
    }
    if (ui::button((IC_ROBOT "  Keep this conversation, use a " + g_guard.model + " subagent for the next task").c_str(), ImVec2(-1, 0))) {
      auto& c = composers[s];
      c.text += (c.text.empty() ? "" : "\n\n") + std::string("(Delegate this to a ") + g_guard.model + " subagent at " +
                g_guard.effort + " effort with the Agent tool.)";
      c.focus = true;
      close();
    }
    if (ui::ghost_button("Switch anyway")) {
      s->set_model(g_guard.model);
      s->set_effort(g_guard.effort);
      auto& m = store.session_meta(s->id);
      m.model = s->model;
      m.effort = s->effort;
      if (g_guard.remember) store.cfg["guard_switch"] = false;
      save_config();
      close();
    }
    ImGui::SameLine();
    if (ui::ghost_button("Cancel") || ui::esc()) close();
    ImGui::SameLine();
    ui::check("Don't ask again", &g_guard.remember);
  } else if (g_guard.kind == 4) {
    std::string from = nice_model(g_guard.old_model), to = nice_model(g_guard.model);
    std::string text = g_guard.text;
    for (auto& f : g_guard.files) text += " @" + f;
    double c4 = std::max(s->last_ctx, transcript_model(store.transcript_path(s->cwd, s->id)).second);
    std::string ctx4 = util::fmt_tokens(c4);
    ui::dialog_head(IC_WARN, warn, ("This chat would wake up on " + to).c_str(), ("It last ran on " + from + " and has " + ctx4 + " tokens. \"" + s->model + "\" now means " + to + ". " + to + " has no cache for this conversation, so the first message "
              "re-reads all " + ctx4 + " tokens at full price, and it can't read the reasoning " + from +
              " did here, so it carries on from the visible chat only. A fresh session starts clean on " + to +
              " from a short handoff.").c_str());
    ImGui::Dummy(ImVec2(0, S(6)));
    auto restore = [&] {
      auto& c = composers[s];
      c.text = g_guard.text, c.attachments = g_guard.images, c.files = g_guard.files;
    };
    if (ui::button((IC_FORWARD "  Fresh session on " + to + " from a handoff, then send this (recommended)").c_str(), ImVec2(-1, 0), true)) {
      HandoffSrc src{s->id, s->cwd, s->title, s->account, s->model, s->effort, s->handoff, s->handoff_path, s};
      src.extra = text;
      continue_from(src);
      close();
    }
    if (ui::button((IC_CLOCK "  Keep this chat on " + from + " (its reasoning stays readable)").c_str(), ImVec2(-1, 0))) {
      g_model_ok.insert(s->id);
      if (!s->alive) start(s);
      s->set_model(g_guard.old_model);
      auto& m = store.session_meta(s->id);
      m.model = s->model;
      save_config();
      before_send(s);
      s->send(text, g_guard.priority, g_guard.images);
      close();
    }
    if (ui::ghost_button(("Resume on " + to + " anyway").c_str())) {
      if (g_guard.remember) store.cfg["guard_new_model"] = false, save_config();
      g_model_ok.insert(s->id);
      if (!s->alive) start(s);
      before_send(s);
      s->send(text, g_guard.priority, g_guard.images);
      close();
    }
    ImGui::SameLine();
    if (ui::ghost_button("Cancel") || ui::esc()) {
      restore();
      close();
    }
    ImGui::SameLine();
    ui::check("Don't ask again", &g_guard.remember);
  } else {
    double idle = util::now() - s->last_api;
    ui::dialog_head(IC_CLOCK, warn, ("Sending reads all " + ctx + " tokens again, at full price").c_str(),
                    ("This chat's cache has expired: the last reply was " + util::fmt_duration(idle) + " ago, and the cache lasts an hour.").c_str());
    ImGui::Dummy(ImVec2(0, S(6)));
    auto remember = [&](const char* mode) {
      if (g_guard.remember) {
        store.cfg["cold_default"] = mode;
        save_config();
      }
    };
    std::string text = g_guard.text;
    for (auto& f : g_guard.files) text += " @" + f;
    if (ui::button(IC_FORWARD "  Fresh session from a handoff, then send this (recommended)", ImVec2(-1, 0), true)) {
      HandoffSrc src{s->id, s->cwd, s->title, s->account, s->model, s->effort, s->handoff, s->handoff_path, s};
      src.extra = text;
      continue_from(src);
      remember("fresh");
      composers[s].text.clear(), composers[s].attachments.clear(), composers[s].files.clear();
      close();
    }
    if (ui::button(IC_INBOX "  Compact first, then send", ImVec2(-1, 0))) {
      if (!s->alive) start(s);
      s->send("/compact");
      before_send(s);
      s->send(text, "later", g_guard.images);
      remember("compact");
      composers[s].text.clear(), composers[s].attachments.clear(), composers[s].files.clear();
      close();
    }
    if (ui::ghost_button("Send anyway")) {
      remember("send");
      if (!s->alive) start(s);
      before_send(s);
      s->send(text, g_guard.priority, g_guard.images);
      composers[s].text.clear(), composers[s].attachments.clear(), composers[s].files.clear();
      close();
    }
    ImGui::SameLine();
    if (ui::ghost_button("Cancel") || ui::esc()) close();
    ImGui::SameLine();
    ui::check("Remember my choice", &g_guard.remember);
  }
  ImGui::PopTextWrapPos();
  ImGui::EndPopup();
}

void App::context_check(Session* s) {
  if (!token_saver(s) || s->last_ctx <= 0) return;
  double frac = s->last_ctx / context_window(s);
  double lim = store.cfg.value("fresh_pct", 70) / 100.0;
  double fk = store.cfg.value("fresh_k", 150) * 1000.0;  // big windows (1M) make % too late: also a token limit
  if (frac < lim && (fk <= 0 || s->last_ctx < fk)) return;
  static std::set<std::string> nudged;
  if (store.cfg.value("auto_fresh", false) && !nudged.count(s->id)) {
    // background jobs belong to this chat
    int running = 0;
    for (auto& [id, t] : s->tasks)
      if (t.running() && util::now() - t.ts < 4 * 3600) running++;
    if (running) {
      static std::set<std::string> told;
      if (told.insert(s->id).second)
        s->add_note(IC_FORWARD "  This chat is " + std::to_string((int)(s->last_ctx / 1000)) + "k tokens. A fresh session will start once " +
                    (running == 1 ? std::string("its background job finishes") : "its " + std::to_string(running) + " background jobs finish") +
                    ", so nothing is cut off.");
      return;
    }
    nudged.insert(s->id);
    s->add_note(IC_FORWARD "  This chat is " + std::to_string((int)(s->last_ctx / 1000)) + "k tokens: starting a fresh session from a handoff (Settings > Token saving).");
    continue_fresh(s);
    return;
  }
  if (!nudged.count(s->id)) {
    nudged.insert(s->id);
    s->add_note(IC_FORWARD "  This chat is " + std::to_string((int)(s->last_ctx / 1000)) +
                "k tokens, and every step re-reads all of it. A fresh session (Fresh button) carries a short handoff "
                "instead and will be much cheaper from here.");
  }
}

void App::draw_savings_card(Session* s, float w) {
  float ts = text_size();
  ImGui::PushID("save");
  bool warm = cache_warm(s);
  double frac = s->last_ctx > 0 ? s->last_ctx / context_window(s) : 0;
  ui::box_begin("savecard", w);
  float iw = ImGui::GetContentRegionAvail().x;
  ImGui::AlignTextToFramePadding();
  if (s->last_ctx > 0) {
    ui::dot(warm ? ok : warn, S(4));
    ImGui::SameLine();
    std::string cs = warm ? "Cache warm · " + util::fmt_duration(3600 - (util::now() - s->last_api)) : "Cache expired";
    ui::text(cs.c_str(), F.semi, ts * 0.88f, token_saver(s) ? text : faint);
    ui::info(warm ? "The prompt cache is warm, so the next message is cheap. It expires an hour after the last reply."
                  : ("Next message re-reads " + util::fmt_tokens(s->last_ctx) + " tokens at full price.").c_str());
    std::string pc = std::to_string((int)(frac * 100)) + "%";
    ImGui::SameLine();
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), ImGui::GetWindowContentRegionMax().x - ui::text_w(pc.c_str(), F.ui, ts * 0.8f)));
    ui::text(pc.c_str(), F.ui, ts * 0.8f, dim);
    if (ImGui::IsItemHovered()) ui::tooltip("Of the context window");
    ui::bar((float)std::min(100.0, frac * 100), usage_color(frac * 100), ImVec2(iw, S(5)));
    ImGui::Dummy(ImVec2(0, S(4)));
  } else {
    ui::text("Token saver", F.semi, ts * 0.88f, token_saver(s) ? text : faint);
  }
  float hw = (iw - S(6)) / 2;
  if (ui::button(IC_FORWARD "  Fresh chat", ImVec2(hw, 0), frac > 0.5 || !warm)) ask_fresh(s);
  if (ImGui::IsItemHovered()) ui::tooltip("Continue in a fresh session with a short handoff");
  ImGui::SameLine(0, S(6));
  if (ui::button(IC_COMPRESS "  Compact", ImVec2(hw, 0), false, s->alive && !s->busy)) compact_session(s);
  ui::box_end();
  ImGui::PopID();
  ui::box_gap();
}

bool App::has_rule(const char* key) {
  return util::read_file(util::home() + "/.claude/CLAUDE.md").value_or("").find(key) != std::string::npos;
}
void App::add_rule(const char* key, const std::string& line) {
  if (has_rule(key)) return;
  std::string p = util::home() + "/.claude/CLAUDE.md";
  std::string cur = util::read_file(p).value_or("");
  if (!cur.empty() && !cur.ends_with("\n")) cur += "\n";
  util::write_file(p, cur + line + "\n");
  acc.ensure_setup();
  toast("Added to your global CLAUDE.md (all accounts)", ok);
}

namespace {
struct ResearchCfg {
  std::string topic;
  int angles = 3, depth = 1, where = 0, output = 0;
  std::string model = "sonnet", effort = "medium";
  bool web = true, local = false;
  bool open = false;
} g_res;
}  // namespace

void App::open_research(const std::string& topic) {
  g_res.topic = topic;
  g_res.open = true;
}

void App::draw_research_modal() {
  if (g_res.open) {
    ImGui::OpenPopup("##research");
    g_res.open = false;
  }
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSize(ImVec2(S(760), 0));
  if (!ui::begin_dialog("##research", ImGuiWindowFlags_AlwaysAutoResize)) return;
  float ts = text_size();
  auto& R = g_res;
  ui::dialog_head(IC_SEARCH, ui::tint(5), "Research");
  ui::info("Parallel subagents each dig into one angle, then the results are combined with sources.");
  ImGui::Dummy(ImVec2(0, S(4)));
  if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
  ui::input_area("##topic", "What should be researched? e.g. the best way to store settings in a desktop app", &R.topic, ImVec2(-1, S(90)));
  auto row = [&](const char* l) {
    ImGui::AlignTextToFramePadding();
    ui::text(l, F.medium, ts * 0.88f);
    ImGui::SameLine(S(190));
  };
  row("Agents");
  ImGui::SetNextItemWidth(S(140));
  if (ImGui::InputInt("##ang", &R.angles)) R.angles = std::max(1, R.angles);
  ui::info("How many agents research at once, each from a different angle. No limit; more agents cover more ground but use more of your limit.");
  row("Depth");
  const char* dl[] = {"Quick", "Standard", "Deep"};
  ui::segmented("depth", &R.depth, dl, 3, S(420));
  row("Agent model");
  const char* ml[] = {"Haiku", "Sonnet", "Opus"};
  const char* mv[] = {"haiku", "sonnet", "opus"};
  int mi = R.model == "haiku" ? 0 : R.model == "opus" ? 2 : 1;
  if (ui::segmented("mdl", &mi, ml, 3, S(420))) R.model = mv[mi];
  row("Sources");
  ui::check("Web", &R.web);
  ImGui::SameLine();
  ui::check("This project's files", &R.local);
  row("Run in");
  const char* wl[] = {"New session (keeps this one lean)", "This session"};
  ui::segmented("where", &R.where, wl, 2, S(540));
  row("Result");
  const char* ol[] = {"In chat", "+ HTML report"};
  ui::segmented("out", &R.output, ol, 2, S(540));
  ImGui::Dummy(ImVec2(0, S(8)));
  bool go = ui::button(IC_SEARCH "  Start research", ImVec2(S(220), 0), true, !util::trim(R.topic).empty());
  ImGui::SameLine();
  if (ui::ghost_button("Cancel") || ui::esc()) ImGui::CloseCurrentPopup();
  if (go) {
    const char* depth[] = {"Quick pass: 3-5 good sources per angle, short findings.",
                           "Standard: read primary sources, cross-check claims, note disagreements.",
                           "Deep: exhaustive, follow references, compare many sources, quantify where possible."};
    std::string src;
    if (R.web) src += "the web (WebSearch, then read the actual pages)";
    if (R.local) src += std::string(src.empty() ? "" : ", ") + "this project's files";
    std::string p = "Research: " + util::trim(R.topic) + "\n\nUse " + std::to_string(R.angles) + " parallel " + R.model +
                    " subagents (Agent tool, model \"" + R.model + "\"), each covering a different angle you choose. " +
                    depth[R.depth] + " Sources: " + (src.empty() ? "the web" : src) +
                    ". Each subagent returns only a compact summary with its sources (no raw page dumps). Then combine "
                    "them: a short answer first, then details by theme, a table if comparing options, what sources "
                    "disagree on, and a Sources list of markdown links.";
    if (R.output == 1) p += " Finally write it as a self-contained, well-styled HTML report file in the project and tell me the path.";
    Session* s = cur();
    if (R.where == 0 || !s) {
      Session* n = new_session(s ? s->cwd : project, p, s ? s->account : acc.active, "sonnet", "low");
      n->title = "Research: " + util::ellipsize(util::trim(R.topic), 40);
    } else {
      if (!s->alive) start(s);
      s->send(p, s->busy ? "later" : "");
    }
    R.topic.clear();
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
}

namespace {
struct Overnight {
  std::string prompt, how;
  int when = 0, account = 0, hour = 23, effort = 3;
  bool open = false;
} g_night;
}  // namespace

void App::open_overnight() {
  g_night.open = true;
  g_night.account = acc.active;
  g_night.how = store.cfg.value("limit_how_away", std::string("here_fresh"));
  std::string e = cur() && cur()->cwd == project ? cur()->effort : project_defaults(project).value("effort", std::string("xhigh"));
  const char* ev[] = {"low", "medium", "high", "xhigh", "max"};
  for (int i = 0; i < 5; i++)
    if (e == ev[i]) g_night.effort = i;
}

void App::draw_overnight_modal() {
  if (g_night.open) {
    ImGui::OpenPopup("##night");
    g_night.open = false;
  }
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSize(ImVec2(S(720), 0));
  if (!ui::begin_dialog("##night", ImGuiWindowFlags_AlwaysAutoResize)) return;
  float ts = text_size();
  auto& N = g_night;
  ui::dialog_head(IC_MOON, ui::tint(9), "New background job");
  ui::info(("Runs on its own in " + std::string(util::tilde(project)) +
            " in Nonstop mode: it doesn't ask questions. "
            "Leave CCDesk open. Tip: ask it to keep a task list, run the build/tests as it goes, and commit at "
            "checkpoints.").c_str());
  ui::input_area("##np", "What should Claude do while you're away?", &N.prompt, ImVec2(-1, S(140)));
  const char* wl[] = {"Now", "When the limit resets", "At a time"};
  ui::segmented("when", &N.when, wl, 3, S(600));
  if (N.when == 1 && multi()) {
    ImGui::SetNextItemWidth(S(240));
    if (ImGui::BeginCombo("##acct", acc.list[std::clamp(N.account, 0, (int)acc.list.size() - 1)].name.c_str())) {
      for (int i = 0; i < (int)acc.list.size(); i++)
        if (ImGui::Selectable(acc.list[i].name.c_str(), i == N.account)) N.account = i;
      ImGui::EndCombo();
    }
  } else if (N.when == 2) {
    float hf = (float)N.hour;
    ImGui::SetNextItemWidth(S(240));
    if (sui::slider(&hf, 0, 23, true, (std::to_string(N.hour) + ":00").c_str())) N.hour = (int)std::lround(hf);
  }
  const char* el[] = {"Low", "Medium", "High", "Extra high", "Max"};
  const char* ev[] = {"low", "medium", "high", "xhigh", "max"};
  ui::text("Effort", F.medium, ts * 0.85f, dim);
  ui::segmented("jeff", &N.effort, el, 5, S(600));
  ui::text("At a usage limit", F.medium, ts * 0.85f, dim);
  std::string& how = N.how;
  limit_how_ui("job", how, nullptr, N.when == 1 ? N.account : -1, S(600));
  bool go = ui::button(IC_PLAY "  Schedule", ImVec2(S(200), 0), true, !util::trim(N.prompt).empty());
  ImGui::SameLine();
  if (ui::ghost_button("Cancel") || ui::esc()) ImGui::CloseCurrentPopup();
  if (go) {
    std::string p = util::trim(N.prompt) +
                    "\n\n(This runs unattended. Keep a task list, verify each step with the build/tests, commit at "
                    "good checkpoints, and don't ask questions; make sensible choices and note them.)";
    if (N.when == 0) {
      int a = account_free_at(acc.active) <= util::now() + 5 ? acc.active : soonest_account(nullptr, nullptr);
      Session* s = new_session(project, p, a, "", ev[N.effort]);
      store.session_meta(s->id).auto_continue = "on";
      set_nonstop(s, true);
      store.session_meta(s->id).limit_how = how;
      s->title = "Unattended: " + util::ellipsize(util::trim(N.prompt), 40);
    } else {
      json& S2 = store.cfg["schedules"];
      if (!S2.is_array()) S2 = json::array();
      json j = {{"prompt", p}, {"project", project}, {"enabled", true}, {"auto_continue", true}, {"nonstop", true}, {"limit_how", how}, {"effort", ev[N.effort]}, {"account", N.account}};
      if (N.when == 1) j["kind"] = "reset";
      else {
        time_t t = (time_t)util::now();
        struct tm lt;
        localtime_r(&t, &lt);
        lt.tm_hour = N.hour;
        lt.tm_min = 0;
        lt.tm_sec = 0;
        double at = (double)mktime(&lt);
        if (at < util::now()) at += 86400;
        j["kind"] = "once";
        j["at"] = at;
      }
      S2.push_back(j);
      toast("Scheduled. See Prompt library → Scheduled.", ok);
    }
    save_config();
    N.prompt.clear();
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
}

void App::draw_commands_menu(Session* s) {
  if (!ImGui::BeginPopup("##cmds")) return;
  float ts = text_size();
  auto app_cmd = [&](const char* c) { run_app_command(s, c); };
  auto cli = [&](const char* c) {
    if (!s->alive) start(s);
    s->send(c);
  };
  auto prefill = [&](const char* c) {
    composers[s].text = c;
    composers[s].focus = true;
  };
  struct It {
    const char* icon;
    const char* label;
    std::function<void()> fn;
    bool enabled;
  };
  auto group = [&](const char* title, std::vector<It> items) {
    ui::text(title, F.semi, ts * 0.8f, dim);
    for (auto& it : items) {
      if (ui::menu_item((std::string(it.icon) + "  " + it.label).c_str(), nullptr, false, it.enabled)) it.fn();
      if (!it.enabled && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        std::string l = it.label;
        std::string why = l == "Redo" ? "Nothing has been undone yet."
                          : l == "Release notes" || l == "PR review comments" || l.find("Doctor") != std::string::npos ||
                                    l.find("Security") != std::string::npos || l.find("/init") != std::string::npos
                              ? (s->busy ? "Claude is working. Wait for it to finish, or press Stop."
                                         : "Claude Code can't run this command in the mode CCDesk uses. Run it in a terminal: Info tab → Open in terminal.")
                          : s->busy ? "Claude is working. Wait for it to finish, or press Stop."
                          : !s->alive ? "This session isn't running. Send a message or press Reconnect."
                                      : "Not available right now.";
        ui::tooltip(why.c_str());
      }
    }
    ImGui::Separator();
  };
  bool idle = !s->busy;
  // a CLI command is offered only when this session's CLI lists it (some built-ins don't run in stream-json mode)
  auto has = [&](const char* name) {
    if (!s->init.contains("commands") || !s->init["commands"].is_array()) return true;
    for (auto& c : s->init["commands"])
      if (c.is_object() && c.value("name", std::string()) == name) return true;
    return false;
  };
  if (!tb_overflow.empty()) {
    ui::text("Toolbar", F.semi, ts * 0.8f, dim);
    for (auto& [lf, tip] : tb_overflow) {
      if (ui::menu_item(lf.c_str())) tb_click = lf;
      if (ImGui::IsItemHovered()) ui::tooltip(tip.c_str());
    }
    ImGui::Separator();
  }
  if (ImGui::BeginTable("##cg", 3, ImGuiTableFlags_SizingFixedFit)) {
    ImGui::TableNextColumn();
    std::vector<It> sess = {{IC_FORWARD, "Fresh session (handoff)", [&] { ask_fresh(s); }, true},
                      {IC_INBOX, "Compact context", [&] { compact_session(s); }, idle},
                      {IC_REDO, "Retry last message", [&] { app_cmd("/retry"); }, idle},
                      {IC_UNDO, "Undo file changes", [&] { app_cmd("/undo"); }, idle},
                      {IC_REDO, "Redo", [&] { app_cmd("/redo"); }, !s->redo_snap.empty()},
                      {IC_BRANCH, "Branch here", [&] { app_cmd("/branch"); }, true},
                      {IC_PENCIL, "Rename…", [&] { prefill("/rename "); }, true},
                      {IC_HISTORY, "Timeline…", [&] { open_timeline(); }, feat("ft_timeline")},
                      {IC_COLUMNS, split_on ? "Back to one chat" : "Show another chat beside this one", [&] {
                         if (split_on) split_on = false;
                         else
                           for (auto& sp : sessions)
                             if (sp.get() != s) split_a = s->id, split_b = sp->id, split_on = true;
                       }, split_on || sessions.size() > 1},
                      {IC_CLOUD, "Continue in the cloud…", [&] { open_cloud(s); }, true}};
    if (store.cfg.value("tb_fresh", true)) sess.erase(sess.begin());
    group("Session", sess);
    std::vector<It> share = {
                           {IC_BOOK, "Update docs", [&] { update_docs(s); }, true},
                           {IC_EXPORT, "Export HTML", [&] { export_session(s, true); }, feat("ft_export")},
                           {IC_FILE, "Export Markdown", [&] { export_session(s, false); }, feat("ft_export")}};
    if (store.cfg.value("tb_docs", true)) share.erase(share.begin());
    group("Save & share", share);
    ImGui::TableNextColumn();
    group("How Claude works", {{IC_BOLT, "Quick answer (next message)", [&] { s->msg_mode = 3; }, true},
                               {IC_QUESTION, "Ask me questions first", [&] { s->msg_mode = 1; }, true},
                               {IC_QUESTION, "Side question (doesn't interrupt)…", [&] { prefill("/btw "); }, true},
                               {IC_TARGET, "Goal (keep going until…)", [&] { open_goal(0); }, true},
                               {IC_REFRESH, "Loop (repeat a prompt)…", [&] { open_goal(1); }, true},
                               {IC_COLUMNS, "Try it several ways…", [&] { open_bestof(); }, feat("ft_bestof") && idle},
                               {IC_ROBOT, "Subagents…", [&] { show_swarm = true; }, true},
                               {IC_SAVE, "Wrap up now", [&] { wrap_up_now(s, "You asked to stop here."); }, s->alive},
                               {IC_WRENCH, "Build the plan (accept edits)", [&] {
                                  s->set_perm_mode("acceptEdits");
                                  s->send("Implement the plan we agreed on, step by step. After each step, build or run the relevant tests and fix "
                                          "what breaks. When done, list each step with done/skipped and anything left.");
                                }, idle && s->alive && feat("ft_phases")},
                               {IC_CHECK, "Check this session's work", [&] {
                                  s->send("Review the work done in this session. Run the build and tests, read the full diff, and check it against "
                                          "the plan: bugs, missed steps, edge cases, leftover debug code. List problems worst first, then fix the clear ones.");
                                }, idle && s->alive && feat("ft_phases")}});
    group("Jobs & checks", {{IC_SEARCH, "Research…", [&] { open_research(""); }, true},
                            {IC_PLAY, "New background job…", [&] { open_overnight(); }, true},
                            {IC_CHECK, "Review & test…", [&] { open_review(); }, true},
                            {IC_STETHOSCOPE, "Run check", [&] { run_check(s); }, true},
                            {IC_WARN, "Security review", [&] { cli("/security-review"); }, idle && has("security-review")}});
    ImGui::TableNextColumn();
    group("Project", {{IC_BOOK, "Memory & CLAUDE.md", [&] {
                         project = s->cwd;
                         store.cfg["projects_tab"] = 3;
                         view = View::Projects;
                       }, true},
                      {IC_CUBE, "3D models", [&] { view = View::Models; }, true},
                      {IC_MAGIC, "Write CLAUDE.md (/init)", [&] { cli("/init"); }, idle && has("init")},
                      {IC_GITHUB, "PR review comments", [&] { cli("/pr-comments"); }, idle && has("pr-comments")},
                      {IC_GITHUB, "Claude on GitHub (Actions)…", [&] { claude_in_terminal(s->cwd, s->account, "/install-github-app"); }, true},
                      {IC_TERMINAL, "Open in terminal", [&] { resume_in_terminal(s->cwd, s->id, s->account); }, true}});
    group("App", {{IC_GAUGE, "Usage & limits", [&] { view = View::Usage; }, true},
                  {IC_ROBOT, "Agents & presets", [&] { view = View::Agents; }, true},
                  {IC_TERMINAL, "Slash commands", [&] { view = View::Commands; }, true},
                  {IC_PUZZLE, "Plugins & MCP", [&] { view = View::Plugins; }, true},
                  {IC_GEAR, "Permissions & hooks", [&] { open_settings("permissions"); }, true},
                  {IC_STETHOSCOPE, "Doctor (/doctor)", [&] { cli("/doctor"); }, idle && has("doctor")},
                  {IC_LIST, "Release notes", [&] { cli("/release-notes"); }, idle && has("release-notes")}});
    static std::map<std::string, json> flags;
    auto& fl = flags[s->id];
    if (!fl.is_object()) fl = json::object();
    auto flag = [&](const char* key, json v) {
      fl[key] = v;
      if (!s->alive) start(s);
      s->request("apply_flag_settings", {{"settings", {{key, v}}}});
    };
    ui::text("This session", F.semi, ts * 0.8f, dim);
    bool think = fl.value("alwaysThinkingEnabled", true);
    if (ui::menu_item(IC_LIGHTBULB "  Extended thinking", nullptr, think)) flag("alwaysThinkingEnabled", !think);
    bool fast = fl.value("fastMode", false);
    if (ui::menu_item(IC_BOLT "  Fast mode (quicker replies)", nullptr, fast)) flag("fastMode", !fast);
    if (ui::begin_menu(IC_PENCIL "  Output style")) {
      std::vector<std::string> styles = {"default", "Explanatory", "Learning"};
      for (auto dir : {util::home() + "/.claude/output-styles", s->cwd + "/.claude/output-styles"})
        for (auto& f : util::list_dir(dir))
          if (util::ends_with(f, ".md")) styles.push_back(f.substr(0, f.size() - 3));
      std::string cur_style = fl.value("outputStyle", std::string("default"));
      for (auto& st : styles)
        if (ui::menu_item(st.c_str(), nullptr, st == cur_style)) flag("outputStyle", st);
      ui::end_menu();
    }
    ImGui::EndTable();
  }
  ImGui::EndPopup();
}

static std::map<std::string, int> g_autofix;

void App::reset_autofix(Session* s) { g_autofix[s->id] = 0; }

void App::auto_check_after_turn(Session* s) {
  json d = project_defaults(s->cwd);
  if (!d.value("auto_check", false)) return;
  int last_user = -1;
  for (int i = (int)s->items.size() - 1; i >= 0; i--)
    if (s->items[i].kind == ItemKind::User) {
      last_user = i;
      break;
    }
  bool edited = false;
  for (int i = std::max(0, last_user); i < (int)s->items.size(); i++)
    if (s->items[i].kind == ItemKind::Tool && s->items[i].tool >= 0) {
      auto& t = s->tools[s->items[i].tool];
      if (t.name == "Edit" || t.name == "Write" || t.name == "MultiEdit") edited = true;
    }
  if (!edited) return;
  std::string id = s->id;
  run_check(s, [this, id, d](bool passed) {
    Session* ss = find(id);
    if (!ss || passed || !d.value("auto_fix", false)) return;
    int& n = g_autofix[id];
    if (n >= store.cfg.value("autofix_rounds", 3)) {
      ss->add_note(IC_WARN "  Check still failing after automatic fix rounds; over to you.");
      return;
    }
    n++;
    std::string msg = "The project check failed after your changes. Fix these (automatic round " + std::to_string(n) + "):\n";
    for (auto& p : problems[ss->cwd])
      msg += "- " + (p.file.empty() ? "" : p.file + ":" + std::to_string(p.line) + ": ") + p.msg + "\n";
    ss->send(msg);
  });
}

void App::draw_system_check() {
  struct Dep {
    const char* exe;
    const char* what;
    const char* install;
  };
  static const std::vector<Dep> deps = plat::win ? std::vector<Dep>{
      {"git", "Git and the Bash that Claude's commands run in", "winget install Git.Git"},
      {"gh", "GitHub repos, PRs, CCDesk's own updates", "winget install GitHub.cli"},
      {"pdftoppm", "Reading PDFs as images", "winget install oschwartz10612.Poppler"},
      {"ffmpeg", "Video thumbnails", "winget install Gyan.FFmpeg"},
      {"npx", "Node-based MCP servers (Sculta, context7…)", "winget install OpenJS.NodeJS.LTS"},
      {"uv", "Python MCP servers (blender-mcp…)", "winget install astral-sh.uv"},
      {"python", "Python scripts and the preset hooks", "winget install Python.Python.3.13"},
      {"rg", "Fast search in files", "winget install BurntSushi.ripgrep.MSVC"},
  } : std::vector<Dep>{
      {"pdftoppm", "Reading PDFs as images", "package poppler or poppler-utils"},
      {"xclip", "Pasting images", "package xclip"},
      {"gh", "GitHub repos, PRs", "package gh or github-cli"},
      {"git", "Version control", "package git"},
      {"npx", "Node-based MCP servers (Sculta, context7…)", "Node.js"},
      {"uv", "Python MCP servers (blender-mcp…)", "curl -LsSf https://astral.sh/uv/install.sh | sh"},
      {"rg", "Fast search for Claude's Grep", "package ripgrep"},
  };
  std::vector<std::string> missing;
  static std::map<std::string, bool> found;
  static double at = 0;
  if (util::now() - at > 10) {
    at = util::now();
    for (auto& d : deps) found[d.exe] = !util::find_exe(d.exe).empty();
  }
  sui::group("Programs it uses", "CCDesk and Claude use these.");
  for (auto& d : deps) {
    bool have = found[d.exe];
    if (!have) missing.push_back(std::string(d.exe) + " (" + d.install + ")");
    sui::status(d.what, have ? std::string(IC_CHECK "  ") + d.exe : std::string(IC_TIMES "  ") + d.install, have ? ok : warn, (std::string("The program: ") + d.exe).c_str());
  }
  if (!missing.empty() && sui::action("Something is missing", IC_MAGIC "  Ask Claude to install it", nullptr, "install programs")) {
    std::string p = "Install these missing tools on this computer (find out which system it is and use the right package or install method; tell me "
                    "any command that needs root instead of failing silently):\n";
    for (auto& m : missing) p += "- " + m + "\n";
    new_session(util::home(), p);
  }
}

