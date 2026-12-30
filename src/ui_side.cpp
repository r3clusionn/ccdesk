#include <set>
#include <regex>
#include <filesystem>
#include <fstream>
#include <algorithm>
#include <cmath>

#include "app.h"
#include "imgui_stdlib.h"
#include "images.h"
#include "markdown.h"

using namespace theme;

// called every frame: stat once a second at most
static std::optional<std::string> read_cached(const std::string& path) {
  struct E { double mt = -1, statted = 0; std::optional<std::string> txt; };
  static std::map<std::string, E> m;
  if (m.size() > 64) m.clear();
  auto& e = m[path];
  if (util::now() - e.statted > 1) {
    e.statted = util::now();
    double mt = util::mtime(path);
    if (mt != e.mt) e.mt = mt, e.txt = util::read_file(path);
  }
  return e.txt;
}

namespace {
std::string jstr(const json& j, const char* k) {
  auto it = j.find(k);
  return (it != j.end() && it->is_string()) ? it->get<std::string>() : "";
}

ImU32 cat_color(const std::string& id, int i) {
  if (id == "messages") return accent;
  if (id == "system_prompt") return ui::tint(0);
  if (id == "system_tools") return ui::tint(2);
  if (id == "skills") return ui::tint(6);
  if (id == "mcp_tools" || id == "mcp_instructions") return ui::tint(3);
  if (id == "memory" || id.find("memory") != std::string::npos) return ui::tint(4);
  static const int other[] = {5, 8, 9};
  return ui::tint(other[i % 3]);
}

void stat_row(const char* label, const std::string& value, ImU32 vc = 0) {
  float ts = text_size();
  float x0 = ImGui::GetCursorPosX(), avail = ImGui::GetContentRegionAvail().x;
  ImGui::PushFont(F.ui, ts * 0.85f);
  ImGui::PushStyleColor(ImGuiCol_Text, dim);
  ImGui::TextUnformatted(label);
  ImGui::PopStyleColor();
  float vw = ImGui::CalcTextSize(value.c_str()).x;
  ImGui::SameLine(0, 0);
  ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX() + S(8), x0 + avail - vw));
  ImGui::PushStyleColor(ImGuiCol_Text, vc ? vc : text);
  ImGui::TextUnformatted(value.c_str());
  ImGui::PopStyleColor();
  ImGui::PopFont();
}

void limit_block(const char* label, double pct, double reset) {
  float ts = text_size();
  float x0 = ImGui::GetCursorPosX(), avail = ImGui::GetContentRegionAvail().x;
  ui::text(label, F.medium, ts * 0.85f, dim);
  std::string v = pct >= 0 ? std::to_string((int)std::round(pct)) + "%" : "–";
  float vw = ui::text_w(v.c_str(), F.semi, ts * 0.85f);
  ImGui::SameLine(0, 0);
  ImGui::SetCursorPosX(x0 + avail - vw);
  ui::text(v.c_str(), F.semi, ts * 0.85f, usage_color(pct));
  ui::bar((float)std::max(0.0, pct), usage_color(pct), ImVec2(-1, S(6)));
  if (reset > util::now()) ui::text(("Resets " + util::fmt_date(reset, "%a %H:%M") + ", " + util::fmt_until(reset)).c_str(), F.ui, ts * 0.75f, faint);
  ImGui::Dummy(ImVec2(0, S(4)));
}

}  // namespace

static void cost_box(App& app, Session* s, float W) {
  float ts = text_size();
  static double looked = 0;
  if (util::now() - looked > 10) looked = util::now(), app.store.tokens.poke();
  std::map<std::string, TokCount> models;
  bool have = app.store.tokens.chat(s->id, models);
  TokCount c;
  for (auto& [m, n] : models) c.add(n);
  bool own = have && (c.total() > 0 || s->tok.cost <= 0);
  if (!own) c.input = s->tok.input, c.output = s->tok.output, c.cache_read = s->tok.cache_read, c.cache_write = s->tok.cache_write;
  double cost = own ? c.cost() : s->tok.cost;
  bool unknown = !have && cost <= 0 && c.total() > 0;
  ui::box_begin("tok", W);
  float w = ImGui::GetContentRegionAvail().x;
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, S(2)));
  std::string tip = "What this chat's tokens would cost at Anthropic's API prices, with its subagents. Your plan doesn't bill you for this: it's an estimate, like /usage in Claude Code.";
  if (c.unpriced > 0) tip += "\n" + util::fmt_tokens(c.unpriced) + " tokens are not in it: no price known for their model.";
  ui::box_title(IC_DOLLAR, ui::tint(3), "Estimated API cost", (util::fmt_tokens(c.total()) + " tokens").c_str(), 0, tip.c_str());
  ui::text(unknown ? "Counting…" : util::fmt_money(cost).c_str(), F.bold, ts * (unknown ? 1.1f : 1.9f), unknown ? dim : text);
  struct P {
    const char* name;
    double tok, usd;
    int tint;
    const char* tip;
  } parts[] = {{"You and your files", c.input, c.c_input, 0, nullptr},
               {"Written by Claude", c.output, c.c_output, 1, nullptr},
               {"Read from the cache", c.cache_read, c.c_read, 3, "Every message sends the whole chat again. What was sent before comes from the cache, for a tenth of the normal price or less."},
               {"Saved to the cache", c.cache_write, c.c_write, 2, "New text is kept for up to an hour, so the next message can read it cheaply."}};
  if (cost > 0 && have) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    float bh = S(8), x = p.x;
    auto* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(p, ImVec2(p.x + w, p.y + bh), true);
    for (auto& q : parts) {
      float pw = (float)(q.usd / cost) * w;
      if (pw >= 1) dl->AddRectFilled(ImVec2(x, p.y), ImVec2(x + std::max(S(1), pw - S(2)), p.y + bh), ui::tint(q.tint), S(3));
      x += pw;
    }
    dl->PopClipRect();
    ImGui::Dummy(ImVec2(w, bh + S(4)));
  }
  float vw = 0;
  for (auto& q : parts) vw = std::max(vw, ui::text_w(util::fmt_money(q.usd).c_str(), F.medium, ts * 0.84f));
  if (models.size() > 1)
    for (auto& [m, n] : models) vw = std::max(vw, ui::text_w(n.cost() > 0 ? util::fmt_money(n.cost()).c_str() : "no price", F.medium, ts * 0.84f));
  for (auto& q : parts)
    if (have) ui::fact("", ui::tint(q.tint), q.name, util::fmt_money(q.usd), 0, q.tip, util::fmt_tokens(q.tok), vw);
    else ui::fact("", ui::tint(q.tint), q.name, util::fmt_tokens(q.tok), 0, q.tip);
  if (c.c_web > 0) ui::fact("", ui::tint(5), "Web searches", util::fmt_money(c.c_web));
  if (models.size() > 1) {
    ImGui::Dummy(ImVec2(0, S(3)));
    std::vector<std::pair<std::string, TokCount>> ms(models.begin(), models.end());
    std::sort(ms.begin(), ms.end(), [](auto& a, auto& b) { return a.second.cost() > b.second.cost(); });
    for (auto& [m, n] : ms)
      ui::fact(IC_ROBOT, dim, util::model_label(m).c_str(), n.cost() > 0 ? util::fmt_money(n.cost()) : "no price", n.cost() > 0 ? 0 : faint, nullptr, util::fmt_tokens(n.total()), vw);
  }
  ImGui::PopStyleVar();
  ui::box_end();
}

