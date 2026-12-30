#include "session.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>
#include <regex>
#include <sys/stat.h>

namespace {
std::string unb64(const std::string& in) {
  std::string out;
  out.reserve(in.size() * 3 / 4);
  int val = 0, bits = -8;
  for (unsigned char c : in) {
    int d = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52
            : c == '+' ? 62 : c == '/' ? 63 : -1;
    if (d < 0) continue;
    val = (val << 6) | d;
    bits += 6;
    if (bits >= 0) {
      out.push_back((char)((val >> bits) & 0xff));
      bits -= 8;
    }
  }
  return out;
}

std::string b64(const std::string& in) {
  static const char* t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve((in.size() + 2) / 3 * 4);
  size_t i = 0;
  for (; i + 2 < in.size(); i += 3) {
    unsigned v = (unsigned char)in[i] << 16 | (unsigned char)in[i + 1] << 8 | (unsigned char)in[i + 2];
    out += t[v >> 18];
    out += t[(v >> 12) & 63];
    out += t[(v >> 6) & 63];
    out += t[v & 63];
  }
  if (i < in.size()) {
    unsigned v = (unsigned char)in[i] << 16;
    if (i + 1 < in.size()) v |= (unsigned char)in[i + 1] << 8;
    out += t[v >> 18];
    out += t[(v >> 12) & 63];
    out += i + 1 < in.size() ? t[(v >> 6) & 63] : '=';
    out += '=';
  }
  return out;
}

std::string media_type(const std::string& path) {
  auto p = util::lower(path);
  if (util::ends_with(p, ".png")) return "image/png";
  if (util::ends_with(p, ".jpg") || util::ends_with(p, ".jpeg")) return "image/jpeg";
  if (util::ends_with(p, ".gif")) return "image/gif";
  if (util::ends_with(p, ".webp")) return "image/webp";
  return "";
}

std::string str_or(const json& j, const char* k, const std::string& def = "") {
  auto it = j.find(k);
  return (it != j.end() && it->is_string()) ? it->get<std::string>() : def;
}

std::string result_text(const json& c) {
  if (c.is_string()) return c.get<std::string>();
  std::string out;
  if (c.is_array())
    for (auto& b : c) {
      std::string t = str_or(b, "type");
      if (t == "text") out += str_or(b, "text");
      else if (t == "image") out += "[image]";
      if (!out.empty() && out.back() != '\n') out += "\n";
    }
  return out;
}

std::string strip_tag(std::string s, const std::string& tag) {
  std::string open = "<" + tag + ">", close = "</" + tag + ">";
  for (;;) {
    auto a = s.find(open);
    if (a == std::string::npos) break;
    auto b = s.find(close, a);
    if (b == std::string::npos) break;
    s.erase(a, b + close.size() - a);
  }
  return s;
}

std::string between(const std::string& s, const std::string& tag) {
  std::string open = "<" + tag + ">", close = "</" + tag + ">";
  auto a = s.find(open);
  if (a == std::string::npos) return "";
  a += open.size();
  auto b = s.find(close, a);
  return b == std::string::npos ? s.substr(a) : s.substr(a, b - a);
}

}  // namespace

std::pair<ItemKind, std::string> clean_user_text(const std::string& raw) {
  if (raw.find("<command-name>") != std::string::npos) {
    std::string name = util::trim(between(raw, "command-name"));
    std::string args = util::trim(between(raw, "command-args"));
    if (!name.empty() && name[0] != '/') name = "/" + name;
    return {ItemKind::User, args.empty() ? name : name + " " + args};
  }
  if (raw.find("<local-command-stdout>") != std::string::npos)
    return {ItemKind::Local, util::trim(between(raw, "local-command-stdout"))};
  std::string s = strip_tag(strip_tag(raw, "system-reminder"), "local-command-caveat");
  s = util::trim(s);
  if (s.starts_with("<task-notification>") && s.find("</task-notification>") != std::string::npos) {
    std::string sum = util::trim(between(s, "summary"));
    return {ItemKind::Note, sum.empty() ? "Background task finished" : sum};
  }
  if (s.empty()) return {ItemKind::Note, ""};
  return {ItemKind::User, s};
}

// messages Claude Code adds by itself have an origin other than "human"
std::string harness_origin(const json& m) {
  if (!m.contains("origin") || !m["origin"].is_object()) return "";
  std::string k = str_or(m["origin"], "kind");
  if (k == "task-notification") return "Background task finished";
  if (k == "auto-continuation") return "Continued automatically";
  if (k == "peer") return "Report from a subagent";
  return "";
}

Session::~Session() { stop(); }

bool Session::start(const LaunchCfg& cfg, std::string* err) {
  stop();
  if (id.empty()) id = util::uuid4();
  Proc::wait_gone(id);  // two Claudes never write to one chat
  if (!fork_from.empty()) Proc::wait_gone(fork_from);
  std::vector<std::string> a = {cfg.claude, "-p", "--output-format", "stream-json", "--verbose",
                                "--input-format", "stream-json", "--include-partial-messages",
                                "--permission-prompt-tool", "stdio", "--setting-sources", "user,project,local",
                                "--forward-subagent-text", "--replay-user-messages"};
  if (!fork_from.empty()) {
    a.insert(a.end(), {"--resume", fork_from, "--fork-session", "--allow-account-switch"});
    if (!fork_at.empty()) a.insert(a.end(), {"--resume-session-at", fork_at});
  } else if (has_history) {
    a.insert(a.end(), {"--resume", id, "--allow-account-switch"});
  } else {
    a.insert(a.end(), {"--session-id", id});
    if (!title_pending.empty() && title_pending[0] != '-') a.insert(a.end(), {"--name", title_pending});
  }
  if (!model.empty()) a.insert(a.end(), {"--model", model});
  if (!effort.empty()) a.insert(a.end(), {"--effort", effort});
  if (!perm_mode.empty()) a.insert(a.end(), {"--permission-mode", perm_mode});
  if (ultracode) a.insert(a.end(), {"--settings", "{\"ultracode\":true}"});
  if (cfg.allow_bypass) a.push_back("--allow-dangerously-skip-permissions");
  if (!cfg.append_prompt.empty()) a.insert(a.end(), {"--append-system-prompt", cfg.append_prompt});
  for (auto& d : cfg.add_dirs) a.insert(a.end(), {"--add-dir", d});
  a.insert(a.end(), cfg.extra_args.begin(), cfg.extra_args.end());

  std::vector<std::string> env = {"CLAUDE_CONFIG_DIR=" + cfg.config_dir, "CLAUDECODE=", "CLAUDE_CODE_ENTRYPOINT=",
                                  "CLAUDE_CODE_SSE_PORT="};
  env.insert(env.end(), cfg.extra_env.begin(), cfg.extra_env.end());
  proc_ = std::make_unique<Proc>();
  proc_->tag = id;
  if (!proc_->start(a, env, cwd, err)) {
    proc_.reset();
    return false;
  }
  alive = true;
  ready = false;
  last_cost_ = 0;
  fatal.clear();
  pending_.clear();
  auto hook = json::array({{{"matcher", nullptr}, {"hookCallbackIds", {"ccdesk"}}}});
  request("initialize", {{"hooks", {{"PreToolUse", hook}, {"SubagentStart", hook}, {"SubagentStop", hook}}}}, [this](const json& r, const std::string& e) {
    if (!e.empty()) {
      add_note("Startup failed: " + e, ItemKind::Error);
      return;
    }
    init = r;
    ready = true;
    if (auto it = r.find("current_permission_mode"); it != r.end() && it->is_string()) perm_mode = *it;
    if (rc_wanted) set_remote(true);
  });
  if (has_history) refresh_context();
  last_event = util::now();
  return true;
}

