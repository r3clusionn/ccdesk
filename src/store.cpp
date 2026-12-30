#include <filesystem>
#include "store.h"

#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstring>
#include <fstream>

namespace {
std::string str_or(const json& j, const char* k, const std::string& d = "") {
  auto it = j.find(k);
  return (it != j.end() && it->is_string()) ? it->get<std::string>() : d;
}

// no escapes in the values we look for
std::string_view field(std::string_view line, std::string_view key, size_t from = 0) {
  std::string pat = "\"" + std::string(key) + "\":\"";
  auto p = line.find(pat, from);
  if (p == std::string_view::npos) return {};
  p += pat.size();
  auto e = line.find('"', p);
  if (e == std::string_view::npos) return {};
  return line.substr(p, e - p);
}

double num_field(std::string_view obj, std::string_view key) {
  std::string pat = "\"" + std::string(key) + "\":";
  auto p = obj.find(pat);
  if (p == std::string_view::npos) return 0;
  return strtod(std::string(obj.substr(p + pat.size(), 24)).c_str(), nullptr);
}

std::string read_head(const std::string& path, size_t n) {
  std::ifstream f(path, std::ios::binary);
  std::string s(n, '\0');
  f.read(s.data(), (std::streamsize)n);
  s.resize((size_t)f.gcount());
  return s;
}

std::string read_tail(const std::string& path, size_t n) {
  std::ifstream f(path, std::ios::binary | std::ios::ate);
  if (!f) return "";
  auto size = (size_t)f.tellg();
  size_t start = size > n ? size - n : 0;
  f.seekg((std::streamoff)start);
  std::string s(size - start, '\0');
  f.read(s.data(), (std::streamsize)s.size());
  return s;
}

std::string clean_prompt(std::string s) {
  if (util::trim(s).starts_with("<task-notification>")) return "";
  if (s.find("<command-name>") != std::string::npos) {
    auto a = s.find("<command-name>") + 14, b = s.find("</command-name>");
    std::string name = b != std::string::npos ? s.substr(a, b - a) : "";
    auto c = s.find("<command-args>"), d = s.find("</command-args>");
    std::string args = (c != std::string::npos && d != std::string::npos) ? s.substr(c + 14, d - c - 14) : "";
    return util::trim(name + " " + args);
  }
  for (const char* tag : {"system-reminder", "local-command-caveat", "local-command-stdout"}) {
    std::string open = std::string("<") + tag + ">", close = std::string("</") + tag + ">";
    for (;;) {
      auto a = s.find(open);
      if (a == std::string::npos) break;
      auto b = s.find(close, a);
      s.erase(a, b == std::string::npos ? std::string::npos : b + close.size() - a);
    }
  }
  return util::trim(s);
}

}  // namespace

std::string Store::config_path() const { return util::home() + "/.config/ccdesk/config.json"; }

// it would save its own settings over ours
void Store::load() {
  std::string pending = util::home() + "/.config/ccdesk/config-pending.json";
  for (int i = 0; i < 50 && util::exists(pending) && plat::other_instance_running(); i++) usleep(100000);
  cfg = util::read_json(config_path()).value_or(json::object());
  {  // settings written while the app was running; merged once
    if (auto pend = util::read_json(pending); pend && pend->is_object() && !plat::other_instance_running()) {
      cfg.merge_patch(*pend);
      util::write_file(config_path(), cfg.dump(2));
      std::remove(pending.c_str());
    }
  }
  meta.clear();
  if (cfg.contains("sessions") && cfg["sessions"].is_object())
    for (auto& [id, m] : cfg["sessions"].items()) {
      SessionMeta sm;
      sm.handoff = m.value("handoff", false);
      sm.handoff_path = str_or(m, "handoff_path");
      sm.account = m.value("account", -1);
      sm.model = str_or(m, "model");
      sm.effort = str_or(m, "effort");
      sm.pinned = m.value("pinned", false);
      sm.remote = m.value("remote", false);
      sm.perm = str_or(m, "perm");
      sm.ultracode = m.value("ultracode", false);
      sm.msg_mode = m.value("msg_mode", -1);
      sm.todo = m.value("todo", -1);
      if (m.contains("tasks") && m["tasks"].is_array()) sm.tasks = m["tasks"];
      sm.team = m.value("team", -1);
      sm.overnight_h = m.value("overnight_h", 0);
      sm.nonstop = m.value("nonstop", false);
      sm.overnight_until = m.value("overnight_until", 0.0);
      sm.git_mode = str_or(m, "git_mode");
      if (m.contains("tags") && m["tags"].is_array())
        for (auto& t : m["tags"])
          if (t.is_string()) sm.tags.push_back(t);
      sm.folder = str_or(m, "folder");
      sm.archived = m.value("archived", false);
      sm.auto_continue = str_or(m, "auto_continue");
      sm.wrap_up = str_or(m, "wrap_up");
      sm.limit_how = str_or(m, "limit_how");
      if (m.contains("plan") && m["plan"].is_object()) sm.plan = m["plan"];
      if (m.contains("warned_for") && m["warned_for"].is_array())
        for (auto& t : m["warned_for"])
          if (t.is_number() && t.get<double>() > util::now()) sm.warned_for.push_back(t);
      meta[id] = sm;
    }
  refresh_projects();
}