static void context_tab(App& app, Session* s) {
  float ts = text_size();
  float W = ImGui::GetContentRegionAvail().x, w = W;
  auto gap = [] { ui::box_gap(); };
  app.draw_savings_card(s, W);
  const json& c = s->context;
  ui::box_begin("ctx", W);
  w = ImGui::GetContentRegionAvail().x;
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, S(3)));
  if (!c.is_object() || !c.contains("categories")) {
    ui::box_title(IC_BRAIN, ui::tint(0), "Context", s->alive ? "measuring" : "not running", 0,
                  s->alive ? "What Claude can hold at once: your messages, its answers, files it read and its own instructions" : "Send a message to see what fills the context.");
    if (s->alive && ui::button(IC_REFRESH "  Refresh", ImVec2(w, 0))) s->refresh_context();
  } else {
    double pct = c.value("percentage", 0.0), used = c.value("totalTokens", 0.0), maxt = c.value("maxTokens", 0.0);
    ui::box_title(IC_BRAIN, ui::tint(0), "Context", (util::fmt_tokens(used) + " of " + util::fmt_tokens(maxt)).c_str(), 0, "What Claude can hold at once: your messages, its answers, files it read and its own instructions");
    ui::text((std::to_string((int)pct) + "%").c_str(), F.bold, ts * 1.9f, pct > 80 ? warn : text);
    ImVec2 p = ImGui::GetCursorScreenPos();
    float bh = S(10);
    auto* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + bh), alpha(text, 0.08f), S(5));
    float x = p.x;
    int i = 0;
    double total = maxt > 0 ? maxt : 1;
    for (auto& cat : c["categories"]) {
      std::string kind = jstr(cat, "kind");
      if (kind != "used" && kind != "buffer") continue;
      double t = cat.value("tokens", 0.0);
      float cw = (float)(t / total) * w;
      ImU32 col = kind == "buffer" ? alpha(text, 0.16f) : cat_color(jstr(cat, "id"), i++);
      if (cw > 0.5f) dl->AddRectFilled(ImVec2(x, p.y), ImVec2(std::min(x + cw, p.x + w), p.y + bh), col, S(5), x <= p.x + 1 ? ImDrawFlags_RoundCornersLeft : ImDrawFlags_RoundCornersNone);
      x += cw;
    }
    ImGui::Dummy(ImVec2(w, bh + S(5)));
    i = 0;
    for (auto& cat : c["categories"]) {
      std::string kind = jstr(cat, "kind");
      double t = cat.value("tokens", 0.0);
      if (t <= 0) continue;
      ImU32 col = kind == "used" ? cat_color(jstr(cat, "id"), i++) : kind == "buffer" ? alpha(text, 0.3f) : faint;
      ImVec2 q = ImGui::GetCursorScreenPos();
      float cy = q.y + ts * 0.6f;
      ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(q.x, cy - S(4.5f)), ImVec2(q.x + S(9), cy + S(4.5f)), col, S(3));
      std::string v = util::fmt_tokens(t), name = jstr(cat, "name");
      if (kind == "deferred") name += ", loaded when needed";
      float vw = ui::text_w(v.c_str(), F.medium, ts * 0.82f);
      ui::dtext(dl, ImVec2(q.x + S(17), cy), name.c_str(), F.ui, ts * 0.82f, kind == "used" ? mix(text, dim, 0.4f) : faint, w - vw - S(25));
      ui::dtext(dl, ImVec2(q.x + w - vw, cy), v.c_str(), F.medium, ts * 0.82f, kind == "used" ? text : faint);
      ImGui::Dummy(ImVec2(w, ts * 1.2f));
    }
  }
  ImGui::PopStyleVar();
  ui::box_end();
  gap();

  cost_box(app, s, W);
  gap();

  auto& a = app.acc.list[std::clamp(s->account, 0, (int)app.acc.list.size() - 1)];
  ui::box_begin("acct", W);
  ImVec2 ap = ImGui::GetCursorScreenPos();
  ui::box_title(a.picture.empty() ? IC_USER : "", account_color(a.color), a.name.c_str(), "limits");
  if (float t = text_size() * 1.25f; !a.picture.empty()) ui::account_tile(ImGui::GetWindowDrawList(), ImVec2(ap.x - S(2), ap.y + (text_size() * 1.5f - t) * 0.5f), t, a);
  limit_block("5 hours", a.usage.five, a.usage.five_reset);
  limit_block("Week", a.usage.week, a.usage.week_reset);
  ui::box_end();
  gap();

  for (int i = (int)s->items.size() - 1; i >= 0; i--) {
    auto& it = s->items[i];
    if (it.kind != ItemKind::Side) continue;
    ui::box_begin("side", W);
    ui::box_title(IC_COMMENTS, ui::tint(2), it.label.c_str(), util::fmt_clock(it.ts).c_str());
    if (it.streaming) ui::spinner(S(7), ui::tint(2));
    else {
      static std::map<std::pair<const Session*, int>, std::shared_ptr<void>> caches;
      md::render(it.text, it.version + i * 1000, caches[{s, i}], ImGui::GetContentRegionAvail().x, md::Opts{ts * 0.88f, 0, true});
    }
    ui::box_end();
    gap();
    break;
  }
  if (ui::button(IC_COMMENTS "  Status report", ImVec2(W, 0), false, s->alive)) app.progress_report(s);
}

