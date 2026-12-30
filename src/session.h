#pragma once
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "proc.h"
#include "util.h"

enum class ItemKind { User, Text, Thinking, Tool, Note, Error, Side, Local, Compact };

struct Item {
  ItemKind kind = ItemKind::Note;
  std::string text;
  std::string label;  // Side: the question; Note: small caption
  std::string msg_id;
  std::string uuid;
  std::string snap;
  std::string parent;
  int tool = -1;  // index into Session::tools (kind == Tool)
  bool streaming = false;
  bool queued = false;
  std::string priority;  // "next" / "later" for queued messages
  double ts = 0;
  int version = 0;  // bumped when text changes, for render caches
  std::vector<std::string> images;
  bool remote = false;
  std::shared_ptr<void> cache;
  bool narration = false;
  ItemKind shown() const { return narration ? ItemKind::Text : kind; }
};

std::pair<ItemKind, std::string> clean_user_text(const std::string& raw);
std::string harness_origin(const json& m);

struct ToolCall {
  std::string id, name, parent;
  json input = json::object();
  std::string partial;
  bool has_result = false, is_error = false;
  std::string result;
  json extra;  // tool_use_result
  std::vector<std::string> images;
  double t_start = 0, t_end = 0;
  std::vector<int> children;
  bool open = false;
  int item = -1;
};

struct PermRequest {
  std::string req_id, tool, tool_use_id, blocked_path, title, description;
  json input, suggestions;
  std::map<int, std::set<int>> picks;
  std::map<int, std::string> other;
  std::string feedback;
  double ts = 0;
};

struct Artifact {
  std::string title, kind, path, content;  // kind: html svg md image mermaid code
  int item = -1;
  double ts = 0;
};

struct BgTask {
  std::string id, description, status, kind;
  std::string tool;
  std::string agent;
  std::string parent;
  bool by_agent = false;
  double t0 = 0;
  bool running() const { return status == "running" || status == "pending" || status.empty(); }
  void ended() { if (running()) status = "stopped"; }
  double ts = 0;
  json last;
};

struct Subagent {
  std::string type, model;
  double ctx = 0;
  double since = 0;
  int told = -1;
};

struct Tokens {
  double input = 0, output = 0, cache_read = 0, cache_write = 0, cost = 0, api_ms = 0;
  int turns = 0;
  double total() const { return input + output + cache_read + cache_write; }
};

struct LaunchCfg {
  std::string claude;
  std::string config_dir;  // empty = ~/.claude
  std::string append_prompt;
  bool allow_bypass = true;
  std::vector<std::string> add_dirs;
  std::vector<std::string> extra_args;
  std::vector<std::string> extra_env;
};

std::string file_kind(const std::string& path);

class Session {
 public:
  using Callback = std::function<void(const json& resp, const std::string& err)>;

  std::string id, cwd, title;
  int account = 0;
  std::string model = "opus", model_resolved, effort = "medium", perm_mode = "default";
  bool ultracode = false;
  bool handoff = false;
  std::string handoff_path;

  bool alive = false, ready = false, busy = false;
  std::string status;  // "requesting", "compacting", retry text...
  double busy_since = 0, last_event = 0, interrupt_at = 0, rc_down_since = 0, rc_heal_at = 0;
  std::string fatal;
  int unread = 0;
  bool has_history = false;  // so --resume is valid
  std::string fork_from, fork_at;
  std::string snap_base;
  std::string redo_snap;
  std::string pending_snap;
  std::vector<std::pair<double, std::string>> bg_done;
  double last_busy_at = 0;
  int msg_mode = -1;  // -1 default, 0 just do it, 1 ask first, 2 look only, 3 quick answer
  double limited_until = 0;  // 0 = not limited
  std::vector<double> warned_for;
  std::string goal, goal_reason;
  int goal_iter = 0;
  bool goal_paused = false;
  std::string loop;
  std::string carry_goal, carry_loop;
  std::map<std::string, std::string> bg_live;  // id -> what
  struct BgEnd {
    std::string what, status, output;
  };
  std::vector<BgEnd> bg_ended;
  bool retired = false;  // handed its work to another session: stays quiet until you write here
  std::string retired_to;
  double retired_at = 0;
  void track_auto(const std::string& text);
  void pause_goal();
  void resume_auto();
  std::vector<std::string> after_reset;
  std::string limit_kind;  // five_hour / seven_day
  bool limit_dismissed = false;