void Session::stop() {
  rc_pending = false;
  rc_url.clear();
  rc_state.clear();
  if (proc_) {
    proc_->terminate();
    proc_.reset();
  }
  alive = ready = busy = false;
  perms.clear();
  bg_live.clear();
  for (auto& [id, t] : tasks) t.ended();
  loop.clear();
  agents.clear();
  spawning.clear();
  agents_stop.clear();
  pending_.clear();
}

bool Session::pump() {
  if (hist_ && pump_history()) return true;
  if (!proc_) return false;
  bool changed = false;
  if (alive && ready && (busy || has_history) && util::now() - ctx_asked > std::min(300.0, 5.0 * (1 << std::min(ctx_tries, 6))) &&
      !(context.is_object() && context.value("maxTokens", 0.0) > 0))
    ctx_tries++, refresh_context();
  // the bridge can die silently: register again
  if (rc_wanted && alive && !rc_pending && !rc_url.empty()) {
    const std::string& r = rc_state;
    bool down = r.find("fail") != std::string::npos || r.find("disconnect") != std::string::npos ||
                r.find("error") != std::string::npos || r.find("closed") != std::string::npos;
    double now = util::now();
    if (!down) rc_down_since = 0;
    else if (rc_down_since == 0) rc_down_since = now;
    else if (now - rc_down_since > 20 && now - rc_heal_at > 60) {
      rc_heal_at = now;
      rc_down_since = 0;
      reconnect_remote();
    }
  }
  // the CLI may never confirm the interrupt
  if (interrupt_at > 0 && util::now() - interrupt_at > 10) {
    interrupt_at = 0;
    if (busy) {
      busy = false;
      status.clear();
      for (auto& it : items) it.streaming = false;
      add_note("Stopped (no reply from Claude Code; it may still be finishing in the background)", ItemKind::Note);
      changed = true;
    }
  }
  std::string line;
  int budget = 4000;  // keep frames responsive under floods
  while (budget-- > 0 && proc_->next_line(line)) {
    json m;
    try {
      m = json::parse(line);
    } catch (...) {
      continue;
    }
    handle(m);
    changed = true;
  }
  if (proc_->exited() && alive) {
    while (proc_->next_line(line)) {
      try {
        json m = json::parse(line);
        handle(m);
      } catch (...) {
      }
    }
    alive = ready = busy = false;
    bg_live.clear();
    for (auto& [id, t] : tasks) t.ended();
    if (!loop.empty()) carry_loop = loop, loop.clear();
    int code = proc_->exit_code();
    if (code != 0 && code != 143 && code != 137) {
      std::string tail = util::trim(proc_->stderr_tail());
      if (tail.size() > 1500) tail = "…" + tail.substr(tail.size() - 1500);
      fatal = "Claude Code exited (code " + std::to_string(code) + ")" + (tail.empty() ? "" : ":\n" + tail);
      if (tail.find("is already in use") != std::string::npos)
        fatal = "Claude Code says this chat is already open in another process. If it isn't open anywhere else, press Reconnect.";
      add_note(fatal, ItemKind::Error);
    }
    changed = true;
  }
  if (changed) last_event = util::now();
  return changed;
}

int Session::add_item(Item it) {
  if (it.ts == 0) it.ts = util::now();
  items.push_back(std::move(it));
  int idx = (int)items.size() - 1;
  const auto& p = items[idx].parent;
  if (!p.empty()) {
    auto t = tool_by_id_.find(p);
    if (t != tool_by_id_.end()) tools[t->second].children.push_back(idx);
  }
  unread++;
  return idx;
}

void Session::add_note(const std::string& text, ItemKind kind) {
  Item it;
  it.kind = kind;
  it.text = text;
  add_item(std::move(it));
}

int Session::tool_index(const std::string& tid, const std::string& name, const std::string& parent) {
  auto f = tool_by_id_.find(tid);
  if (f != tool_by_id_.end()) {
    if (!name.empty()) tools[f->second].name = name;
    return f->second;
  }
  ToolCall t;
  t.id = tid;
  t.name = name;
  t.parent = parent;
  t.t_start = util::now();
  tools.push_back(std::move(t));
  int ti = (int)tools.size() - 1;
  tool_by_id_[tid] = ti;
  Item it;
  it.kind = ItemKind::Tool;
  it.tool = ti;
  it.parent = parent;
  tools[ti].item = add_item(std::move(it));
  return ti;
}

void Session::handle(json& m) {
  std::string type = str_or(m, "type");
  if (type == "stream_event") handle_stream(m);
  else if (type == "assistant") handle_assistant(m);
  else if (type == "user") handle_user(m);
  else if (type == "result") handle_result(m);
  else if (type == "system") handle_system(m);
  else if (type == "control_request") handle_control_request(m);
  else if (type == "control_cancel_request") {
    std::string rid = str_or(m, "request_id");
    std::erase_if(perms, [&](auto& p) { return p.req_id == rid; });
  } else if (type == "control_response") {
    auto& r = m["response"];
    std::string rid = str_or(r, "request_id");
    auto it = pending_.find(rid);
    if (it != pending_.end()) {
      auto cb = std::move(it->second);
      pending_.erase(it);
      if (cb) {
        if (str_or(r, "subtype") == "success") cb(r.value("response", json::object()), "");
        else cb(json::object(), str_or(r, "error", "request failed"));
      }
    }
  } else if (type == "command_lifecycle") {
    std::string st = str_or(m, "state");
    if (st != "queued" && !(st == "cancelled" && withdrawing_.count(str_or(m, "command_uuid")))) unqueue(str_or(m, "command_uuid"));
  } else if (type == "rate_limit_event") {
    rate = m.value("rate_limit_info", json::object());
    if (on_rate) on_rate(rate);
  } else if (type == "prompt_suggestion") {
    std::string s = str_or(m, "suggestion");
    if (!s.empty()) suggestions = {s};
  }
}