struct AgentStep {
  std::string title, body;
  bool tool = false, err = false, running = false;
};
std::string tool_line(const std::string& name, const json& in) {
  std::string d = name;
  std::string fp = jstr(in, "file_path"), cmd = jstr(in, "command"), pat = jstr(in, "pattern"), desc = jstr(in, "description");
  if (!desc.empty() && name == "Bash") d += "  " + util::first_line(desc, 80);
  else if (!fp.empty()) d += "  " + util::tilde(fp);
  else if (!cmd.empty()) d += "  " + util::first_line(cmd, 80);
  else if (!pat.empty()) d += "  " + pat;
  return d;
}
// subagents/agent-<id>.jsonl, found by its id or its .meta.json
static std::string g_sub_dir;
static std::string agent_log_path(const ToolCall& t) {
  static std::map<std::string, std::string> known;
  if (auto k = known.find(t.id); k != known.end()) return k->second;
  if (g_sub_dir.empty()) return "";
  if (size_t p = t.result.rfind("agentId: "); p != std::string::npos) {
    size_t a = p + 9, e = a;
    while (e < t.result.size() && isalnum((unsigned char)t.result[e])) e++;
    if (std::string f = g_sub_dir + "/agent-" + t.result.substr(a, e - a) + ".jsonl"; e > a && util::exists(f)) return known[t.id] = f;
  }
  static std::map<std::string, std::pair<double, std::map<std::string, std::string>>> idx;
  auto& e = idx[g_sub_dir];
  auto hit = e.second.find(t.id);
  if (hit != e.second.end()) return hit->second;
  if (util::now() - e.first < 3) return "";
  e.first = util::now();
  std::error_code ec;
  for (auto it = std::filesystem::directory_iterator(g_sub_dir, ec); !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
    std::string f = it->path().generic_string();
    if (!util::ends_with(f, ".meta.json")) continue;
    json mj = util::read_json(f).value_or(json::object());
    std::string tu = mj.is_object() ? mj.value("toolUseId", std::string()) : "";
    if (!tu.empty()) e.second[tu] = f.substr(0, f.size() - 10) + ".jsonl";
  }
  hit = e.second.find(t.id);
  return hit != e.second.end() ? hit->second : "";
}
static bool in_background(const ToolCall& t) {
  return t.result.starts_with("Async agent launched");
}
static std::vector<AgentStep>& agent_steps(Session* s, const ToolCall& t) {
  struct Cache {
    std::vector<AgentStep> v;
    double t = 0;
    size_t nchild = (size_t)-1;
    std::string log;
    std::streamoff read = 0;
    std::map<std::string, size_t> by_id;
  };
  static std::map<std::string, Cache> cache;
  Cache& c = cache[s->id + t.id];
  std::string log = agent_log_path(t);
  if (!log.empty()) {
    if (c.log == log && util::now() - c.t < 0.5) return c.v;
    c.t = util::now();
    std::streamoff sz = util::fsize(log);
    if (c.log != log || sz < c.read) c.log = log, c.read = 0, c.v.clear(), c.by_id.clear();
    if (sz <= c.read) return c.v;
    std::ifstream in(log, std::ios::binary);
    std::string add((size_t)(sz - c.read), 0);
    in.seekg(c.read);
    in.read(add.data(), (std::streamsize)add.size());
    add.resize((size_t)std::max<std::streamsize>(0, in.gcount()));
    size_t whole = add.rfind('\n');
    if (whole == std::string::npos) return c.v;  // the line is still being written
    add.resize(whole + 1), c.read += (std::streamoff)add.size();
    auto& by_id = c.by_id;
    for (auto& line : util::split(add, '\n')) {
      json j = json::parse(line, nullptr, false);
      if (!j.is_object() || !j.contains("message")) continue;
      json& msg = j["message"];
      if (!msg.is_object() || !msg.contains("content") || !msg["content"].is_array()) continue;
      for (auto& b : msg["content"]) {
        std::string ty = jstr(b, "type");
        if (ty == "text" && jstr(msg, "role") == "assistant" && !jstr(b, "text").empty())
          c.v.push_back({"", jstr(b, "text"), false, false, false});
        else if (ty == "tool_use") {
          if (by_id.count(jstr(b, "id"))) continue;  // the same call can be logged more than once
          by_id[jstr(b, "id")] = c.v.size();
          json in = b.value("input", json::object());
          util::native_paths(in);
          c.v.push_back({tool_line(jstr(b, "name"), in), "", true, false, true});
        } else if (ty == "tool_result") {
          auto it = by_id.find(jstr(b, "tool_use_id"));
          if (it == by_id.end()) continue;
          auto& st = c.v[it->second];
          st.running = false, st.err = b.value("is_error", false);
          if (b["content"].is_string()) st.body = b["content"].get<std::string>();
          else if (b["content"].is_array())
            for (auto& x : b["content"])
              if (jstr(x, "type") == "text") st.body += jstr(x, "text");
        }
      }
    }
    return c.v;
  }
  if (c.nchild == t.children.size() && t.has_result) return c.v;
  c.nchild = t.children.size();
  c.v.clear();
  for (int ci : t.children) {
    if (ci < 0 || ci >= (int)s->items.size()) continue;
    auto& it = s->items[ci];
    if (it.kind == ItemKind::Tool && it.tool >= 0) {
      auto& ct = s->tools[it.tool];
      c.v.push_back({tool_line(ct.name, ct.input), ct.result, true, ct.is_error, !ct.has_result});
    } else if (it.shown() == ItemKind::Text && !it.text.empty()) {
      c.v.push_back({"", it.text, false, false, false});
    }
  }
  return c.v;
}
static void draw_steps(std::vector<AgentStep>& v, size_t from, float ts, const std::string& id) {
  for (size_t k = from; k < v.size(); k++) {
    auto& st = v[k];
    ImGui::PushID((int)k);
    if (st.tool) {
      std::string lb = std::string(st.running ? IC_SPINNER "  " : st.err ? IC_TIMES "  " : IC_CHECK "  ") + st.title;
      ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(st.err ? bad : dim));
      bool open = ImGui::TreeNodeEx((lb + "###" + id).c_str(), ImGuiTreeNodeFlags_SpanAvailWidth | (st.body.empty() ? ImGuiTreeNodeFlags_Leaf : 0));
      ImGui::PopStyleColor();
      if (open) {
        if (!st.body.empty()) {
          ImGui::PushFont(F.mono, ts * 0.75f);
          ImGui::PushTextWrapPos(0);
          ImGui::TextUnformatted(st.body.size() > 20000 ? (st.body.substr(0, 20000) + "\n…").c_str() : st.body.c_str());
          ImGui::PopTextWrapPos();
          ImGui::PopFont();
        }
        ImGui::TreePop();
      }
    } else {
      ImGui::PushTextWrapPos(0);
      ui::text(st.body.c_str(), F.ui, ts * 0.85f, text);
      ImGui::PopTextWrapPos();
      ImGui::Dummy(ImVec2(0, S(2)));
    }
    ImGui::PopID();
  }
}
static bool agent_running(Session* s, const ToolCall& t);
static std::string g_watch_session, g_watch_tool;