void Store::save() {
  json s = json::object();
  for (auto& [id, m] : meta) {
    if (m.empty()) continue;
    s[id] = {{"handoff", m.handoff}, {"handoff_path", m.handoff_path}, {"account", m.account},
             {"model", m.model},     {"effort", m.effort},             {"pinned", m.pinned}, {"remote", m.remote},
             {"git_mode", m.git_mode}, 
             {"tags", m.tags}, {"folder", m.folder}, {"archived", m.archived}, {"auto_continue", m.auto_continue}, {"wrap_up", m.wrap_up}, {"perm", m.perm}, {"ultracode", m.ultracode}, {"msg_mode", m.msg_mode}, {"todo", m.todo}, {"team", m.team}, {"overnight_h", m.overnight_h}, {"overnight_until", m.overnight_until}, {"nonstop", m.nonstop}};
    if (!m.tasks.empty()) s[id]["tasks"] = m.tasks;
    if (!m.limit_how.empty()) s[id]["limit_how"] = m.limit_how;
    if (m.plan.is_object()) s[id]["plan"] = m.plan;
    if (!m.warned_for.empty()) s[id]["warned_for"] = m.warned_for;
  }
  cfg["sessions"] = s;
  json pj = json::array();
  for (auto& p : projects) pj.push_back(p.path);
  cfg["projects"] = pj;
  // copied: writing 200 KB is too slow for the main thread
  util::write_later(config_path(), [c = std::make_shared<json>(cfg)] { return c->dump(2, ' ', false, json::error_handler_t::replace); });
}

void Store::refresh_projects() {
  std::vector<std::string> paths;
  if (cfg.contains("projects") && cfg["projects"].is_array())
    for (auto& p : cfg["projects"])
      if (p.is_string()) paths.push_back(p.get<std::string>());
  if (auto g = util::read_json(util::home() + "/.claude.json"); g && g->contains("projects"))
    for (auto& [k, v] : (*g)["projects"].items()) paths.push_back(k);
  std::sort(paths.begin(), paths.end());
  paths.erase(std::unique(paths.begin(), paths.end()), paths.end());

  std::vector<std::string> hidden;
  if (cfg.contains("hidden_projects"))
    for (auto& h : cfg["hidden_projects"]) hidden.push_back(h.get<std::string>());

  projects.clear();
  std::string root = util::home() + "/.claude/projects/";
  for (auto& p : paths) {
    if (std::find(hidden.begin(), hidden.end(), p) != hidden.end()) continue;
    ProjectInfo pi;
    pi.path = p;
    pi.name = p == util::home() ? "Home" : util::basename(p);
    pi.exists = util::is_dir(p);
    pi.last_used = util::mtime(root + util::encode_project(p));
    if (!pi.exists) continue;
    projects.push_back(pi);
  }
  std::sort(projects.begin(), projects.end(), [](auto& a, auto& b) { return a.last_used > b.last_used; });
}