void Session::handle_system(json& m) {
  std::string st = str_or(m, "subtype");
  if (st == "bridge_state") {
    rc_state = str_or(m, "state");
    return;
  }
  if (st == "init") {
    init_msg = m;
    id = str_or(m, "session_id", id);
    model_resolved = str_or(m, "model", model_resolved);
    perm_mode = str_or(m, "permissionMode", perm_mode);
  } else if (st == "status") {
    status = m["status"].is_string() ? m["status"].get<std::string>() : "";
    if (status == "requesting" && !busy) {
      busy = true;
      busy_since = util::now();
    }
  } else if (st.find("goal") != std::string::npos) {
    // value null = cleared
    json v = m.contains("value") ? m["value"] : m.contains("goal") ? m["goal"] : m;
    if (v.is_null()) {
      goal.clear(), goal_reason.clear(), goal_iter = 0, goal_paused = false;
    } else if (v.is_string()) {
      goal = v.get<std::string>();
    } else if (v.is_object()) {
      for (const char* k : {"condition", "goal", "text", "value"})
        if (v.contains(k) && v[k].is_string()) {
          goal = v[k].get<std::string>();
          break;
        }
      if (v.contains("iterations") && v["iterations"].is_number()) goal_iter = v["iterations"].get<int>();
      if (v.contains("last_reason") && v["last_reason"].is_string()) goal_reason = v["last_reason"].get<std::string>();
      goal_paused = v.value("paused", false) || str_or(v, "status") == "paused";
    }
  } else if (st == "session_title_changed") {
    std::string t = str_or(m, "title", title);
    if (title_pending.empty() || t == title_pending) title = t, title_pending.clear();
  } else if (st == "compact_boundary") {
    Item it;
    it.kind = ItemKind::Compact;
    it.text = "Conversation compacted";
    add_item(std::move(it));
    refresh_context();
  } else if (st == "api_retry") {
    status = "Retrying (attempt " + std::to_string(m.value("attempt", 0)) + ")";
  } else if (st == "thinking_tokens") {
    thinking_est = m.value("estimated_tokens", 0.0);
  } else if (st == "local_command_output") {
    std::string c = str_or(m, "content");
    if (!c.empty()) add_note(c, ItemKind::Local);
  } else if (st == "permission_denied") {
    add_note("Blocked " + str_or(m, "tool_name") + ": " + str_or(m, "message"), ItemKind::Note);
  } else if (st == "background_tasks_changed") {
    bg_live.clear();
    if (m.contains("tasks") && m["tasks"].is_array())
      for (auto& t : m["tasks"]) bg_live[str_or(t, "task_id")] = str_or(t, "description", "background job");
  } else if (st.starts_with("task_")) {
    std::string tid = str_or(m, "task_id");
    if (tid.empty()) return;
    auto& t = tasks[tid];
    t.id = tid;
    if (!t.t0) t.t0 = util::now();
    if (auto a = str_or(m, "subagent_type"); !a.empty()) t.agent = a;
    if (auto p = str_or(m, "parent_task_id"); !p.empty()) t.parent = p;
    if (m.value("owned_by_subagent", false)) t.by_agent = true;
    if (auto d = str_or(m, "description"); !d.empty()) t.description = d;
    if (auto k = str_or(m, "task_type"); !k.empty()) t.kind = k;
    if (auto u = str_or(m, "tool_use_id"); !u.empty()) t.tool = u;
    if (auto s = str_or(m, "status"); !s.empty()) t.status = s;
    else if (st == "task_started") t.status = "running";
    else if (st == "task_notification") t.status = "done";
    if (st == "task_notification" && retired && bg_live.count(tid)) bg_ended.push_back({t.description, t.status, str_or(m, "output_file")});
    if (st == "task_notification" && t.kind != "local_agent")
      bg_done.push_back({util::now(), t.description.empty() ? tid : t.description});
    t.ts = util::now();
    t.last = m;
    if (!t.running()) agents.erase(tid);
  } else if (st == "session_state_changed") {
    std::string s = str_or(m, "state");
    if (s == "idle") busy = false;
    else if (s == "running" && !busy) {
      busy = true;
      busy_since = util::now();
    }
  } else if (st == "informational" || st == "notification") {
    std::string c = str_or(m, "message", str_or(m, "content", str_or(m, "text")));
    if (!c.empty()) add_note(c);
  }
}

// with display "updates" private reasoning arrives empty
static bool is_update(json& m, const std::string& text, const std::string& sig) {
  if (util::trim(text).empty()) return false;
  return str_or(m, "thinking_display") == "updates" || str_or(m, "thinkingDisplay") == "updates" ||
         sig.substr(0, 64).find("bmFycmF0aW9u") != std::string::npos;
}

void Session::handle_stream(json& m) {
  auto& ev = m["event"];
  std::string t = str_or(ev, "type");
  std::string parent = m["parent_tool_use_id"].is_string() ? m["parent_tool_use_id"].get<std::string>() : "";
  if (!busy) {
    busy = true;
    busy_since = util::now();
  }
  if (t == "message_start") {
    cur_msg_[parent] = str_or(ev["message"], "id");
    return;
  }
  std::string mid = str_or(m, "api_message_id", cur_msg_[parent]);
  int index = ev.value("index", 0);
  if (t == "content_block_start") {
    auto& cb = ev["content_block"];
    std::string bt = str_or(cb, "type");
    if (bt == "text" || bt == "thinking") {
      Item it;
      it.kind = bt == "text" ? ItemKind::Text : ItemKind::Thinking;
      it.msg_id = mid;
      it.parent = parent;
      it.streaming = true;
      it.text = str_or(cb, bt == "text" ? "text" : "thinking");
      stream_blocks_[mid][index] = add_item(std::move(it));
    } else if (bt == "tool_use" || bt == "server_tool_use") {
      int ti = tool_index(str_or(cb, "id"), str_or(cb, "name"), parent);
      stream_blocks_[mid][index] = tools[ti].item;
      partial_tool_[tools[ti].item] = tools[ti].id;
    }
  } else if (t == "content_block_delta") {
    auto bi = stream_blocks_[mid].find(index);
    if (bi == stream_blocks_[mid].end()) return;
    auto& it = items[bi->second];
    auto& d = ev["delta"];
    std::string dt = str_or(d, "type");
    if (dt == "text_delta") {
      it.text += str_or(d, "text");
      it.version++;
    } else if (dt == "thinking_delta") {
      it.text += str_or(d, "thinking");
      if (!it.narration) it.narration = is_update(m, it.text, "");
      it.version++;
    } else if (dt == "input_json_delta" && it.tool >= 0) {
      tools[it.tool].partial += str_or(d, "partial_json");
      it.version++;
    }
  } else if (t == "content_block_stop") {
    auto bi = stream_blocks_[mid].find(index);
    if (bi != stream_blocks_[mid].end() && items[bi->second].kind != ItemKind::Tool) items[bi->second].streaming = false;
  } else if (t == "message_delta" && parent.empty() && ev["usage"].is_object()) {
    live_usage(mid, ev["usage"]);
  }
}

// a message reports its usage several times
void Session::live_usage(const std::string& mid, const json& u) {
  if (mid != live_mid) live_msg = Tokens{}, live_mid = mid;
  auto up = [&](double& sum, double& seen, const char* key) {
    double v = u.is_object() && u.contains(key) && u[key].is_number() ? u[key].get<double>() : 0;
    if (v > seen) sum += v - seen, seen = v;
  };
  up(live.input, live_msg.input, "input_tokens");
  up(live.output, live_msg.output, "output_tokens");
  up(live.cache_read, live_msg.cache_read, "cache_read_input_tokens");
  up(live.cache_write, live_msg.cache_write, "cache_creation_input_tokens");
  double in = live_msg.input + live_msg.cache_read + live_msg.cache_write, used = in + live_msg.output;
  double maxt = context.is_object() ? context.value("maxTokens", 0.0) : 0;
  if (in > 0 && maxt > 0) {
    context["totalTokens"] = used;
    context["percentage"] = std::min(100.0, 100.0 * used / maxt);
  }
}