void App::draw_agent_watch() {
  if (g_watch_tool.empty()) return;
  Session* s = nullptr;
  for (auto& up : sessions)
    if (up->id == g_watch_session) s = up.get();
  ToolCall* t = nullptr;
  if (s)
    for (auto& x : s->tools)
      if (x.id == g_watch_tool) t = &x;
  if (!t) {
    g_watch_tool.clear();
    return;
  }
  float ts = text_size();
  {
    std::string tp = store.transcript_path(s->cwd, s->id);
    g_sub_dir = util::ends_with(tp, ".jsonl") ? tp.substr(0, tp.size() - 6) + "/subagents" : "";
  }
  ImGuiIO& io = ImGui::GetIO();
  ImGui::SetNextWindowSize(ImVec2(io.DisplaySize.x * 0.6f, io.DisplaySize.y * 0.8f), ImGuiCond_Appearing);
  ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  bool open = true;
  std::string title = jstr(t->input, "description") + "###agentwatch";
  if (ImGui::Begin(title.c_str(), &open, ImGuiWindowFlags_NoCollapse)) {
    auto& v = agent_steps(s, *t);
    bool bg = in_background(*t), running = agent_running(s, *t);
    ui::text((std::to_string(v.size()) + " steps").c_str(), F.ui, ts * 0.8f, faint);
    ImGui::Separator();
    ImGui::BeginChild("##steps");
    ui::vscroll_only();
    if (v.empty()) ui::text(running ? "It has just started." : "Nothing was saved of this agent.", F.ui, ts * 0.85f, faint);
    bool at_end = ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - S(30);
    draw_steps(v, 0, ts, "w");
    if (t->has_result && !bg && !t->result.empty()) {
      ImGui::Separator();
      ui::text("Report", F.semi, ts * 0.85f, faint);
      ImGui::PushTextWrapPos(0);
      ui::text(t->result.c_str(), F.ui, ts * 0.85f);
      ImGui::PopTextWrapPos();
    }
    if (at_end && running && !ui::wheel_up()) ImGui::SetScrollHereY(1.0f);
    ImGui::EndChild();
  }
  ImGui::End();
  if (!open) g_watch_tool.clear();
}

static const BgTask* agent_task(Session* s, const ToolCall& t) {
  for (auto& [id, task] : s->tasks)
    if (task.tool == t.id || (t.result.size() < 4000 && t.result.find("agentId: " + id) != std::string::npos)) return &task;
  return nullptr;
}
static bool agent_running(Session* s, const ToolCall& t) {
  if (!s->alive) return false;
  if (auto* task = agent_task(s, t)) return task->running();
  return !t.has_result && s->busy;
}

struct Owner {
  std::string type, what, card;
};
static std::string agent_type(const ToolCall& t, const BgTask* task) {
  std::string a = jstr(t.input, "subagent_type");
  return !a.empty() ? a : task && !task->agent.empty() ? task->agent : "general-purpose";
}
static Owner owner_by_call(Session* s, const std::string& call) {
  for (auto& t : s->tools)
    if (t.id == call && !call.empty()) return {agent_type(t, agent_task(s, t)), jstr(t.input, "description"), t.id};
  return {};
}
static Owner task_owner(Session* s, const BgTask& task) {
  if (auto p = s->tasks.find(task.parent); !task.parent.empty() && p != s->tasks.end()) {
    if (Owner o = owner_by_call(s, p->second.tool); !o.type.empty()) return o;
    return {p->second.agent.empty() ? "a subagent" : p->second.agent, p->second.description, ""};
  }
  for (auto& t : s->tools)
    if (!task.tool.empty() && t.id == task.tool && !t.parent.empty())
      if (Owner o = owner_by_call(s, t.parent); !o.type.empty()) return o;
  return {task.by_agent ? "a subagent" : "", "", ""};
}