  std::vector<Item> items;
  std::vector<ToolCall> tools;
  std::deque<PermRequest> perms;
  std::vector<Artifact> artifacts;
  void add_file_artifact(const std::string& path, const std::string& kind, int item);
  std::vector<std::string> sent_files(const ToolCall& t) const;
  std::map<std::string, BgTask> tasks;
  // subagents near a usage limit are told to report, through Claude Code's hooks
  std::map<std::string, Subagent> agents;
  std::vector<Subagent> spawning;
  std::string agents_stop;
  double agents_stop_until = 0;
  std::vector<double> agents_stopped_for;
  std::string subagent_model;
  std::function<std::string(const std::string& model)> may_spawn;
  json hook(const json& input);
  std::string model_of_agent(const std::string& type, const std::string& asked) const;
  json init = json::object();
  json init_msg = json::object();
  json context;
  json rate;
  Tokens tok;
  Tokens live;
  std::string live_mid;
  Tokens live_msg;
  double ctx_asked = 0;
  int ctx_tries = 0;
  double thinking_est = 0;
  std::string title_pending;
  std::string side_pending;
  std::vector<std::string> suggestions;

  bool rc_wanted = false;
  bool rc_pending = false;
  std::string rc_url, rc_state;  // session link; bridge state (ready/connected/...)
  double last_ctx = 0, last_api = 0;

  std::function<void(const json&)> on_rate;
  std::function<void()> on_turn_done;
  // return true to swallow it
  std::function<bool(const std::string&)> on_remote_prompt;

  ~Session();
  bool start(const LaunchCfg& cfg, std::string* err = nullptr);
  void stop();
  bool pump();  // true when anything changed

  void send(const std::string& text, const std::string& priority = "", const std::vector<std::string>& images = {},
            bool should_query = true, bool show = true);
  void request(const std::string& subtype, json extra = json::object(), Callback cb = nullptr);
  // done(false) = too late
  void withdraw(const std::string& uuid, std::function<void(bool)> done);
  void cut(size_t from);
  void reload_agents() { request("reload_skills"); }
  void interrupt();
  void set_model(const std::string& m);
  void set_effort(const std::string& e);
  void set_perm_mode(const std::string& m);
  bool skip_asking();
  void ask_side(const std::string& question, const std::string& label, std::function<void(const std::string&)> done = nullptr);
  void answer_perm(size_t idx, bool allow, bool always = false, const std::string& msg = "");
  void refresh_context();
  void set_remote(bool on);
  void reconnect_remote();

  void load_history(const std::string& jsonl_path);
  void load_history_async(const std::string& jsonl_path);
  bool pump_history();  // true while still loading
  bool loading() const { return (bool)hist_; }
  void hist_apply(json& m);
  void hist_finish(const std::string& custom_title, const std::string& ai_title);
  struct HistLoad;
  std::shared_ptr<HistLoad> hist_;
  void add_note(const std::string& text, ItemKind kind = ItemKind::Note);


 private:
  void handle(json& m);
  void handle_system(json& m);
  void handle_stream(json& m);
  void handle_assistant(json& m, bool from_history = false);
  void live_usage(const std::string& mid, const json& u);
  void handle_user(json& m, bool from_history = false);
  void unqueue(const std::string& uuid);
  void handle_result(json& m);
  void handle_control_request(json& m);
  int add_item(Item it);
  int tool_index(const std::string& id, const std::string& name, const std::string& parent);
  void detect_artifacts(int item_idx);
  void tool_artifact(ToolCall& t);

  std::unique_ptr<Proc> proc_;
  int next_req_ = 1;
  std::unordered_map<std::string, Callback> pending_;
  std::unordered_map<std::string, int> tool_by_id_;
  // streaming: msg id -> (block index -> item index)
  std::unordered_map<std::string, std::map<int, int>> stream_blocks_;
  std::unordered_map<std::string, int> final_count_;
  std::unordered_map<int, std::string> partial_tool_;  // item -> tool id for input_json_delta
  std::unordered_map<std::string, std::string> cur_msg_;  // parent tool id -> streaming message id
  std::set<std::string> seen_usage_;
  double last_cost_ = 0;
  std::set<std::string> sent_uuids_;
  std::set<std::string> withdrawing_;
  std::map<std::string, std::pair<std::string, std::string>> auto_before_;
};