void Store::add_project(const std::string& path) {
  if (!cfg.contains("projects") || !cfg["projects"].is_array()) cfg["projects"] = json::array();
  cfg["projects"].push_back(path);
  if (cfg.contains("hidden_projects")) {
    auto& h = cfg["hidden_projects"];
    for (size_t i = 0; i < h.size(); i++)
      if (h[i] == path) {
        h.erase(i);
        break;
      }
  }
  refresh_projects();
  for (auto& p : projects)
    if (p.path == path) p.last_used = util::now();
  std::sort(projects.begin(), projects.end(), [](auto& a, auto& b) { return a.last_used > b.last_used; });
  save();
}

void Store::remove_project(const std::string& path) {
  if (!cfg.contains("hidden_projects")) cfg["hidden_projects"] = json::array();
  cfg["hidden_projects"].push_back(path);
  std::erase_if(projects, [&](auto& p) { return p.path == path; });
  save();
}

std::string Store::transcript_path(const std::string& project, const std::string& id) const {
  return util::home() + "/.claude/projects/" + util::encode_project(project) + "/" + id + ".jsonl";
}

static std::string readable_prompt(const std::string& text) {
  if (!text.starts_with("You're continuing work from a previous")) return util::first_line(util::strip_notes(text), 90);
  size_t a = text.find("handoffs/"), e = a == std::string::npos ? a : text.find(".md", a);
  if (e == std::string::npos || e - a > 200) return "Continued from an earlier chat";
  std::string n = text.substr(a + 9, e - a - 9);
  size_t i = 0;
  while (i < n.size() && (isdigit((unsigned char)n[i]) || n[i] == '-')) i++;
  n = n.substr(i);
  bool cut = n.size() >= 36;
  for (bool again = true; again;) {
    again = false;
    for (const char* pre : {"wrapup-", "continued-"})
      if (n.starts_with(pre)) n = n.substr(strlen(pre)), again = true;
  }
  if (size_t d = n.rfind('-'); cut && d != std::string::npos && n.size() - d <= 4) n.resize(d);
  std::replace(n.begin(), n.end(), '-', ' ');
  if (util::trim(n).empty() || n == "wrapup") return "Continued from an earlier chat";
  n[0] = (char)toupper((unsigned char)n[0]);
  return n + " (continued)";
}

std::vector<SessionInfo> Store::sessions_for(const std::string& project) {
  std::vector<SessionInfo> out;
  std::string dir = util::home() + "/.claude/projects/" + util::encode_project(project);
  for (auto& name : util::list_dir(dir)) {
    if (!util::ends_with(name, ".jsonl")) continue;
    std::string path = dir + "/" + name;
    double mt = util::mtime(path);
    int64_t sz = util::fsize(path);
    auto c = cache_.find(path);
    if (c != cache_.end() && c->second.mtime == mt && c->second.size == sz) {
      out.push_back(c->second);
      continue;
    }
    SessionInfo si;
    si.id = name.substr(0, name.size() - 6);
    si.path = path;
    si.mtime = mt;
    si.size = sz;
    si.cwd = project;
    std::string head = read_head(path, 256 * 1024);
    for (auto& line : util::split(head, '\n')) {
      if (line.find("\"type\":\"user\"") == std::string::npos) continue;
      if (line.find("\"isMeta\":true") != std::string::npos) continue;
      if (line.find("\"isSidechain\":true") != std::string::npos) continue;
      try {
        auto j = json::parse(line);
        auto& c2 = j["message"]["content"];
        std::string text;
        if (c2.is_string()) text = c2.get<std::string>();
        else if (c2.is_array())
          for (auto& b : c2)
            if (str_or(b, "type") == "text") text += str_or(b, "text");
        text = clean_prompt(text);
        if (!text.empty()) {
          si.first_prompt = readable_prompt(text);
          break;
        }
      } catch (...) {
      }
    }
    // newest custom-title, else newest ai-title
    std::string tail = read_tail(path, 512 * 1024);
    std::string custom, ai;
    for (const std::string* s : {&head, &tail}) {
      size_t pos = 0;
      while ((pos = s->find("\"type\":\"custom-title\"", pos)) != std::string::npos) {
        auto v = field(*s, "customTitle", s->rfind('\n', pos) == std::string::npos ? 0 : s->rfind('\n', pos));
        if (!v.empty()) custom = v;
        pos++;
      }
      pos = 0;
      while ((pos = s->find("\"type\":\"ai-title\"", pos)) != std::string::npos) {
        size_t ls = s->rfind('\n', pos);
        auto v = field(*s, "aiTitle", ls == std::string::npos ? 0 : ls);
        if (!v.empty()) ai = v;
        pos++;
      }
    }
    si.title = !custom.empty() ? custom : ai;
    if (si.first_prompt.empty() && si.title.empty()) continue;
    cache_[path] = si;
    out.push_back(si);
  }
  std::sort(out.begin(), out.end(), [](auto& a, auto& b) { return a.mtime > b.mtime; });
  return out;
}