static void agents_tab(App& app, Session* s) {
  float ts = text_size();
  {
    std::string tp = app.store.transcript_path(s->cwd, s->id);
    g_sub_dir = util::ends_with(tp, ".jsonl") ? tp.substr(0, tp.size() - 6) + "/subagents" : "";
  }
  const float W = ImGui::GetContentRegionAvail().x;
  int n = 0;
  auto stop_button = [&](const std::string& tid) {
    ImGui::PushID(tid.c_str());
    if (ui::ghost_button(IC_STOP "  Stop this task"))
      s->request("stop_task", {{"task_id", tid}}, [&app](const json&, const std::string& e) {
        if (!e.empty()) app.toast("Couldn't stop it: " + util::ellipsize(e, 80), warn);
      });
    ImGui::PopID();
  };
  auto job_head = [&](const std::string& title, const std::string& sub, bool running, const char* icon, ImU32 col, bool watch) {
    float iw = ImGui::GetContentRegionAvail().x, t = S(32), bw = watch ? ui::text_w("Watch", F.medium, ts * 0.82f) + S(18) : 0;
    ImVec2 p = ImGui::GetCursorScreenPos();
    auto* dl = ImGui::GetWindowDrawList();
    if (running) ui::busy_tile(dl, p, t, col);
    else ui::tile_at(dl, p, t, icon, col);
    float room = iw - t - S(10) - (watch ? bw + S(8) : 0), cy = p.y + t * 0.5f, x = p.x + t + S(10);
    ui::dtext(dl, ImVec2(x, cy - ts * 0.56f), title.c_str(), F.semi, ts * 0.88f, text, room);
    ui::dtext(dl, ImVec2(x, cy + ts * 0.6f), sub.c_str(), F.ui, ts * 0.77f, running ? dim : faint, room);
    ImGui::Dummy(ImVec2(std::max(1.0f, iw - bw - S(8)), t));
    if (ImGui::IsItemHovered()) ui::tooltip((title + "\n" + sub).c_str());
    if (!watch) return false;
    ImVec2 back = ImGui::GetCursorScreenPos();
    float bh = ts * 0.82f + S(10);
    ImGui::SetCursorScreenPos(ImVec2(p.x + iw - bw, cy - bh * 0.5f));
    ImGui::PushFont(F.medium, ts * 0.82f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(S(4), S(4)));
    bool r = ImGui::Button("Watch", ImVec2(bw, bh));
    ImGui::PopStyleVar();
    ImGui::PopFont();
    ImGui::SetCursorScreenPos(back);
    ImGui::Dummy(ImVec2(0, 0));
    return r;
  };
  auto owner_line = [&](const Owner& o) {
    ui::text("Started by", F.ui, ts * 0.78f, faint);
    ImGui::SameLine(0, S(5));
    ui::text(o.type.empty() ? IC_COMMENT " main chat" : (IC_ROBOT " " + o.type).c_str(), F.semi, ts * 0.82f, o.type.empty() ? dim : accent);
    if (!o.card.empty()) {
      if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand), ui::tooltip("Click to watch this agent");
      if (ImGui::IsItemClicked()) g_watch_session = s->id, g_watch_tool = o.card;
    }
    if (o.what.empty()) return;
    ImGui::PushTextWrapPos(0);
    ui::text(("for \"" + util::ellipsize(o.what, 80) + "\"").c_str(), F.ui, ts * 0.78f, faint);
    ImGui::PopTextWrapPos();
  };
  std::set<std::string> shown;
  auto agent_card = [&](int ti, const BgTask* task, bool running) {
    auto& t = s->tools[ti];
    n++;
    ImGui::PushID(ti);
    ui::box_begin("ag", W);
    auto& v = agent_steps(s, t);
    bool bg = in_background(t);
    std::string who = agent_type(t, task);
    int tools = 0;
    for (auto& st : v) tools += st.tool;
    double dur = (running ? util::now() : t.t_end) - t.t_start;
    ImU32 col = running ? ui::tint_for(who) : t.is_error ? bad : ok;
    if (job_head(jstr(t.input, "description"), who + ", " + std::to_string(tools) + (tools == 1 ? " step" : " steps") + (dur >= 1 && dur < 1e6 ? ", " + util::fmt_duration(dur) : "") + (bg ? ", in the background" : ""),
                 running, running ? IC_ROBOT : t.is_error ? IC_TIMES : IC_CHECK, col, true))
      g_watch_session = s->id, g_watch_tool = t.id;
    if (!t.parent.empty()) owner_line(owner_by_call(s, t.parent));
    draw_steps(v, v.size() > 4 ? v.size() - 4 : 0, ts * 0.95f, "c");
    if (running && task) stop_button(task->id);
    ui::box_end();
    ImGui::Dummy(ImVec2(0, S(4)));
    ImGui::PopID();
  };
  auto task_card = [&](const std::string& id, const BgTask& task, bool running) {
    n++;
    ui::box_begin(id.c_str(), W);
    std::string kind = task.kind == "local_bash" ? "Command" : task.kind == "local_agent" ? "Agent" : task.kind.empty() ? "Background task" : util::replace_all(task.kind, "_", " ");
    double dur = (running ? util::now() : task.ts) - task.t0;
    bool failed = task.status == "failed" || task.status == "killed";
    job_head(task.description.empty() ? kind : task.description, kind + ", " + task.status + (task.t0 > 0 && dur >= 1 ? ", " + util::fmt_duration(dur) : ""), running,
             failed ? IC_TIMES : task.kind == "local_bash" ? IC_TERMINAL : IC_TASKS, running ? accent : failed ? bad : dim, false);
    owner_line(task_owner(s, task));
    if (running) stop_button(id);
    ui::box_end();
    ImGui::Dummy(ImVec2(0, S(4)));
  };
  struct Card { int tool; const BgTask* task; bool running; };
  std::vector<Card> cards;
  for (int ti = (int)s->tools.size() - 1; ti >= 0; ti--)
    if (auto& t = s->tools[ti]; t.name == "Task" || t.name == "Agent") {
      auto* task = agent_task(s, t);
      if (task) shown.insert(task->id);
      cards.push_back({ti, task, agent_running(s, t)});
    }
  for (auto& [id, task] : s->tasks)
    if (!shown.count(id)) cards.push_back({-1, &task, s->alive && task.running()});
  std::stable_partition(cards.begin(), cards.end(), [](const Card& c) { return c.running; });
  for (auto& c : cards) c.tool >= 0 ? agent_card(c.tool, c.task, c.running) : task_card(c.task->id, *c.task, c.running);
  if (n == 0) {
    ui::empty(IC_ROBOT, "No agents yet", "When Claude hands work to a helper, you can follow every step it takes here.", ui::tint(4));
  }
  ImGui::Dummy(ImVec2(0, S(4)));
  if (s->init.contains("agents") && s->init["agents"].is_array()) {
    ui::box_begin("avail", W);
    ui::box_title(IC_ROBOT, ui::tint(4), "Your agents", "", 0, "Claude picks these on its own when a task fits. Click one to ask for it in your next message");
    float w = ImGui::GetContentRegionAvail().x;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, S(2)));
    for (auto& a : s->init["agents"]) {
      std::string nm = jstr(a, "name"), ds = jstr(a, "description");
      if (ui::row(nm.c_str(), nm.c_str(), {.icon = IC_ROBOT, .col = ui::tint_for(nm), .sub = ds.c_str(), .w = w, .h = S(40)})) {
        auto& c = app.composers[s];
        c.text = "@agent-" + nm + " " + c.text;
        c.focus = true;
      }
      if (ImGui::IsItemHovered()) ui::tooltip(("Click to use it in your next message.\n\n" + util::ellipsize(ds, 400)).c_str());
    }
    ImGui::PopStyleVar();
    if (ui::button(IC_PENCIL "  Manage agents", ImVec2(w, 0))) app.view = View::Agents;
    ui::box_end();
  }
}