void Session::handle_assistant(json& m, bool from_history) {
  struct UuidStamp {
    Session* s;
    std::string mid, uuid;
    ~UuidStamp() {
      if (uuid.empty() || mid.empty()) return;
      for (int i = (int)s->items.size() - 1; i >= 0 && i >= (int)s->items.size() - 40; i--)
        if (s->items[i].msg_id == mid) s->items[i].uuid = uuid;
    }
  } stamp_{this, str_or(m["message"], "id"), str_or(m, "uuid")};
  auto& msg = m["message"];
  std::string mid = str_or(msg, "id");
  std::string parent = m["parent_tool_use_id"].is_string() ? m["parent_tool_use_id"].get<std::string>() : "";
  double ts = from_history ? util::parse_iso(str_or(m, "timestamp")) : util::now();
  auto& content = msg["content"];
  if (!from_history && !busy) {
    busy = true;
    busy_since = util::now();
  }

  // Local command output arrives as a synthetic assistant message.
  if (str_or(msg, "model") == "<synthetic>") {
    std::string text;
    if (content.is_array())
      for (auto& b : content)
        if (str_or(b, "type") == "text") text += str_or(b, "text");
    if (content.is_string()) text = content.get<std::string>();
    if (!util::trim(text).empty()) {
      Item it;
      it.kind = ItemKind::Local;
      it.text = text;
      it.ts = ts;
      add_item(std::move(it));
    }
    return;
  }
  if (msg.contains("usage") && msg["usage"].is_object() && (!m.contains("parent_tool_use_id") || m["parent_tool_use_id"].is_null())) {
    auto& u = msg["usage"];
    double c = u.value("input_tokens", 0.0) + u.value("cache_read_input_tokens", 0.0) +
               u.value("cache_creation_input_tokens", 0.0);
    if (c > 0) {
      last_ctx = c;
      last_api = ts;
    }
    if (!from_history) live_usage(mid, u);
  }
  if (!from_history && !parent.empty() && msg.contains("usage") && msg["usage"].is_object())
    for (auto& [tid, t] : tasks) {
      auto a = t.tool == parent ? agents.find(tid) : agents.end();
      if (a == agents.end()) continue;
      auto& u = msg["usage"];
      a->second.model = str_or(msg, "model", a->second.model);
      a->second.ctx = u.value("input_tokens", 0.0) + u.value("cache_read_input_tokens", 0.0) + u.value("cache_creation_input_tokens", 0.0);
    }
  if (from_history && msg.contains("usage") && !mid.empty()) {
    if (seen_usage_.insert(mid).second) {
      auto& u = msg["usage"];
      tok.input += u.value("input_tokens", 0.0);
      tok.output += u.value("output_tokens", 0.0);
      tok.cache_read += u.value("cache_read_input_tokens", 0.0);
      tok.cache_write += u.value("cache_creation_input_tokens", 0.0);
    }
  }
  if (!content.is_array()) return;
  for (auto& b : content) {
    std::string bt = str_or(b, "type");
    int idx = final_count_[mid]++;
    auto& sb = stream_blocks_[mid];
    auto found = sb.find(idx);
    if (bt == "text" || bt == "thinking") {
      ItemKind k = bt == "text" ? ItemKind::Text : ItemKind::Thinking;
      std::string text = str_or(b, bt == "text" ? "text" : "thinking");
      int ii;
      if (found != sb.end() && items[found->second].kind == k) {
        ii = found->second;
        if (!text.empty() || k == ItemKind::Text) items[ii].text = text;
        items[ii].streaming = false;
        items[ii].version++;
      } else {
        if (k == ItemKind::Text && util::trim(text).empty()) continue;
        Item it;
        it.kind = k;
        it.text = text;
        it.msg_id = mid;
        it.parent = parent;
        it.ts = ts;
        ii = add_item(std::move(it));
      }
      if (k == ItemKind::Thinking && is_update(m, items[ii].text, str_or(b, "signature"))) {
        items[ii].narration = true;
        items[ii].text = util::trim(items[ii].text);
      }
      if (k == ItemKind::Text) detect_artifacts(ii);
    } else if (bt == "tool_use" || bt == "server_tool_use") {
      if (!from_history && parent.empty() && !loop.empty() &&
          (str_or(b, "name") == "CronDelete" || (str_or(b, "name") == "ScheduleWakeup" && b.dump().find("\"stop\":true") != std::string::npos)))
        loop.clear();
      int ti = tool_index(str_or(b, "id"), str_or(b, "name"), parent);
      tools[ti].input = b.value("input", json::object());
      util::native_paths(tools[ti].input);
      tools[ti].partial.clear();
      if (from_history) {
        tools[ti].t_start = ts;
        items[tools[ti].item].ts = ts;
      }
      items[tools[ti].item].version++;
    }
  }
}

void Session::unqueue(const std::string& uuid) {
  if (uuid.empty()) return;
  for (auto it = items.rbegin(); it != items.rend(); ++it)
    if (it->uuid == uuid) {
      it->queued = false;
      return;
    }
}