std::vector<SessionInfo> Store::sessions_of(const std::string& project) {
  auto out = sessions_for(project);
  size_t own = out.size();
  std::string copies = project + "-worktrees";
  if (util::is_dir(copies))
    for (auto& name : util::list_dir(copies))
      if (std::string dir = copies + "/" + name; util::is_dir(dir))
        for (auto& si : sessions_for(dir)) out.push_back(si);
  if (auto cards = cfg.find("task_cards"); cards != cfg.end() && cards->is_array())
    for (auto& c : *cards) {
      if (!c.is_object()) continue;
      std::string sid = c.value("sid", std::string()), cwd = c.value("cwd", std::string());
      if (sid.empty() || cwd.empty() || cwd == project || c.value("project", std::string()) != project || cwd.starts_with(copies + "/") || !util::is_dir(cwd)) continue;
      for (auto& si : sessions_for(cwd))
        if (si.id == sid) out.push_back(si);
    }
  if (out.size() > own) std::sort(out.begin(), out.end(), [](auto& a, auto& b) { return a.mtime > b.mtime; });
  return out;
}

std::string Store::chosen_name(const std::string& transcript) const {
  std::string t = util::read_file(transcript).value_or("");
  for (size_t p = t.size(); p && (p = t.rfind("\"type\":\"custom-title\"", p - 1)) != std::string::npos;) {
    size_t a = t.rfind('\n', p), e = t.find('\n', p);
    a = a == std::string::npos ? 0 : a + 1;
    json j = json::parse(t.substr(a, e == std::string::npos ? e : e - a), nullptr, false);
    if (j.is_object() && j.contains("customTitle") && j["customTitle"].is_string()) return util::trim(j["customTitle"].get<std::string>());
  }
  return "";
}

void Store::rename_session(const SessionInfo& s, const std::string& title) {
  std::ofstream f(s.path, std::ios::app);
  f << json{{"type", "custom-title"}, {"customTitle", title}, {"sessionId", s.id}}.dump() << "\n";
  cache_.erase(s.path);
}

