#include "accounts.h"

#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <ctime>

const unsigned int kAccountColors[] = {0xFFF2A27A, 0xFF8BC7A1, 0xFFE0A0D8, 0xFF7FB4F0, 0xFFE9CD6B};  // ABGR

namespace {
std::string str_or(const json& j, const char* k, const std::string& d = "") {
  auto it = j.find(k);
  return (it != j.end() && it->is_string()) ? it->get<std::string>() : d;
}
}  // namespace

double Account::next_charge() const {
  int day = billing.day_override;
  struct tm anchor{};
  bool have_anchor = false;
  if (usage.sub_created > 0) {
    time_t t = (time_t)usage.sub_created;
    localtime_r(&t, &anchor);
    have_anchor = true;
    if (day == 0) day = anchor.tm_mday;
  }
  if (day == 0) return 0;
  time_t nowt = time(nullptr);
  struct tm n;
  localtime_r(&nowt, &n);
  auto make = [&](int year, int mon) {
    struct tm c{};
    c.tm_year = year;
    c.tm_mon = mon;
    // clamp to the month's length (e.g. the 31st in February)
    static const int dm[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int y = year + 1900, len = dm[((mon % 12) + 12) % 12];
    if ((mon % 12) == 1 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) len = 29;
    c.tm_mday = day > len ? len : day;
    c.tm_hour = 12;
    c.tm_isdst = -1;
    return (double)mktime(&c);
  };
  if (billing.cycle == "annual" && have_anchor) {
    for (int y = n.tm_year; y < n.tm_year + 3; y++) {
      double t = make(y, anchor.tm_mon);
      if (t > nowt) return t;
    }
    return 0;
  }
  double t = make(n.tm_year, n.tm_mon);
  if (t <= nowt) t = make(n.tm_year + (n.tm_mon == 11), (n.tm_mon + 1) % 12);
  return t;
}

void Accounts::load(const json& cfg) {
  list.clear();
  if (cfg.contains("accounts") && cfg["accounts"].is_array()) {
    for (auto& a : cfg["accounts"]) {
      Account acc;
      acc.name = str_or(a, "name");
      acc.dir = util::expand(str_or(a, "dir"));
      acc.color = a.value("color", (int)list.size());
      acc.picture = util::expand(str_or(a, "picture"));
      if (a.contains("billing")) {
        auto& b = a["billing"];
        acc.billing.cycle = str_or(b, "cycle", "monthly");
        acc.billing.price = b.value("price", 0.0);
        acc.billing.day_override = b.value("day", 0);
        acc.billing.note = str_or(b, "note");
      }
      list.push_back(std::move(acc));
    }
  }
  if ((int)list.size() > kMaxAccounts) list.resize(kMaxAccounts);
  if (list.empty()) {
    list.emplace_back();
    list[0].name = "Account 1";
  }
  active = cfg.value("active_account", 0);
  if (active < 0 || active >= (int)list.size()) active = 0;
}

json Accounts::save() const {
  json arr = json::array();
  for (auto& a : list) {
    arr.push_back({{"name", a.name},
                   {"dir", util::tilde(a.dir)},
                   {"color", a.color},
                   {"billing",
                    {{"cycle", a.billing.cycle},
                     {"price", a.billing.price},
                     {"day", a.billing.day_override},
                     {"note", a.billing.note}}}});
    if (!a.picture.empty()) arr.back()["picture"] = util::tilde(a.picture);
  }
  return arr;
}

int Accounts::add() {
  if ((int)list.size() >= kMaxAccounts) return -1;
  auto used = [&](const std::string& d) { return std::any_of(list.begin(), list.end(), [&](const Account& a) { return a.dir == d; }); };
  int n = 2;
  std::string dir;
  do dir = util::home() + "/.claude-acct" + std::to_string(n++);
  while (used(dir));
  Account a;
  a.dir = dir;
  a.name = "Account " + std::to_string(list.size() + 1);
  for (int c = 0; c < kMaxAccounts; c++)
    if (std::none_of(list.begin(), list.end(), [&](const Account& o) { return o.color == c; })) {
      a.color = c;
      break;
    }
  list.push_back(std::move(a));
  return (int)list.size() - 1;
}

bool Accounts::forget(int i) {
  if (i <= 0 || i >= (int)list.size()) return false;
  fetches_.clear();
  list.erase(list.begin() + i);
  if (active == i) active = 0;
  else if (active > i) active--;
  return true;
}

void Accounts::ensure_setup() {
  std::string main = util::home() + "/.claude";
  const char* shared_dirs[] = {"projects", "skills", "agents", "commands", "output-styles", "plugins",
                               "file-history", "plans", "todos", "hooks"};
  const char* shared_files[] = {"settings.json", "CLAUDE.md", "keybindings.json", "history.jsonl"};
  for (auto d : shared_dirs) util::mkdirs(main + "/" + d);

  auto main_json = util::read_json(util::home() + "/.claude.json");
  for (auto& a : list) {
    if (a.dir.empty()) continue;
    util::mkdirs(a.dir);
    chmod(a.dir.c_str(), 0700);
    auto link = [&](const std::string& name) {
      std::string target = main + "/" + name, at = a.dir + "/" + name;
      if (plat::link_exists(at)) return;  // never clobber something already there
      if (!util::exists(target)) return;
      plat::link(target, at);
    };
    for (auto d : shared_dirs) link(d);
    for (auto f : shared_files) link(f);

    // user MCP servers live in .claude.json, which isn't linked
    if (main_json && main_json->contains("mcpServers")) {
      auto acc_json = util::read_ojson(a.global_json()).value_or(ojson::object());
      ojson servers = ojson::parse((*main_json)["mcpServers"].dump());
      if (!acc_json.contains("mcpServers") || acc_json["mcpServers"] != servers) {
        acc_json["mcpServers"] = servers;
        util::write_json(a.global_json(), acc_json);
        chmod(a.global_json().c_str(), 0600);
      }
    }
  }
  for (int i = 0; i < (int)list.size(); i++) read_local_info(i);
}

void Accounts::read_local_info(int i) {
  auto& a = list[i];
  auto j = util::read_json(a.global_json());
  if (!j || !j->contains("oauthAccount") || !(*j)["oauthAccount"].is_object()) return;
  auto& oa = (*j)["oauthAccount"];
  a.usage.account_uuid = str_or(oa, "accountUuid");
  if (a.usage.email.empty()) a.usage.email = str_or(oa, "emailAddress");
  if (a.usage.org.empty()) a.usage.org = str_or(oa, "organizationName");
  a.usage.billing_type = str_or(oa, "billingType");
  a.usage.sub_created = util::parse_iso(str_or(oa, "subscriptionCreatedAt"));
}

int Accounts::find_by_uuid(const std::string& uuid) const {
  for (int i = 0; i < (int)list.size(); i++)
    if (!uuid.empty() && list[i].usage.account_uuid == uuid) return i;
  return -1;
}

void Accounts::poll(int i) {
  if (i < 0 || i >= (int)list.size() || fetches_.count(i)) return;
  std::string claude = util::find_exe("claude");
  if (claude.empty()) return;
  Fetch f;
  f.proc = std::make_unique<Proc>();
  std::vector<std::string> argv = {claude, "-p", "--output-format", "stream-json", "--verbose", "--input-format",
                                   "stream-json", "--strict-mcp-config", "--setting-sources", "",
                                   "--no-session-persistence"};
  std::vector<std::string> env = {"CLAUDE_CONFIG_DIR=" + list[i].config_dir(), "CLAUDECODE="};
  if (!f.proc->start(argv, env, util::home())) return;
  f.proc->write_line(R"({"type":"control_request","request_id":"u1","request":{"subtype":"initialize"}})");
  f.proc->write_line(
      R"({"type":"control_request","request_id":"u2","request":{"subtype":"get_usage","skip_behaviors":true}})");
  f.started = util::now();
  list[i].usage.fetching = true;
  fetches_[i] = std::move(f);
}

void Accounts::poll_all() {
  for (int i = 0; i < (int)list.size(); i++) poll(i);
  last_poll_ = util::now();
}

bool Accounts::pump() {
  bool changed = false;
  if (util::now() - last_poll_ > 300) poll_all();
  for (auto it = fetches_.begin(); it != fetches_.end();) {
    int i = it->first;
    auto& f = it->second;
    auto& u = list[i].usage;
    std::string line;
    bool done = false;
    while (f.proc->next_line(line)) {
      json m;
      try {
        m = json::parse(line);
      } catch (...) {
        continue;
      }
      if (str_or(m, "type") != "control_response") continue;
      auto& r = m["response"];
      std::string rid = str_or(r, "request_id");
      bool ok = str_or(r, "subtype") == "success";
      auto& resp = r["response"];
      if (rid == "u1") {
        f.got_init = true;
        if (ok && resp.contains("account") && resp["account"].is_object()) {
          auto& acc = resp["account"];
          u.email = str_or(acc, "email", u.email);
          u.org = str_or(acc, "organization", u.org);
          u.plan = str_or(acc, "subscriptionType", u.plan);
          u.logged_in = !u.email.empty() || !u.plan.empty();
        } else {
          u.logged_in = false;
        }
      } else if (rid == "u2") {
        done = true;
        u.known = true;
        u.fetched = util::now();
        if (!ok) {
          u.error = str_or(r, "error", "usage request failed");
          continue;
        }
        u.error.clear();
        auto& rl = resp["rate_limits"];
        if (!resp.value("rate_limits_available", false) || !rl.is_object()) {
          u.five = u.week = -1;
          if (!u.logged_in) u.error = "Not logged in";
          continue;
        }
        u.logged_in = true;
        auto win = [&](const char* k, double& pct, double& reset) {
          if (rl.contains(k) && rl[k].is_object()) {
            pct = rl[k].value("utilization_precise", rl[k].value("utilization", -1.0));
            reset = util::parse_iso(str_or(rl[k], "resets_at"));
          }
        };
        if (!rl.contains("five_hour") || rl["five_hour"].is_null()) u.five = u.five_reset = 0;
        win("five_hour", u.five, u.five_reset);
        win("seven_day", u.week, u.week_reset);
        u.extra_windows.clear();
        for (auto k : {"seven_day_opus", "seven_day_sonnet"})
          if (rl.contains(k) && rl[k].is_object())
            u.extra_windows.push_back({k, rl[k].value("utilization", -1.0)});
        if (rl.contains("extra_usage") && rl["extra_usage"].is_object())
          u.extra_usage = rl["extra_usage"].value("is_enabled", false);
        u.breakdown = rl.value("seven_day_breakdown", json::object());
        std::string st = str_or(resp, "subscription_type");
        if (!st.empty() && u.plan.empty()) u.plan = st;
      }
    }
    bool timeout = util::now() - f.started > 45;
    if (done || timeout || f.proc->exited()) {
      if (!done) {
        u.known = true;
        u.fetched = util::now();
        if (u.error.empty()) u.error = timeout ? "Timed out" : "Could not reach Claude Code";
        if (!f.got_init) u.logged_in = false;
      }
      u.fetching = false;
      f.proc->terminate();
      read_local_info(i);
      it = fetches_.erase(it);
      changed = true;
    } else {
      ++it;
    }
  }
  return changed;
}

void Accounts::apply_rate(int i, const json& info) {
  if (i < 0 || i >= (int)list.size()) return;
  auto& u = list[i].usage;
  if (!info.is_object()) return;
  auto w = info.value("unifiedWindows", json::object());
  if (!w.is_object()) return;
  if (w.contains("five_hour") && w["five_hour"].is_object()) {
    u.five = w["five_hour"].value("utilization", 0.0) * 100.0;
    u.five_reset = w["five_hour"].value("resetsAt", 0.0);
  }
  if (w.contains("seven_day") && w["seven_day"].is_object()) {
    u.week = w["seven_day"].value("utilization", 0.0) * 100.0;
    u.week_reset = w["seven_day"].value("resetsAt", 0.0);
  }
  u.known = u.logged_in = true;
  u.fetched = util::now();
}

std::vector<std::string> terminal_cmd(const std::string& title, const std::string& script) { return plat::terminal_cmd(title, script); }

void Accounts::login(int i) {
  auto& a = list[i];
  std::string env = a.dir.empty() ? "" : "CLAUDE_CONFIG_DIR='" + a.dir + "' ";
  std::string script = "echo 'Signing in " + util::replace_all(a.name, "'", "") + " — finish in the browser window.'; echo; " + env +
                       "claude auth login; echo; echo 'You can close this window.'; read _";
  auto cmd = terminal_cmd("Claude login: " + a.name, script);
  if (!cmd.empty()) util::spawn_detached(cmd);
}

void Accounts::logout(int i) {
  auto& a = list[i];
  std::string claude = util::find_exe("claude");
  if (claude.empty()) return;
  std::vector<std::string> env;
  if (!a.dir.empty()) env.push_back("CLAUDE_CONFIG_DIR=" + a.dir);
  util::spawn_detached({claude, "auth", "logout"}, env);
  a.usage = Usage{};
}