void Session::handle_user(json& m, bool from_history) {
  auto& msg = m["message"];
  auto& content = msg["content"];
  std::string parent = m["parent_tool_use_id"].is_string() ? m["parent_tool_use_id"].get<std::string>() : "";
  double ts = from_history ? util::parse_iso(str_or(m, "timestamp")) : util::now();

  if (!from_history && m.contains("goal_not_met") && m["goal_not_met"] == true) {
    goal_iter++;
    std::string r = content.is_string() ? content.get<std::string>() : "";
    if (content.is_array())
      for (auto& b : content) r += str_or(b, "text");
    if (auto p = r.find("]: "); p != std::string::npos) goal_reason = r.substr(p + 3);
  }

  // not ours: typed on another device
  if (!from_history && m.value("isReplay", false)) {
    std::string uuid = str_or(m, "uuid");
    if (sent_uuids_.erase(uuid)) {
      unqueue(uuid);
      return;
    }
    if (!parent.empty()) return;
    std::string text;
    if (content.is_string()) text = content.get<std::string>();
    else if (content.is_array())
      for (auto& b : content)
        if (str_or(b, "type") == "text") text += str_or(b, "text");
    auto [k, clean] = clean_user_text(text);
    std::string by = harness_origin(m);
    if (k == ItemKind::Note || !by.empty()) {
      std::string note = k == ItemKind::Note ? util::trim(clean) : by;
      if (!note.empty()) add_note(note);
      if (!busy) {
        busy = true;
        busy_since = util::now();
      }
      return;
    }
    if (util::trim(clean).empty()) return;
    if (on_remote_prompt && on_remote_prompt(util::trim(clean))) return;
    track_auto(util::trim(clean));
    retired = false, retired_to.clear();
    Item it;
    it.kind = ItemKind::User;
    it.text = clean;
    it.ts = ts;
    it.remote = true;
    it.uuid = uuid;
    add_item(std::move(it));
    if (agents.empty()) agents_stop.clear();
    if (!busy) {
      busy = true;
      busy_since = util::now();
    }
    return;
  }

  auto add_user_text = [&](const std::string& raw, std::vector<std::string> imgs) {
    if (!from_history) return;
    auto [k, text] = clean_user_text(raw);
    if (std::string by = harness_origin(m); !by.empty() && k == ItemKind::User) k = ItemKind::Note, text = by;
    if (text.empty() && imgs.empty()) return;
    Item it;
    it.kind = k;
    it.text = text;
    it.uuid = str_or(m, "uuid");
    it.ts = ts;
    it.images = std::move(imgs);
    if (!parent.empty()) return;
    add_item(std::move(it));
  };

  if (content.is_string()) {
    add_user_text(content.get<std::string>(), {});
    return;
  }
  if (!content.is_array()) return;
  std::string text;
  std::vector<std::string> imgs;
  for (auto& b : content) {
    std::string bt = str_or(b, "type");
    if (bt == "tool_result") {
      std::string tid = str_or(b, "tool_use_id");
      auto f = tool_by_id_.find(tid);
      if (f == tool_by_id_.end()) continue;
      auto& t = tools[f->second];
      t.has_result = true;
      t.is_error = b.value("is_error", false);
      t.result = result_text(b["content"]);
      if (b["content"].is_array()) {
        int n = 0;
        for (auto& c : b["content"]) {
          if (str_or(c, "type") != "image" || !c.contains("source")) continue;
          std::string data = unb64(str_or(c["source"], "data"));
          if (data.empty()) continue;
          std::string mt = str_or(c["source"], "media_type");
          std::string dir = util::home() + "/.cache/ccdesk/toolimg";
          util::mkdirs(dir);
          std::string p = dir + "/" + t.id + "-" + std::to_string(n++) + (mt == "image/jpeg" ? ".jpg" : mt == "image/webp" ? ".webp" : ".png");
          if (!util::exists(p)) util::write_file(p, data);
          t.images.push_back(p);
        }
      }
      if (t.result.size() > 60000) t.result = t.result.substr(0, 60000) + "\n… (truncated)";
      t.t_end = from_history ? ts : util::now();
      if (m.contains("tool_use_result")) t.extra = m["tool_use_result"];
      else if (m.contains("toolUseResult")) t.extra = m["toolUseResult"];
      items[t.item].version++;
      if (!t.is_error) tool_artifact(t);
    } else if (bt == "text") {
      text += str_or(b, "text");
    } else if (bt == "image") {
      std::string p = "[image]";
      if (from_history && b.contains("source") && b["source"].is_object() && str_or(b["source"], "type") == "base64") {
        std::string mt = str_or(b["source"], "media_type"), dir = util::home() + "/.cache/ccdesk/msgimg";
        std::string f = dir + "/" + str_or(m, "uuid") + "-" + std::to_string(imgs.size()) + (mt == "image/jpeg" ? ".jpg" : mt == "image/webp" ? ".webp" : mt == "image/gif" ? ".gif" : ".png");
        util::mkdirs(dir);
        if (!util::exists(f))
          if (std::string data = unb64(str_or(b["source"], "data")); !data.empty()) util::write_file(f, data);
        if (util::exists(f)) p = f;
      }
      imgs.push_back(p);
    }
  }
  if (imgs.empty() && text.rfind("[Request interrupted by user", 0) == 0) {
    add_note("Stopped", ItemKind::Note);
    return;
  }
  if (!text.empty() || !imgs.empty()) {
    add_user_text(text, imgs);
  }
}

void Session::handle_result(json& m) {
  busy = false;
  interrupt_at = 0;
  status.clear();
  thinking_est = 0;
  for (auto& it : items) it.streaming = false;
  live = live_msg = Tokens{};
  live_mid.clear();
  auto& u = m["usage"];
  if (u.is_object()) {
    tok.input += u.value("input_tokens", 0.0);
    tok.output += u.value("output_tokens", 0.0);
    tok.cache_read += u.value("cache_read_input_tokens", 0.0);
    tok.cache_write += u.value("cache_creation_input_tokens", 0.0);
  }
  tok.api_ms += m.value("duration_api_ms", 0.0);
  double c = m.value("total_cost_usd", 0.0);
  double& lc = last_cost_;
  if (c >= lc) tok.cost += c - lc;
  lc = c;
  tok.turns++;
  for (auto& it : items)
    if (it.queued && it.priority != "later") it.queued = false;
  if (m.value("is_error", false) || str_or(m, "subtype", "success") != "success") {
    std::string r = str_or(m, "result");
    if (r.empty() && m.contains("errors")) r = m["errors"].dump();
    std::string st = str_or(m, "subtype");
    bool diag = r.find("[ede_diagnostic]") != std::string::npos;
    if (st != "error_during_execution" || (!r.empty() && !diag))  // interrupts report this; not a real error
      add_note(r.empty() ? "Turn ended: " + st : r, ItemKind::Error);
  }
  has_history = true;
  refresh_context();
  if (on_turn_done) on_turn_done();
}

// Claude Code still asks about some things in Bypass
bool Session::skip_asking() {
  if (perm_mode != "bypassPermissions") return false;
  for (size_t i = perms.size(); i-- > 0;)
    if (perms[i].tool != "AskUserQuestion" && perms[i].tool != "ExitPlanMode") answer_perm(i, true);
  return perms.empty();
}

void Session::handle_control_request(json& m) {
  std::string rid = str_or(m, "request_id");
  auto& r = m["request"];
  std::string st = str_or(r, "subtype");
  if (st == "can_use_tool") {
    PermRequest p;
    p.req_id = rid;
    p.tool = str_or(r, "tool_name");
    p.tool_use_id = str_or(r, "tool_use_id");
    p.input = r.value("input", json::object());
    p.suggestions = r.value("permission_suggestions", json::array());
    p.blocked_path = str_or(r, "blocked_path");
    p.title = str_or(r, "title");
    p.description = str_or(r, "description", str_or(r, "decision_reason"));
    p.ts = util::now();
    perms.push_back(std::move(p));
    if (!skip_asking()) unread++;
    return;
  }
  if (st == "hook_callback") {
    json ok = {{"type", "control_response"},
               {"response", {{"subtype", "success"}, {"request_id", rid}, {"response", hook(r.value("input", json::object()))}}}};
    if (proc_) proc_->write_line(ok.dump(-1, ' ', false, json::error_handler_t::replace));
    return;
  }
  // answer, or the CLI waits
  json resp = {{"type", "control_response"},
               {"response", {{"subtype", "error"}, {"request_id", rid}, {"error", "not supported by CCDesk"}}}};
  if (proc_) proc_->write_line(resp.dump());
}

void Session::set_remote(bool on) {
  rc_wanted = on;
  if (!alive) return;
  if (on && (rc_pending || !rc_url.empty())) return;
  rc_pending = on;
  request("remote_control", {{"enabled", on}}, [this, on](const json& r, const std::string& e) {
    rc_pending = false;
    if (!e.empty()) {
      add_note("Remote Control: " + e, ItemKind::Error);
      rc_wanted = false;
      return;
    }
    if (on) {
      rc_url = r.value("session_url", std::string());
      add_note("Remote Control on: continue this session from your phone or claude.ai/code.");
    } else {
      rc_url.clear();
      rc_state.clear();
    }
  });
}