namespace {
// dollars per million tokens, platform.claude.com/docs/en/about-claude/pricing (December 2026)
struct ApiPrice {
  const char* model;
  double in, out, read;
};
constexpr ApiPrice api_prices[] = {
    {"fable-5-2", 8, 40, 0.20},   {"mythos-5-2", 8, 40, 0.20},  {"fable-5-1", 10, 50, 0.25}, {"mythos-5-1", 10, 50, 0.25},
    {"fable-5", 10, 50, 1.0},     {"mythos-5", 10, 50, 1.0},    {"opus-5-6", 4, 20, 0.20},   {"opus-5-5", 4, 20, 0.20},
    {"opus-5", 5, 25, 0.50},      {"opus-4-8", 5, 25, 0.50},    {"opus-4-7", 5, 25, 0.50},   {"opus-4-6", 5, 25, 0.50},
    {"opus-4-5", 5, 25, 0.50},    {"opus-4-1", 15, 75, 1.50},   {"opus-4", 15, 75, 1.50},    {"sonnet-5-6", 2, 10, 0.10},
    {"sonnet-5-5", 2, 10, 0.10},  {"sonnet-5", 2, 10, 0.20},    {"sonnet-4-6", 3, 15, 0.30}, {"sonnet-4-5", 3, 15, 0.30},
    {"sonnet-4", 3, 15, 0.30},    {"haiku-5-5", 0.10, 0.50, 0.01}, {"haiku-4-5", 1, 5, 0.10},
};

const ApiPrice* api_price(std::string_view model) {
  if (model.substr(0, 7) == "claude-") model.remove_prefix(7);
  if (auto b = model.find('['); b != std::string_view::npos) model = model.substr(0, b);
  if (auto d = model.rfind('-'); d != std::string_view::npos && model.size() - d == 9) model = model.substr(0, d);
  for (auto& p : api_prices)
    if (model == p.model) return &p;
  return nullptr;
}

void price_reply(TokCount& c, std::string_view model, std::string_view u) {
  const ApiPrice* p = api_price(model);
  if (!p) {
    c.unpriced = c.total();
    return;
  }
  double k = 1e-6;
  if (!strcmp(p->model, "haiku-5-5") && c.input + c.cache_read + c.cache_write > 100000) k *= 5;
  if (field(u, "speed") == "fast") k *= 2;
  if (field(u, "inference_geo") == "us") k *= 1.1;
  double hour = std::min(num_field(u, "ephemeral_1h_input_tokens"), c.cache_write);
  c.c_input = c.input * p->in * k;
  c.c_output = c.output * p->out * k;
  c.c_read = c.cache_read * p->read * k;
  c.c_write = (hour * 2 + (c.cache_write - hour) * 1.25) * p->in * k;
  c.c_web = num_field(u, "web_search_requests") * 0.01;
}

}  // namespace

void TokenStats::start() {
  if (thr_.joinable()) return;
  stop_ = false;
  load_others();
  thr_ = std::thread([this] { run(); });
}

void TokenStats::stop() {
  stop_ = true;
  if (thr_.joinable()) thr_.join();
}

std::set<std::string> TokenStats::typed_days() {
  std::lock_guard lk(mu_);
  return typed_;
}

void TokenStats::snapshot(TokenStats& out) {
  std::lock_guard lk(mu_);
  out.days = days;
  out.models = models;
  out.scanned_at = scanned_at;
  out.scanning = scanning;
  out.others.clear();
  for (auto& [id, o] : others_) {
    out.others.push_back(o.name);
    for (auto& [d, accs] : o.days)
      for (auto& [a, c] : accs) out.days[d][a].add(c);
    for (auto& [m, c] : o.models) out.models[m].add(c);
  }
}

// ---- the counts of a linked computer: ~/.config/ccdesk/tokens-shared.json {"id": this one, "others": {id: {"name", "counts"}}}
static std::string shared_file() { return util::home() + "/.config/ccdesk/tokens-shared.json"; }

static json tok_json(const TokCount& c) {
  return {c.input, c.output, c.cache_read, c.cache_write, c.messages, c.c_input, c.c_output, c.c_read, c.c_write, c.c_web, c.unpriced};
}
static bool tok_read(const json& j, TokCount& c) {
  if (!j.is_array() || j.size() != 11) return false;
  double v[11];
  for (size_t i = 0; i < 11; i++) {
    if (!j[i].is_number() || !((v[i] = j[i].get<double>()) >= 0) || v[i] > 1e15) return false;
  }
  c.input = v[0], c.output = v[1], c.cache_read = v[2], c.cache_write = v[3], c.messages = (int)std::min(v[4], 2e9);
  c.c_input = v[5], c.c_output = v[6], c.c_read = v[7], c.c_write = v[8], c.c_web = v[9], c.unpriced = v[10];
  return true;
}

double TokenStats::counted_at() {
  std::lock_guard lk(mu_);
  return scanned_at;
}

std::string TokenStats::own() {
  std::lock_guard lk(mu_);
  json d = json::object(), m = json::object();
  for (auto& [day, accs] : days)
    for (auto& [a, c] : accs) d[day][a] = tok_json(c);
  for (auto& [n, c] : models) m[n] = tok_json(c);
  return json{{"id", id_}, {"days", std::move(d)}, {"models", std::move(m)}}.dump(-1, ' ', false, json::error_handler_t::replace);
}

