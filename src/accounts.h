#pragma once
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "proc.h"
#include "util.h"

constexpr int kMaxAccounts = 5;

struct Billing {
  std::string cycle = "monthly";  // monthly / annual
  double price = 0;  // per cycle, user-entered
  int day_override = 0;  // 0 = from the subscription's start
  std::string note;
};

struct Usage {
  bool known = false, logged_in = false, fetching = false;
  std::string email, org, plan, error;
  double five = -1, five_reset = 0;  // percent 0..100, unix time
  double week = -1, week_reset = 0;
  std::vector<std::pair<std::string, double>> extra_windows;
  bool extra_usage = false;
  json breakdown;
  double fetched = 0;
  std::string account_uuid, billing_type;
  double sub_created = 0;
};

struct Account {
  std::string name, dir;  // empty = ~/.claude
  int color = 0;
  std::string picture;
  Billing billing;
  Usage usage;

  std::string config_dir() const { return dir; }  // for CLAUDE_CONFIG_DIR ("" = default)
  std::string key() const { return dir.empty() ? "default" : util::basename(dir); }
  std::string real_dir() const { return dir.empty() ? util::home() + "/.claude" : dir; }
  std::string global_json() const { return dir.empty() ? util::home() + "/.claude.json" : dir + "/.claude.json"; }
  double next_charge() const;  // 0 if unknown
};

class Accounts {
 public:
  std::vector<Account> list;
  int active = 0;

  void load(const json& cfg);
  json save() const;
  int add();  // -1 when there are five already
  bool forget(int i);  // keeps its folder and login
  void ensure_setup();
  void read_local_info(int i);
  void poll(int i);
  void poll_all();
  bool pump();  // true when something changed
  void login(int i);
  void logout(int i);
  void apply_rate(int i, const json& rate_info);
  int find_by_uuid(const std::string& uuid) const;

 private:
  struct Fetch {
    std::unique_ptr<Proc> proc;
    double started = 0;
    bool got_init = false;
  };
  std::map<int, Fetch> fetches_;
  double last_poll_ = 0;
};

extern const unsigned int kAccountColors[];