void Session::reconnect_remote() {
  if (!alive) return;
  rc_pending = true;
  request("remote_control", {{"enabled", false}}, [this](const json&, const std::string&) {
    rc_url.clear();
    rc_state.clear();
    rc_pending = false;
    set_remote(true);
  });
}

void Session::track_auto(const std::string& text) {
  if (text.rfind("/goal", 0) == 0) {
    std::string g = util::trim(text.substr(5));
    if (g == "clear") goal.clear(), goal_reason.clear(), goal_iter = 0, goal_paused = false;
    else if (!g.empty()) goal = g, goal_reason.clear(), goal_iter = 0, goal_paused = false;
  } else if (text.rfind("/loop ", 0) == 0) {
    loop = text;
  }
}

// a goal keeps a turn from ending
void Session::pause_goal() {
  if (goal.empty() || !alive) return;
  std::string g = goal;
  send("/goal clear", busy ? "next" : "", {}, true, false);
  carry_goal = g;
}

void Session::resume_auto() {
  std::string g = carry_goal, l = carry_loop;
  carry_goal.clear(), carry_loop.clear();
  if (!g.empty() && goal.empty()) send("/goal " + g, "later");
  if (!l.empty() && loop.empty()) send(l, "later");
}

void Session::send(const std::string& text, const std::string& priority, const std::vector<std::string>& images,
                   bool should_query, bool show) {
  if (!proc_ || !alive) return;
  std::string uuid = util::uuid4();
  if (text.starts_with("/goal") || text.starts_with("/loop")) auto_before_[uuid] = {goal, loop};
  track_auto(text);
  if (should_query && retired) retired = false, retired_to.clear();
  if (show && agents.empty() && !text.starts_with("[CCDesk]")) agents_stop.clear();
  json content = json::array();
  for (auto& p : images) {
    auto data = util::read_file(p);
    std::string mt = media_type(p);
    if (!data || mt.empty()) continue;
    content.push_back({{"type", "image"}, {"source", {{"type", "base64"}, {"media_type", mt}, {"data", b64(*data)}}}});
  }
  content.push_back({{"type", "text"}, {"text", text}});
  json msg = {{"type", "user"},
              {"message", {{"role", "user"}, {"content", content}}},
              {"parent_tool_use_id", nullptr},
              {"session_id", ""},
              {"origin", {{"kind", "human"}}}};
  msg["uuid"] = uuid;
  sent_uuids_.insert(uuid);
  bool was_busy = busy;
  if (was_busy && !priority.empty()) msg["priority"] = priority;
  if (!should_query) msg["shouldQuery"] = false;
  proc_->write_line(msg.dump(-1, ' ', false, json::error_handler_t::replace));  // tool output can cut a UTF-8 char
  if (show) {
    Item it;
    it.kind = ItemKind::User;
    it.text = text;
    it.images = images;
    it.queued = was_busy;
    it.priority = was_busy ? priority : "";
    it.uuid = uuid;
    it.snap = pending_snap;
    add_item(std::move(it));
  }
  if (should_query && !was_busy) {
    busy = true;
    busy_since = util::now();
  }
  suggestions.clear();
}

// the rows stay: other things point at them by number
void Session::cut(size_t from) {
  for (size_t i = from; i < items.size(); i++) {
    Item& it = items[i];
    if (auto b = auto_before_.find(it.uuid); b != auto_before_.end()) {
      goal = b->second.first, loop = b->second.second;
      auto_before_.clear();
    }
    if (it.tool >= 0 && it.tool < (int)tools.size()) {
      for (auto& t : tools)
        if (t.parent == tools[it.tool].id && !t.id.empty() && &t != &tools[it.tool]) tool_by_id_.erase(t.id), t = ToolCall{}, t.has_result = true;
      auto& t = tools[it.tool];
      tool_by_id_.erase(t.id), tasks.erase(t.id);
      t = ToolCall{}, t.has_result = true;
    }
    double ts = it.ts;
    int v = it.version;
    it = Item{};
    it.kind = ItemKind::Note, it.ts = ts, it.version = v + 1;
  }
  std::erase_if(artifacts, [&](const Artifact& a) { return a.item >= (int)from; });
  perms.clear(), suggestions.clear(), bg_ended.clear(), after_reset.clear();
  stream_blocks_.clear(), final_count_.clear(), partial_tool_.clear(), cur_msg_.clear(), sent_uuids_.clear();
}

void Session::withdraw(const std::string& uuid, std::function<void(bool)> done) {
  auto gone = [this, uuid, done](bool ok) {
    withdrawing_.erase(uuid);
    if (ok) {
      sent_uuids_.erase(uuid);
      if (auto b = auto_before_.find(uuid); b != auto_before_.end()) goal = b->second.first, loop = b->second.second;
      for (auto it = items.rbegin(); it != items.rend(); ++it)
        if (it->uuid == uuid) {
          double ts = it->ts;
          int v = it->version;
          *it = Item{};
          it->kind = ItemKind::Note, it->ts = ts, it->version = v + 1;
          break;
        }
    } else {
      unqueue(uuid);
    }
    if (done) done(ok);
  };
  if (!proc_ || !alive) return gone(true);
  if (!withdrawing_.insert(uuid).second) return;
  request("cancel_async_message", {{"message_uuid", uuid}},
          [gone](const json& r, const std::string& e) { gone(e.empty() && r.is_object() && r.value("cancelled", false)); });
}

void Session::request(const std::string& subtype, json extra, Callback cb) {
  if (!proc_ || !alive) {
    if (cb) cb(json::object(), "session is not running");
    return;
  }
  std::string rid = "ccd_" + std::to_string(next_req_++);
  extra["subtype"] = subtype;
  pending_[rid] = std::move(cb);
  proc_->write_line(json{{"type", "control_request"}, {"request_id", rid}, {"request", extra}}.dump());
}

// ---------------------------------------------------------------------------

std::string Session::model_of_agent(const std::string& type, const std::string& asked) const {
  std::string own = model_resolved.empty() ? model : model_resolved;
  if (!asked.empty()) return asked;
  if (auto l = init.find("agents"); l != init.end() && l->is_array())
    for (auto& a : *l)
      if (str_or(a, "name") == type) {
        std::string m = str_or(a, "model");
        if (m == "inherit") return own;
        if (!m.empty()) return m;
      }
  return subagent_model.empty() ? own : subagent_model;
}

