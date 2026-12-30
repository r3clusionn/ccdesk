#pragma once
#include <atomic>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "util.h"

struct SessionMeta {
  bool handoff = false;
  std::string handoff_path;
  int account = -1;
  std::string model, effort;
  bool pinned = false;
  bool remote = false;
  std::string git_mode;
  std::vector<std::string> tags;
  std::string folder;
  bool archived = false;
  std::string auto_continue;
  std::string limit_how;
  json plan;
  std::vector<double> warned_for;
  std::string wrap_up;
  std::string perm;
  bool ultracode = false;
  int todo = -1;
  json tasks;
  int team = -1;
  int overnight_h = 0;
  double overnight_until = 0;
  bool nonstop = false;
  int msg_mode = -1;
  bool empty() const {
    return !handoff && handoff_path.empty() && account < 0 && model.empty() && effort.empty() && !pinned && !remote &&
           git_mode.empty() && tags.empty() && folder.empty() && !archived && auto_continue.empty() && wrap_up.empty() && perm.empty() && !ultracode && msg_mode < 0 && todo < 0 && tasks.empty() && team < 0 && overnight_h == 0 && overnight_until == 0 && !nonstop && limit_how.empty() && plan.is_null() && warned_for.empty();
  }
};

struct SessionInfo {
  std::string id, path, cwd, title, first_prompt;
  double mtime = 0;
  int64_t size = 0;
};

struct ProjectInfo {
  std::string path, name;
  double last_used = 0;
  bool exists = true;
};

struct TokCount {
  double input = 0, output = 0, cache_read = 0, cache_write = 0;
  int messages = 0;
  double c_input = 0, c_output = 0, c_read = 0, c_write = 0, c_web = 0;
  double unpriced = 0;
  double total() const { return input + output + cache_read + cache_write; }
  double cost() const { return c_input + c_output + c_read + c_write + c_web; }
  void add(const TokCount& o) {
    input += o.input;
    output += o.output;
    cache_read += o.cache_read;
    cache_write += o.cache_write;
    messages += o.messages;
    c_input += o.c_input;
    c_output += o.c_output;
    c_read += o.c_read;
    c_write += o.c_write;
    c_web += o.c_web;
    unpriced += o.unpriced;
  }
};

bool streak_auto_text(std::string_view text);

class TokenStats {
 public:
  std::map<std::string, std::map<std::string, TokCount>> days;
  std::map<std::string, TokCount> models;
  std::map<std::string, std::map<std::string, TokCount>> chats;
  double scanned_at = 0;
  bool scanning = false;

  bool chat(const std::string& id, std::map<std::string, TokCount>& out);
  void poke() { poke_ = true; }
  void start();
  void stop();
  std::set<std::string> typed_days();
  void snapshot(TokenStats& out);
  double counted_at();
  std::string own();
  void add_other(const std::string& name, const std::string& counts);
  std::vector<std::string> others;
  ~TokenStats() { stop(); }

 private:
  void run();
  void scan_file(const std::string& path);
  std::mutex mu_;
  struct Other {
    std::string name, counts;
    std::map<std::string, std::map<std::string, TokCount>> days;
    std::map<std::string, TokCount> models;
  };
  static bool read_counts(const std::string& text, Other& o, std::string& id);
  void load_others();
  std::string id_;
  std::map<std::string, Other> others_;
  std::set<std::string> typed_;
  std::thread thr_;
  std::atomic<bool> stop_{false}, poke_{false};
  struct FileState {
    int64_t offset = 0;
    std::string owner;
  };
  std::unordered_map<std::string, FileState> files_;
  std::unordered_set<std::string> seen_;
};

class Store {
 public:
  json cfg;
  std::map<std::string, SessionMeta> meta;
  std::vector<ProjectInfo> projects;
  TokenStats tokens;

  std::string config_path() const;
  void load();
  void save();
  SessionMeta& session_meta(const std::string& id) { return meta[id]; }

  void refresh_projects();
  void add_project(const std::string& path);
  void remove_project(const std::string& path);
  std::vector<SessionInfo> sessions_for(const std::string& project_path);
  std::vector<SessionInfo> sessions_of(const std::string& project);
  std::string transcript_path(const std::string& project_path, const std::string& session_id) const;
  void rename_session(const SessionInfo& s, const std::string& title);
  std::string chosen_name(const std::string& transcript) const;

  std::string handoff_dir(const std::string& project) const { return project + "/.claude/handoffs"; }

 private:
  std::unordered_map<std::string, SessionInfo> cache_;
};