static void artifacts_tab(App& app, Session* s) {
  float ts = text_size();
  float w = ImGui::GetContentRegionAvail().x;
  static std::map<const Session*, int> sel;
  int& cur = sel[s];
  auto pages = app.project_pages(s->cwd);
  auto models = app.project_models(s->cwd);
  pages.insert(pages.end(), models.begin(), models.end());
  if (!pages.empty()) {
    ui::box_begin("pages", w);
    if (ui::fold("pp", "In this project", (int)pages.size(), s->artifacts.empty(), 0, ImGui::GetContentRegionAvail().x)) {
      ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, S(1)));
      for (auto& p : pages) {
        ImGui::PushID(p.c_str());
        std::string l = util::lower(p), rel = p.rfind(s->cwd + "/", 0) == 0 ? util::dirname(p.substr(s->cwd.size() + 1)) : util::tilde(util::dirname(p));
        bool pdf = util::ends_with(l, ".pdf"), svg = util::ends_with(l, ".svg"), mdl = app.is_model_file(p);
        if (rel == ".") rel.clear();
        if (ui::row("p", util::basename(p).c_str(), {.icon = mdl ? IC_CUBE : pdf ? IC_FILE_PDF : svg ? IC_IMAGE : IC_GLOBE, .col = mdl ? ui::tint(8) : pdf ? ui::tint(7) : svg ? ui::tint(2) : ui::tint(5), .sub = rel.c_str(), .h = rel.empty() ? ts * 2.0f : S(38)})) {
          if (mdl) app.open_model_page(p);
          s->add_file_artifact(p, mdl ? "model" : pdf ? "pdf" : svg ? "svg" : "html", -1);
          for (int k = 0; k < (int)s->artifacts.size(); k++)
            if (s->artifacts[k].path == p) cur = k;
        }
        if (ImGui::IsItemHovered()) ui::tooltip((util::tilde(p) + (mdl ? "\nClick to open it in 3D models" : "\nClick to preview, double-click the entry to open")).c_str());
        ImGui::PopID();
      }
      ImGui::PopStyleVar();
    }
    ui::box_end();
    ImGui::Dummy(ImVec2(0, S(4)));
  }
  if (s->artifacts.empty()) {
    ui::empty(IC_CUBE, "No artifacts yet", "Pages, PDFs, pictures, diagrams and documents that Claude makes show here with a preview.", ui::tint(2));
    return;
  }
  for (int i = (int)s->artifacts.size() - 1; i >= 0; i--) {
    auto& a = s->artifacts[i];
    ImGui::PushID(i);
    const char* icon = a.kind == "html" || a.kind == "link" ? IC_GLOBE : a.kind == "svg" || a.kind == "image" ? IC_IMAGE
                       : a.kind == "mermaid"                                         ? IC_DIAGRAM
                       : a.kind == "model"                                           ? IC_CUBE
                                                                                     : IC_FILE;
    ImU32 kc = a.kind == "pdf" ? ui::tint(7) : a.kind == "svg" || a.kind == "image" ? ui::tint(2) : a.kind == "mermaid" ? ui::tint(1) : a.kind == "md" ? ui::tint(0) : ui::tint(5);
    std::string sub = a.kind == "link" ? "claude.ai artifact" : a.path.empty() ? a.kind + ", in the chat" : util::tilde(util::dirname(a.path));
    if (ui::row("a", a.title.c_str(), {.icon = icon, .col = kc, .sel = cur == i, .card = true, .sub = sub.c_str(), .w = w, .h = S(44)})) {
      cur = i;
      if (a.kind == "model") app.open_model_page(a.path);
    }
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) {
      if (a.kind == "link") util::open_url(a.path);
      else if (!a.path.empty()) app.open_path(a.path);
      else if (a.kind == "mermaid") app.open_mermaid(a.content);
      else if (a.kind == "html") app.open_html(a.content, a.title);
    }
    ImGui::PopID();
  }
  ImGui::Dummy(ImVec2(0, S(4)));
  if (cur < 0 || cur >= (int)s->artifacts.size()) cur = (int)s->artifacts.size() - 1;
  auto& a = s->artifacts[cur];
  if (a.kind == "model") {
    if (ui::button(IC_CUBE "  Open in 3D models", ImVec2(-1, 0), true)) app.open_model_page(a.path);
  }
  if (a.kind == "link") {
    if (ui::button(IC_EXTERNAL "  Open on claude.ai", ImVec2(-1, 0), true)) util::open_url(a.path);
    ui::text(a.path.c_str(), F.mono, ts * 0.72f, faint);
    if (ui::ghost_button(IC_COPY "  Copy link")) util::set_clipboard(a.path);
    return;
  }
  if (a.kind == "html" || a.kind == "mermaid" || a.kind == "pdf") {
    if (ui::button(IC_EXTERNAL "  Open in window", ImVec2(-1, 0), true)) {
      if (!a.path.empty()) app.open_path(a.path);
      else if (a.kind == "mermaid") app.open_mermaid(a.content);
      else app.open_html(a.content, a.title);
    }
  }
  bool picture = a.kind == "image" || a.kind == "svg";
  if (picture && ui::button(IC_COPY "  Copy picture", ImVec2(-1, 0), true)) app.copy_picture(a.path, a.content);
  if (a.kind == "file" && ui::button(IC_EXTERNAL "  Open", ImVec2(-1, 0), true)) app.open_path(a.path);
  if (!a.path.empty()) {
    if (ui::ghost_button(IC_FOLDER_OPEN "  Show folder")) util::open_url(util::dirname(a.path));
    ImGui::SameLine();
    if (ui::ghost_button(IC_COPY "  Copy path")) util::set_clipboard(a.path);
  }
  ImGui::Dummy(ImVec2(0, S(4)));
  if (a.kind == "image" || (a.kind == "svg" && !a.path.empty())) {
    const Tex* t = images::file(a.path);
    if (t && !t->failed) {
      float iw = std::min(w, (float)t->w);
      ImGui::Image((ImTextureID)t->imid(), ImVec2(iw, t->h * iw / t->w));
      if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand), ui::tooltip("Click to enlarge");
      if (ImGui::IsItemClicked()) app.view_img = a.path;
    }
  } else if (a.kind == "svg") {
    const Tex* t = images::svg(a.content, w);
    if (t && !t->failed) ImGui::Image((ImTextureID)t->imid(), ImVec2((float)t->w, (float)t->h));
  } else if (a.kind == "md") {
    static std::map<std::string, std::pair<double, std::shared_ptr<void>>> caches;
    auto txt = read_cached(a.path);
    auto& c = caches[a.path];
    double mt = util::mtime(a.path);
    if (txt) md::render(*txt, (int)mt, c.second, w, md::Opts{ts * 0.9f, 0, true});
  } else if ((a.kind == "html" && !a.path.empty()) || a.kind == "pdf") {
    std::string png = app.preview_png(a.path);
    const Tex* t = png.empty() ? nullptr : images::file(png);
    if (t && !t->failed) {
      float iw = std::min(w, (float)t->w);
      ImGui::Image((ImTextureID)t->imid(), ImVec2(iw, t->h * iw / t->w));
      if (ImGui::IsItemHovered()) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        ui::tooltip("Click to open");
      }
      if (ImGui::IsItemClicked()) app.open_path(a.path);
    } else {
      static std::map<std::string, double> since;
      double& t0 = since[a.path];
      if (t0 == 0) t0 = util::now();
      ui::text(util::now() - t0 < 50 ? IC_CLOCK "  Rendering preview…" : "No preview for this file. Click Open to view it.",
               F.ui, ts * 0.8f, faint);
    }
    if (a.kind == "html") {
      static std::map<std::string, std::shared_ptr<void>> caches;
      if (ImGui::CollapsingHeader("Source##src")) {
        std::string src = read_cached(a.path).value_or("");
        md::code_block(util::ellipsize(src, 20000), "html", w, caches[a.path], (int)src.size());
      }
    }
  } else if (a.kind == "html" || a.kind == "mermaid") {
    static std::map<std::string, std::shared_ptr<void>> caches;
    std::string src = a.path.empty() ? a.content : read_cached(a.path).value_or("");
    md::code_block(util::ellipsize(src, 20000), a.kind == "html" ? "html" : "", w, caches[a.title + a.path], (int)src.size());
  }
}