json Session::hook(const json& in) {
  std::string ev = str_or(in, "hook_event_name"), aid = str_or(in, "agent_id"), tool = str_or(in, "tool_name");
  if (ev == "SubagentStart" && !aid.empty()) {
    std::string type = str_or(in, "agent_type");
    auto& a = agents[aid] = {type, model_of_agent(type, ""), 0, util::now(), -1};
    for (auto it = spawning.begin(); it != spawning.end(); ++it)
      if (it->type == type) {
        a.model = it->model;
        spawning.erase(it);
        break;
      }
  }
  if (ev == "SubagentStop") agents.erase(aid);
  if (ev != "PreToolUse") return json::object();
  if (agents_stop_until > 0 && util::now() > agents_stop_until) agents_stop.clear(), agents_stop_until = 0;
  auto answer = [](json o) {
    o["hookEventName"] = "PreToolUse";
    return json{{"hookSpecificOutput", o}};
  };
  auto deny = [&](const std::string& why) { return answer({{"permissionDecision", "deny"}, {"permissionDecisionReason", why}}); };

  bool spawn = tool == "Agent" || tool == "Task" || tool == "Workflow";
  if (spawn && may_spawn) {
    json a = in.value("tool_input", json::object());
    std::string type = str_or(a, "subagent_type", "general-purpose"), m = model_of_agent(type, str_or(a, "model"));
    if (auto why = may_spawn(m); !why.empty()) return deny(why);
    if (tool != "Workflow") spawning.push_back({type, m, 0, util::now(), -1});
  }
  if (aid.empty() || agents_stop.empty() || tool == "StructuredOutput" || tool == "SubagentHandback" || tool == "SendMessage") return json::object();
  auto f = agents.find(aid);
  if (f == agents.end()) f = agents.emplace(aid, Subagent{str_or(in, "agent_type"), model_of_agent(str_or(in, "agent_type"), ""), 0, util::now(), -1}).first;
  int n = ++f->second.told;
  std::string say = "[CCDesk] " + agents_stop +
                    " You are a subagent: wrap up now. Finish only an edit you are in the middle of, so nothing is left half made, "
                    "start nothing new, and reply with your final report: what you found or changed (with file:line), what is still "
                    "open, and that you were stopped early for this reason.";
  if (n == 0) return answer({{"additionalContext", say}});
  if (n >= 6) return deny(say + " This call was not run. Reply with the report.");
  return json::object();
}

void Session::interrupt() {
  request("interrupt");
  status = "Stopping…";
  interrupt_at = util::now();
}

void Session::set_model(const std::string& m) {
  model = m;
  request("set_model", {{"model", m}}, [this](const json& r, const std::string& e) {
    if (e.empty()) {
      if (auto it = r.find("model"); it != r.end() && it->is_string()) model_resolved = *it;
    } else {
      add_note("Model change failed: " + e, ItemKind::Error);
    }
    refresh_context();
  });
}

void Session::set_effort(const std::string& e) {
  effort = e;
  request("apply_flag_settings", {{"settings", {{"effortLevel", e}}}}, [this](const json&, const std::string& err) {
    if (!err.empty()) add_note("Effort change failed: " + err, ItemKind::Error);
  });
}

void Session::set_perm_mode(const std::string& m) {
  request("set_permission_mode", {{"mode", m}}, [this, m](const json& r, const std::string& e) {
    if (!e.empty()) {
      add_note("Permission mode change failed: " + e, ItemKind::Error);
      return;
    }
    perm_mode = r.value("mode", m);
    skip_asking();
  });
}

void Session::ask_side(const std::string& question, const std::string& label,
                       std::function<void(const std::string&)> done) {
  Item it;
  it.kind = ItemKind::Side;
  it.label = label.empty() ? question : label;
  it.streaming = true;
  int idx = add_item(std::move(it));
  request("side_question", {{"question", question}}, [this, idx, done](const json& r, const std::string& e) {
    if (idx >= (int)items.size()) return;
    auto& item = items[idx];
    item.streaming = false;
    if (!e.empty()) item.text = "*Couldn't get an answer: " + e + "*";
    else if (r.value("response", json()).is_string()) item.text = r["response"].get<std::string>();
    else item.text = "*No answer (the session may be busy starting up).*";
    item.version++;
    if (done) done(e.empty() ? item.text : "");
  });
}

void Session::answer_perm(size_t idx, bool allow, bool always, const std::string& msg) {
  if (idx >= perms.size()) return;
  auto p = perms[idx];
  perms.erase(perms.begin() + (long)idx);
  json resp;
  if (allow) {
    json input = p.input;
    if (p.tool == "AskUserQuestion" && input.contains("questions")) {
      json answers = json::object();
      auto& qs = input["questions"];
      for (size_t qi = 0; qi < qs.size(); qi++) {
        std::string ans;
        auto& opts = qs[qi]["options"];
        for (int oi : p.picks[(int)qi])
          if (oi < (int)opts.size()) ans += (ans.empty() ? "" : ", ") + str_or(opts[oi], "label");
        if (!util::trim(p.other[(int)qi]).empty()) ans += (ans.empty() ? "" : ", ") + util::trim(p.other[(int)qi]);
        answers[str_or(qs[qi], "question")] = ans;
      }
      input["answers"] = answers;
    }
    resp = {{"behavior", "allow"}, {"updatedInput", input}};
    if (always && p.suggestions.is_array() && !p.suggestions.empty()) resp["updatedPermissions"] = p.suggestions;
  } else {
    resp = {{"behavior", "deny"}, {"message", msg.empty() ? "The user declined this action." : msg}};
  }
  if (proc_)
    proc_->write_line(
        json{{"type", "control_response"},
             {"response", {{"subtype", "success"}, {"request_id", p.req_id}, {"response", resp}}}}
            .dump());
}

void Session::refresh_context() {
  ctx_asked = util::now();
  request("get_context_usage", json::object(), [this](const json& r, const std::string& e) {
    if (e.empty()) context = r, ctx_tries = 0;
  });
}

static bool is_model(const std::string& l) {
  for (auto e : {".glb", ".gltf", ".stl", ".step", ".stp"})
    if (util::ends_with(l, e)) return true;
  return false;
}

void Session::detect_artifacts(int ii) {
  const std::string& s = items[ii].text;
  std::erase_if(artifacts, [&](auto& a) { return a.item == ii && a.path.empty(); });
  size_t pos = 0;
  while ((pos = s.find("```", pos)) != std::string::npos) {
    size_t eol = s.find('\n', pos);
    if (eol == std::string::npos) break;
    std::string lang = util::lower(util::trim(s.substr(pos + 3, eol - pos - 3)));
    size_t end = s.find("\n```", eol);
    if (end == std::string::npos) break;
    std::string body = s.substr(eol + 1, end - eol - 1);
    if (lang == "html" || lang == "svg" || lang == "mermaid") {
      if (lang != "html" || body.find("<html") != std::string::npos || body.find("<body") != std::string::npos ||
          body.find("<script") != std::string::npos || body.size() > 400) {
        Artifact a;
        a.kind = lang;
        a.content = body;
        a.item = ii;
        a.ts = util::now();
        std::string t = between(body, "title");
        a.title = !t.empty() ? t : lang == "svg" ? "SVG image" : lang == "mermaid" ? "Diagram" : "HTML page";
        artifacts.push_back(std::move(a));
      }
    }
    pos = end + 4;
  }
}

void Session::add_file_artifact(const std::string& path, const std::string& kind, int item) {
  for (auto& a : artifacts)
    if (a.path == path) {
      a.ts = util::now();
      a.item = item;
      return;
    }
  Artifact a;
  a.kind = kind;
  a.path = path;
  a.title = util::basename(path);
  a.item = item;
  a.ts = util::now();
  artifacts.push_back(std::move(a));
}

std::string file_kind(const std::string& path) {
  std::string l = util::lower(path);
  if (util::ends_with(l, ".html") || util::ends_with(l, ".htm")) return "html";
  if (util::ends_with(l, ".svg")) return "svg";
  if (util::ends_with(l, ".md")) return "md";
  if (util::ends_with(l, ".pdf")) return "pdf";
  if (is_model(l)) return "model";
  return media_type(l).empty() ? "file" : "image";
}