bool TokenStats::read_counts(const std::string& text, Other& o, std::string& id) {
  json j = json::parse(text, nullptr, false);
  if (!j.is_object() || !j["id"].is_string() || !j["days"].is_object() || !j["models"].is_object()) return false;
  id = j["id"];
  if (id.empty() || id.size() > 100) return false;
  for (auto& [day, accs] : j["days"].items()) {
    if (day.size() != 10 || !accs.is_object()) return false;
    for (auto& [a, c] : accs.items())
      if (!tok_read(c, o.days[day][a])) return false;
  }
  for (auto& [n, c] : j["models"].items())
    if (!tok_read(c, o.models[n])) return false;
  o.counts = text;
  return true;
}

void TokenStats::load_others() {
  json j = util::read_json(shared_file()).value_or(json::object());
  std::lock_guard lk(mu_);
  if (j.is_object() && j["id"].is_string()) id_ = j["id"];
  if (j.is_object() && j["others"].is_object())
    for (auto& o : j["others"]) {
      if (!o.is_object() || !o["name"].is_string() || !o["counts"].is_string()) continue;
      Other x;
      std::string id;
      x.name = o["name"];
      if (read_counts(o["counts"], x, id) && id != id_) others_[id] = std::move(x);
    }
  if (id_.empty()) {  // saved at once: with another one after a restart, the linked computer would count this one twice
    id_ = util::uuid4();
    util::write_later(shared_file(), [id = id_] { return json{{"id", id}, {"others", json::object()}}.dump(); });
  }
}

void TokenStats::add_other(const std::string& name, const std::string& counts) {
  Other o;
  std::string id;
  if (!read_counts(counts, o, id)) return;
  o.name = name;
  json j;
  {
    std::lock_guard lk(mu_);
    if (id == id_) return;
    std::erase_if(others_, [&](auto& x) { return x.second.name == name; });
    others_[id] = std::move(o);
    j = {{"id", id_}, {"others", json::object()}};
    for (auto& [k, v] : others_) j["others"][k] = {{"name", v.name}, {"counts", v.counts}};
  }
  util::write_later(shared_file(), [j = std::move(j)] { return j.dump(-1, ' ', false, json::error_handler_t::replace); });
}

bool TokenStats::chat(const std::string& id, std::map<std::string, TokCount>& out) {
  std::lock_guard lk(mu_);
  auto it = chats.find(id);
  if (it == chats.end()) return false;
  out = it->second;
  return true;
}