static void info_tab(App& app, Session* s) {
  float ts = text_size();
  const float W = ImGui::GetContentRegionAvail().x;
  float w = W;
  auto gap = [] { ui::box_gap(); };
  auto fact = [&](const char* label, const std::string& v, ImU32 col = 0) {
    float lw = ui::text_w(label, F.ui, ts * 0.85f);
    stat_row(label, ui::fit(v.c_str(), F.ui, ts * 0.85f, std::max(S(30), w - lw - S(10))), col);
    if (ImGui::IsItemHovered()) ui::tooltip(v.c_str());
  };
  ui::box_begin("facts", W);
  w = ImGui::GetContentRegionAvail().x;
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, S(4)));
  ui::box_title(IC_INFO, ui::tint(0), "This chat", s->alive ? (s->busy ? "working" : "ready") : "not running", s->alive ? (s->busy ? accent : ok) : faint);
  fact("Folder", util::tilde(s->cwd));
  if (app.multi()) fact("Account", app.acc.list[std::clamp(s->account, 0, (int)app.acc.list.size() - 1)].name);
  fact("Model", s->model_resolved.empty() ? s->model : s->model_resolved);
  fact("Effort", s->effort);
  fact("Permissions", s->perm_mode);
  if (s->init.contains("claude_code_version")) fact("Claude Code", jstr(s->init, "claude_code_version"));
  if (s->init.contains("commands")) fact("Slash commands", std::to_string(s->init["commands"].size()));
  if (s->init_msg.contains("tools")) fact("Tools", std::to_string(s->init_msg["tools"].size()));
  fact("Chat id", s->id.substr(0, 8));
  if (ImGui::IsItemClicked()) util::set_clipboard(s->id), app.toast("Chat id copied", ok);
  ImGui::PopStyleVar();
  ui::box_end();
  gap();

  ui::box_begin("do", W);
  w = ImGui::GetContentRegionAvail().x;
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, S(2)));
  if (ui::row("term", "Open in a terminal", {.icon = IC_TERMINAL, .col = ui::tint(9), .w = w, .h = S(34)})) app.resume_in_terminal(s->cwd, s->id, s->account);
  if (ui::row("restart", "Restart Claude", {.icon = IC_REFRESH, .col = ui::tint(3), .w = w, .h = S(34)})) {
    s->has_history = s->has_history || util::exists(app.store.transcript_path(s->cwd, s->id));
    app.start(s);
  }
  if (ImGui::IsItemHovered()) ui::tooltip("Ends this chat's Claude Code program and starts it again. The conversation stays");
  if (ui::row("resume", "Copy the resume command", {.icon = IC_COPY, .col = ui::tint(0), .w = w, .h = S(34)}))
    util::set_clipboard("cd '" + s->cwd + "' && claude --resume " + s->id), app.toast("Copied", ok);
  auto& m = app.store.session_meta(s->id);
  if (ui::row("arch", m.archived ? "Take out of the archive" : "Archive this chat", {.icon = IC_ARCHIVE, .col = ui::tint(1), .w = w, .h = S(34)})) {
    m.archived = !m.archived;
    app.save_config();
  }
  ImGui::PopStyleVar();
  ui::box_end();
  gap();

  if (s->handoff) {
    ui::box_begin("hand", W);
    w = ImGui::GetContentRegionAvail().x;
    bool there = util::exists(s->handoff_path);
    ui::box_title(IC_FILE, ui::tint(6), "Handoff", there ? util::fmt_date(util::mtime(s->handoff_path), "%b %d %H:%M").c_str() : "not written yet", 0, util::tilde(s->handoff_path).c_str());
    if (there && ui::button(IC_EYE "  Read it", ImVec2(w, 0))) {
      app.select_text = util::read_file(s->handoff_path).value_or("");
      app.show_select = true;
    }
    ui::box_end();
    gap();
  }

  ui::box_begin("save", W);
  w = ImGui::GetContentRegionAvail().x;
  ui::box_title(IC_SAVE, ui::tint(2), "Save this chat");
  float hw = (w - S(6)) / 2;
  ui::text("As a file", F.ui, ts * 0.82f, dim);
  if (ui::button("Markdown", ImVec2(hw, 0))) app.export_session(s, false);
  ImGui::SameLine(0, S(6));
  if (ui::button("HTML", ImVec2(hw, 0))) app.export_session(s, true);
  ui::box_end();
  gap();

  ui::box_begin("tags", W);
  w = ImGui::GetContentRegionAvail().x;
  ui::box_title(IC_TAG, ui::tint(4), "Tags and folder", "", 0, "Search for #tag above the chat list. Chats in a folder stand together in the left bar");
  std::string tags;
  for (auto& t : m.tags) tags += t + ", ";
  if (!tags.empty()) tags.resize(tags.size() - 2);
  ImGui::SetNextItemWidth(w);
  if (ui::input_hint("##tags", "Tags, with commas between", &tags, ImGuiInputTextFlags_EnterReturnsTrue) ||
      ImGui::IsItemDeactivatedAfterEdit()) {
    m.tags.clear();
    for (auto& t : util::split(tags, ','))
      if (!util::trim(t).empty()) m.tags.push_back(util::lower(util::trim(t)));
    app.save_config();
  }
  ImGui::SetNextItemWidth(w);
  if (ui::input_hint("##folder", "Folder", &m.folder)) app.save_config();
  ui::box_end();
  gap();

  if (s->init_msg.contains("mcp_servers") && !s->init_msg["mcp_servers"].empty()) {
    ui::box_begin("mcp", W);
    w = ImGui::GetContentRegionAvail().x;
    ui::box_title(IC_PLUG, ui::tint(3), "MCP servers");
    for (auto& sv : s->init_msg["mcp_servers"]) {
      std::string st = jstr(sv, "status"), nm = jstr(sv, "name");
      ImU32 c = st == "connected" ? ok : st == "pending" ? warn : st == "failed" ? bad : faint;
      if (ui::row(nm.c_str(), nm.c_str(), {.icon = IC_CIRCLE, .col = c, .tile = false, .right = st.c_str(), .right_col = c, .w = w, .h = ts * 1.8f})) app.view = View::Plugins;
    }
    ui::box_end();
  }
}