std::vector<std::string> Session::sent_files(const ToolCall& t) const {
  std::vector<std::string> out;
  auto f = t.input.find("files");
  if (f == t.input.end() || !f->is_array()) return out;
  for (auto& v : *f) {
    if (!v.is_string() || v.get<std::string>().empty()) continue;
    std::string p = v;
    if (p[0] == '~') p = util::home() + p.substr(1);
    else if (p[0] != '/' && !(p.size() > 1 && p[1] == ':')) p = cwd + "/" + p;
    out.push_back(p);
  }
  return out;
}

void Session::tool_artifact(ToolCall& t) {
  if (t.name == "SendUserFile") {
    for (auto& p : sent_files(t))
      if (util::exists(p)) add_file_artifact(p, file_kind(p), t.item);
    return;
  }
  {
    static const std::regex url(R"(https://claude\.ai/[A-Za-z0-9_/\-]*artifact[A-Za-z0-9_/\-]*)");
    std::string hay = t.result.substr(0, 20000);
    if (hay.find("https://claude.ai/") == std::string::npos) hay.clear();
    for (std::sregex_iterator it(hay.begin(), hay.end(), url), e; it != e; ++it) {
      std::string u = it->str();
      if (std::any_of(artifacts.begin(), artifacts.end(), [&](const Artifact& a) { return a.path == u; })) continue;
      Artifact a;
      a.kind = "link";
      a.path = u;
      a.title = t.input.contains("title") && t.input["title"].is_string() ? t.input["title"].get<std::string>() : "Published artifact";
      a.item = t.item;
      a.ts = util::now();
      artifacts.push_back(std::move(a));
    }
  }
  if (t.name == "Bash") {
    std::string hay = str_or(t.input, "command").substr(0, 20000) + "\n" + t.result.substr(0, 20000);
    for (auto p : util::path_tokens(hay, {".html", ".htm", ".svg", ".pdf", ".png", ".jpg", ".jpeg", ".glb", ".gltf", ".stl", ".step", ".stp"}, 12)) {
      if (p[0] == '~') p = util::home() + p.substr(1);
      struct stat st;
      if (stat(p.c_str(), &st) != 0 || !S_ISREG(st.st_mode) || util::now() - st.st_mtime > 600) continue;  // only fresh files
      std::string l = util::lower(p);
      add_file_artifact(p, is_model(l) ? "model" : util::ends_with(l, ".pdf") ? "pdf" : util::ends_with(l, ".svg") ? "svg" : util::ends_with(l, "htm") || util::ends_with(l, "html") ? "html" : "image", t.item);
    }
    return;
  }
  if (t.name != "Write" && t.name != "Edit" && t.name != "MultiEdit" && t.name != "NotebookEdit") return;
  std::string path = str_or(t.input, "file_path");
  if (path.empty()) return;
  std::string l = util::lower(path), kind;
  if (util::ends_with(l, ".html") || util::ends_with(l, ".htm")) kind = "html";
  else if (util::ends_with(l, ".svg")) kind = "svg";
  else if (util::ends_with(l, ".md")) kind = "md";
  else if (is_model(l)) kind = "model";
  else if (!media_type(l).empty()) kind = "image";
  else return;
  add_file_artifact(path, kind, t.item);
}

namespace {
bool hist_keep(const json& m, std::string& custom_title, std::string& ai_title) {
  std::string t = m.value("type", std::string());
  if (t == "custom-title") custom_title = m.value("customTitle", custom_title);
  else if (t == "ai-title") ai_title = m.value("aiTitle", ai_title);
  else if (t == "summary" && ai_title.empty()) ai_title = m.value("summary", std::string());
  if (t == "attachment") return m.contains("attachment") && m["attachment"].is_object() && m["attachment"].value("type", std::string()) == "goal_status";
  if (t != "user" && t != "assistant" && t != "system") return false;
  if (m.value("isSidechain", false)) return false;
  if (t == "system") return m.value("subtype", std::string()) == "compact_boundary";
  if (m.value("isMeta", false) || m.value("isCompactSummary", false)) return false;
  return true;
}
}  // namespace

struct Session::HistLoad {
  std::mutex m;
  std::deque<json> lines;
  bool done = false;
  std::string custom_title, ai_title;
};

void Session::hist_apply(json& m) {
  std::string t = str_or(m, "type");
  if (t == "system") {
    Item it;
    it.kind = ItemKind::Compact;
    it.text = "Conversation compacted";
    it.ts = util::parse_iso(str_or(m, "timestamp"));
    add_item(std::move(it));
    return;
  }
  if (t == "attachment") {
    auto& a = m["attachment"];
    goal = a.contains("met") && a["met"] == true ? "" : str_or(a, "condition");
    return;
  }
  if (t == "assistant") handle_assistant(m, true);
  else handle_user(m, true);
  if (cwd.empty()) cwd = plat::norm(str_or(m, "cwd"));
}

void Session::hist_finish(const std::string& custom_title, const std::string& ai_title) {
  std::string tt = !custom_title.empty() ? custom_title : ai_title;
  if (!tt.empty()) title = tt;
  has_history = true;
  for (auto& it : items) it.streaming = false;
  unread = 0;
}

void Session::load_history(const std::string& path) {
  std::ifstream f(path);
  if (!f) return;
  std::string line, custom_title, ai_title;
  while (std::getline(f, line)) {
    if (line.empty()) continue;
    json m = json::parse(line, nullptr, false);
    if (m.is_discarded() || !hist_keep(m, custom_title, ai_title)) continue;
    hist_apply(m);
  }
  hist_finish(custom_title, ai_title);
}

void Session::load_history_async(const std::string& path) {
  std::error_code ec;
  if (std::filesystem::file_size(path, ec) < 8u << 20 || ec) {
    load_history(path);
    return;
  }
  hist_ = std::make_shared<HistLoad>();
  has_history = true;  // the process starts now and must --resume, not create a new session with this id
  std::thread([h = hist_, path] {
    std::ifstream f(path);
    std::string line, ct, at;
    std::vector<json> batch;
    auto flush = [&] {
      std::lock_guard l(h->m);
      for (auto& j : batch) h->lines.push_back(std::move(j));
      batch.clear();
    };
    while (f && std::getline(f, line)) {
      if (line.empty()) continue;
      json m = json::parse(line, nullptr, false);
      if (m.is_discarded() || !hist_keep(m, ct, at)) continue;
      batch.push_back(std::move(m));
      if (batch.size() >= 200) flush();
    }
    flush();
    std::lock_guard l(h->m);
    h->custom_title = ct, h->ai_title = at, h->done = true;
  }).detach();
}

bool Session::pump_history() {
  if (!hist_) return false;
  double t0 = util::now();
  while (util::now() - t0 < 0.012) {  // ~12 ms of work per frame
    json m;
    {
      std::lock_guard l(hist_->m);
      if (hist_->lines.empty()) {
        if (hist_->done) {
          hist_finish(hist_->custom_title, hist_->ai_title);
          hist_.reset();
          return false;
        }
        break;
      }
      m = std::move(hist_->lines.front());
      hist_->lines.pop_front();
    }
    hist_apply(m);
  }
  return true;
}