void TokenStats::run() {
  std::string root = util::home() + "/.claude/projects";
  while (!stop_) {
    {
      std::lock_guard lk(mu_);
      scanning = true;
    }
    std::vector<std::string> stack = {root};
    int depth_guard = 0;
    while (!stack.empty() && !stop_ && depth_guard++ < 100000) {
      std::string d = stack.back();
      stack.pop_back();
      for (auto& n : util::list_dir(d)) {
        std::string p = d + "/" + n;
        if (util::ends_with(n, ".jsonl")) scan_file(p);
        else if (util::is_dir(p)) stack.push_back(p);
      }
    }
    {
      std::lock_guard lk(mu_);
      scanning = false;
      scanned_at = util::now();
    }
    for (int i = 0; i < 600 && !stop_ && !poke_.exchange(false); i++) std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
}

void TokenStats::scan_file(const std::string& path) {
  auto& st = files_[path];
  int64_t size = util::fsize(path);
  if (size <= st.offset) {
    if (size < st.offset) st = FileState{};  // truncated/replaced
    else return;
  }
  plat::MappedFile mf(path, (size_t)size);
  if (!mf.data) return;
  std::string_view all((const char*)mf.data, (size_t)size);

  std::map<std::string, std::map<std::string, TokCount>> local_days;
  std::map<std::string, TokCount> local_models;
  std::set<std::string> local_typed;
  std::map<std::string, std::map<std::string, TokCount>> local_chats;
  std::string own;
  if (auto r = path.find("/.claude/projects/"); r != std::string::npos)
    if (auto a = path.find('/', r + 18); a != std::string::npos) {
      own = path.substr(a + 1, path.find('/', a + 1) - a - 1);
      if (util::ends_with(own, ".jsonl")) own.resize(own.size() - 6);
    }
  size_t pos = (size_t)st.offset;
  size_t done_to = pos;
  while (pos < all.size()) {
    size_t nl = all.find('\n', pos);
    if (nl == std::string_view::npos) break;  // partial last line: wait for the rest
    std::string_view line = all.substr(pos, nl - pos);
    pos = nl + 1;
    done_to = pos;
    if (line.size() < 20) continue;
    if (line.find("\"type\":\"session-owner\"") != std::string_view::npos) {
      st.owner = std::string(field(line, "accountUuid"));
      continue;
    }
    if (line.find("\"origin\":{\"kind\":\"human\"") != std::string_view::npos && line.find("\"type\":\"user\"") != std::string_view::npos) {
      auto at = line.find("\"message\":{");
      auto say = field(line, "content", at);
      if (say.empty()) say = field(line, "text", at);
      double t = util::parse_iso(std::string(field(line, "timestamp")));
      if (t > 0 && line.find("\"isMeta\":true") == std::string_view::npos && !streak_auto_text(say)) local_typed.insert(util::day_key(t));
      continue;
    }
    if (line.find("\"type\":\"assistant\"") == std::string_view::npos) continue;
    auto up = line.find("\"usage\":{");
    if (up == std::string_view::npos) continue;
    auto mid = field(line, "id", line.find("\"message\":{"));
    if (mid.empty() || mid.substr(0, 4) != "msg_") continue;
    if (!seen_.insert(std::string(mid)).second) continue;
    auto ts = field(line, "timestamp");
    double t = util::parse_iso(std::string(ts));
    if (t <= 0) continue;
    size_t b = up + 8, depth = 0, e = b;
    for (; e < line.size(); e++) {
      if (line[e] == '{') depth++;
      else if (line[e] == '}' && --depth == 0) break;
    }
    std::string_view u = line.substr(b, e - b + 1);
    auto it = u.find("\"iterations\"");
    std::string_view top = it == std::string_view::npos ? u : u.substr(0, it);
    TokCount c;
    c.input = num_field(top, "input_tokens");
    c.output = num_field(top, "output_tokens");
    c.cache_read = num_field(top, "cache_read_input_tokens");
    c.cache_write = num_field(top, "cache_creation_input_tokens");
    if (c.total() <= 0 && it != std::string_view::npos) {  // some copies of a reply have zeroed counters
      std::string_view calls = u.substr(it);
      for (size_t p = calls.find('{'); p != std::string_view::npos; p = calls.find("{\"input_tokens\"", p + 1)) {
        std::string_view one = calls.substr(p, calls.find('}', p) - p);
        c.input += num_field(one, "input_tokens");
        c.output += num_field(one, "output_tokens");
        c.cache_read += num_field(one, "cache_read_input_tokens");
        c.cache_write += num_field(one, "cache_creation_input_tokens");
      }
    }
    c.messages = 1;
    std::string model(field(line, "model", line.find("\"message\":{")));
    bool real = !model.empty() && model != "<synthetic>";
    if (real) price_reply(c, model, u);
    local_days[util::day_key(t)][st.owner].add(c);
    if (!real) continue;
    local_models[model].add(c);
    std::string from;  // a branch starts with copies of the other chat's messages
    if (auto f = line.find("\"forkedFrom\":{"); f != std::string_view::npos) from = std::string(field(line, "sessionId", f));
    local_chats[from.empty() ? own : from][model].add(c);
  }
  st.offset = (int64_t)done_to;
  std::lock_guard lk(mu_);
  if (!own.empty()) chats.try_emplace(own);
  for (auto& [d, accs] : local_days)
    for (auto& [a, c] : accs) days[d][a].add(c);
  typed_.merge(local_typed);
  for (auto& [m, c] : local_models) models[m].add(c);
  for (auto& [id, ms] : local_chats)
    for (auto& [m, c] : ms) chats[id][m].add(c);
}