void App::draw_right(Session* s, float w, float h) {
  ImGui::PushStyleColor(ImGuiCol_ChildBg, panel);
  ImGui::BeginChild("##right", ImVec2(w, h), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar);
  auto* dl = ImGui::GetWindowDrawList();
  ImVec2 wp = ImGui::GetWindowPos();
  dl->AddLine(wp, ImVec2(wp.x, wp.y + h), alpha(border, 0.7f));
  float ts = text_size(), tw = w - S(24), th = ts * 2.0f + S(6);
  {
    bool agents = false;
    for (auto& [id, t] : s->tasks) agents |= s->alive && t.running();
    for (int i = (int)s->tools.size() - 1, n = 0; i >= 0 && n < 60 && !agents; i--, n++)
      if (auto& t = s->tools[i]; t.name == "Task" || t.name == "Agent") agents = agent_running(s, t);
    auto df = diffs.find(s);
    struct Tab {
      int id;
      const char* icon;
      ImU32 col;
      const char *name, *tip;
      bool dot;
    } tabs[] = {{6, IC_CHART, accent, "Overview", "Overview: what this chat is doing, its tasks and its limits", false},
                {4, IC_BRANCH, ui::tint(1), "Changes", "Changes: files changed in this chat, undo, and git", df != diffs.end() && !df->second.empty()},
                {0, IC_BRAIN, ui::tint(0), "Context", "Context: what fills Claude's memory, tokens and tips to save them", false},
                {1, IC_ROBOT, ui::tint(4), "Agents", "Agents: helpers and background jobs, live", agents},
                {5, IC_LIST, ui::tint(3), "Plan", "Plan: change Claude's task list while it works", false},
                {2, IC_CUBE, ui::tint(2), "Artifacts", "Artifacts: pages, pictures and documents Claude made", !s->artifacts.empty()},
                {7, IC_GLOBE, ui::tint(5), "Web", "Web preview: the page you're building", false},
                {3, IC_INFO, ui::tint(6), "Info", "Info: details, export, tags", false}};
    const int N = 8;
    float fs = ts * 0.84f, in = S(3);
    int open = 0;
    for (int i = 0; i < N; i++)
      if (tabs[i].id == right_tab) open = i;
    float lw = ui::text_w(tabs[open].name, F.semi, fs), big = S(9) + fs + S(7) + lw + S(10), small = (tw - in * 2 - big) / (N - 1);
    if (small < S(20)) big = small = (tw - in * 2) / N;
    ImVec2 o(wp.x + S(12), wp.y + S(8));
    dl->AddRectFilled(o, ImVec2(o.x + tw, o.y + th), panel2, S(10));
    dl->AddRect(o, ImVec2(o.x + tw, o.y + th), alpha(border, 0.8f), S(10), 0, S(1));
    float x = o.x + in;
    for (int i = 0; i < N; i++) {
      auto& t = tabs[i];
      bool on = i == open, named = on && big > small;
      float bw = on ? big : small, bh = th - in * 2;
      ImGui::SetCursorScreenPos(ImVec2(x, o.y + in));
      ImGui::PushID(t.id);
      if (ImGui::InvisibleButton("rt", ImVec2(bw, bh))) right_tab = t.id;
      bool hv = ImGui::IsItemHovered();
      ImGui::PopID();
      if (on) dl->AddRectFilled(ImVec2(x, o.y + in), ImVec2(x + bw, o.y + in + bh), alpha(t.col, 0.2f), S(8));
      else if (hv) dl->AddRectFilled(ImVec2(x, o.y + in), ImVec2(x + bw, o.y + in + bh), hover, S(8));
      float iw = ui::text_w(t.icon, F.ui, fs), cy = o.y + th * 0.5f, ix = named ? x + S(9) + (fs - iw) * 0.5f : x + (bw - iw) * 0.5f;
      ui::dtext(dl, ImVec2(ix, cy), t.icon, F.ui, fs, on || hv ? t.col : mix(t.col, dim, 0.45f));
      if (named) ui::dtext(dl, ImVec2(x + S(9) + fs + S(7), cy), t.name, F.semi, fs, text);
      if (t.dot && !on) dl->AddCircleFilled(ImVec2(ix + iw + S(2), cy - fs * 0.48f), S(3), t.col);
      if (hv) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand), ui::tooltip(t.tip);
      x += bw;
    }
  }
  float body_y = S(8) + th + S(6);
  ImGui::SetCursorPos(ImVec2(0, body_y));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(12), S(4)));
  ImGui::BeginChild("##rbody", ImVec2(w, 0), ImGuiChildFlags_AlwaysUseWindowPadding);
  ui::vscroll_only();
  md::sel_begin();
  float bw = ImGui::GetContentRegionAvail().x;
  switch (right_tab) {
    case 0:
      context_tab(*this, s);
      ui::box_gap();
      draw_coach(s, bw);
      break;
    case 1: agents_tab(*this, s); break;
    case 2: artifacts_tab(*this, s); break;
    case 4: draw_changes_tab(s, bw); break;
    case 5: draw_plan_tab(s, bw); break;
    case 6: draw_progress_tab(s, bw, false); break;
    case 7: draw_preview_tab(s, bw); break;
    default: info_tab(*this, s); break;
  }
  ImGui::Dummy(ImVec2(0, S(20)));
  md::sel_end();
  ImGui::EndChild();
  ImGui::PopStyleVar();
  ImGui::EndChild();
  ImGui::PopStyleColor();
}
