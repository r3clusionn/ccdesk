#include "util.h"
#include "remote.h"
#include "plat.h"

#include <GLFW/glfw3.h>
#include <dirent.h>
#include <unistd.h>

#include <algorithm>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <random>
#include <sstream>
#include <thread>

namespace util {
std::string home() {
  static const std::string h = plat::home();
  return h;
}

std::string expand(const std::string& p) {
  if (p == "~") return home();
  if (starts_with(p, "~/")) return home() + p.substr(1);
  return p;
}

std::string tilde(const std::string& p) {
  std::string h = home();
  if (p == h) return "~";
  if (starts_with(p, h + "/")) return "~" + p.substr(h.size());
  return p;
}

std::string basename(const std::string& p) {
  auto s = p;
  while (s.size() > 1 && s.back() == '/') s.pop_back();
  auto i = s.rfind('/');
  return i == std::string::npos ? s : s.substr(i + 1);
}

std::string dirname(const std::string& p) {
  auto i = p.rfind('/');
  if (i == std::string::npos) return ".";
  if (i == 0) return "/";
  if (plat::win && i == 2 && p[1] == ':') return p.substr(0, 3);
  return p.substr(0, i);
}

bool at_top(const std::string& p) {
  return p.size() < 2 || (plat::win && p.size() <= 3 && p[1] == ':');
}

bool exists(const std::string& p) { return plat::exists(p); }
bool is_dir(const std::string& p) { return plat::is_dir(p); }

bool mkdirs(const std::string& p) {
  if (p.empty() || is_dir(p)) return true;
  if (!at_top(p)) mkdirs(dirname(p));
  return plat::make_dir(p) || is_dir(p);
}

std::optional<std::string> read_file(const std::string& p) {
  std::ifstream f(p, std::ios::binary);
  if (!f) return std::nullopt;
  std::string s;
  std::error_code ec;
  auto size = std::filesystem::file_size(p, ec);  // 0 in /proc, and a chat may grow meanwhile
  s.resize(ec || size > (1ull << 32) ? 4096 : (size_t)size + 4096);
  size_t n = 0;
  while (f.read(s.data() + n, (std::streamsize)(s.size() - n)), f.gcount() > 0) {
    n += (size_t)f.gcount();
    if (n == s.size()) s.resize(s.size() * 2);
  }
  s.resize(n);
  return s;
}

namespace {
struct Later {
  std::mutex m;
  std::condition_variable cv, idle;
  std::vector<std::pair<std::string, std::function<std::string()>>> todo;
  bool busy = false;
};
Later& later() {  // never destroyed: its thread runs until the end
  static Later* l = [] {
    auto* l = new Later;
    std::thread([l] {
      std::unique_lock lk(l->m);
      for (;;) {
        l->cv.wait(lk, [&] { return !l->todo.empty(); });
        auto [p, make] = std::move(l->todo.front());
        l->todo.erase(l->todo.begin());
        l->busy = true;
        lk.unlock();
        try {
          write_file(p, make());
        } catch (const std::exception& e) {  // text that isn't UTF-8: the file stays as it was
          fprintf(stderr, "not saved: %s: %s\n", p.c_str(), e.what());
        }
        make = nullptr;
        lk.lock();
        l->busy = false;
        l->idle.notify_all();
      }
    }).detach();
    return l;
  }();
  return *l;
}
}  // namespace

void write_later(const std::string& p, std::function<std::string()> make) {
  auto& l = later();
  std::lock_guard lk(l.m);
  auto it = std::find_if(l.todo.begin(), l.todo.end(), [&](auto& t) { return t.first == p; });
  if (it != l.todo.end()) it->second = std::move(make);
  else l.todo.emplace_back(p, std::move(make));
  l.cv.notify_all();
}

void write_flush() {
  auto& l = later();
  std::unique_lock lk(l.m);
  l.idle.wait(lk, [&] { return l.todo.empty() && !l.busy; });
}

bool write_file(const std::string& p, std::string_view data) {
  mkdirs(dirname(p));
  std::string tmp = p + ".tmp" + std::to_string(getpid());
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write(data.data(), (std::streamsize)data.size());
    if (!f) return false;
  }
  return plat::replace_file(tmp, p);
}

std::optional<json> read_json(const std::string& p) {
  auto s = read_file(p);
  if (!s) return std::nullopt;
  try {
    return json::parse(*s);
  } catch (...) {
    return std::nullopt;
  }
}

std::optional<ojson> read_ojson(const std::string& p) {
  auto s = read_file(p);
  if (!s) return std::nullopt;
  try {
    return ojson::parse(*s);
  } catch (...) {
    return std::nullopt;
  }
}

bool write_json(const std::string& p, const ojson& j) { return write_file(p, j.dump(2) + "\n"); }

std::vector<std::string> list_dir(const std::string& p) {
  std::vector<std::string> out;
  DIR* d = opendir(p.c_str());
  if (!d) return out;
  while (auto* e = readdir(d)) {
    if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
    out.emplace_back(e->d_name);
  }
  closedir(d);
  std::sort(out.begin(), out.end());
  return out;
}

double mtime(const std::string& p) { return plat::mtime(p); }
int64_t fsize(const std::string& p) { return plat::fsize(p); }

std::string find_exe(const std::string& name) {
  const char* path = getenv("PATH");
  return plat::find_exe(name, path ? path : "");
}

std::string trim(std::string_view s) {
  size_t a = 0, b = s.size();
  while (a < b && isspace((unsigned char)s[a])) a++;
  while (b > a && isspace((unsigned char)s[b - 1])) b--;
  return std::string(s.substr(a, b - a));
}

std::vector<std::string> split(std::string_view s, char sep) {
  std::vector<std::string> out;
  size_t start = 0;
  for (size_t i = 0; i <= s.size(); i++) {
    if (i == s.size() || s[i] == sep) {
      out.emplace_back(s.substr(start, i - start));
      start = i + 1;
    }
  }
  return out;
}

bool starts_with(std::string_view s, std::string_view pre) { return s.substr(0, pre.size()) == pre; }
bool ends_with(std::string_view s, std::string_view suf) {
  return s.size() >= suf.size() && s.substr(s.size() - suf.size()) == suf;
}

std::string lower(std::string s) {
  for (auto& c : s) c = (char)tolower((unsigned char)c);
  return s;
}

bool icontains(std::string_view hay, std::string_view needle) {
  if (needle.empty()) return true;
  auto it = std::search(hay.begin(), hay.end(), needle.begin(), needle.end(),
                        [](char a, char b) { return tolower((unsigned char)a) == tolower((unsigned char)b); });
  return it != hay.end();
}

std::string replace_all(std::string s, std::string_view from, std::string_view to) {
  if (from.empty()) return s;
  size_t pos = 0;
  while ((pos = s.find(from, pos)) != std::string::npos) {
    s.replace(pos, from.size(), to);
    pos += to.size();
  }
  return s;
}

std::string first_line(std::string_view s, size_t max) {
  auto t = trim(s);
  auto nl = t.find('\n');
  if (nl != std::string::npos) t = t.substr(0, nl);
  return ellipsize(t, max);
}

std::string ellipsize(std::string_view s, size_t max) {
  if (s.size() <= max) return std::string(s);
  size_t cut = max;
  while (cut > 0 && ((unsigned char)s[cut] & 0xC0) == 0x80) cut--;
  return std::string(s.substr(0, cut)) + "…";
}

std::string uuid4() {
  static std::mt19937_64 rng{std::random_device{}()};
  uint64_t a = rng(), b = rng();
  a = (a & 0xFFFFFFFFFFFF0FFFull) | 0x0000000000004000ull;
  b = (b & 0x3FFFFFFFFFFFFFFFull) | 0x8000000000000000ull;
  char buf[40];
  snprintf(buf, sizeof buf, "%08x-%04x-%04x-%04x-%012llx", (unsigned)(a >> 32), (unsigned)((a >> 16) & 0xFFFF),
           (unsigned)(a & 0xFFFF), (unsigned)(b >> 48), (unsigned long long)(b & 0xFFFFFFFFFFFFull));
  return buf;
}

double now() {
  struct timespec ts;
  clock_gettime(CLOCK_REALTIME, &ts);
  return ts.tv_sec + ts.tv_nsec / 1e9;
}

std::string fmt_tokens(double n) {
  char b[32];
  if (n >= 1e9) snprintf(b, sizeof b, "%.2fB", n / 1e9);
  else if (n >= 1e6) snprintf(b, sizeof b, "%.1fM", n / 1e6);
  else if (n >= 1e4) snprintf(b, sizeof b, "%.0fk", n / 1e3);
  else if (n >= 1e3) snprintf(b, sizeof b, "%.1fk", n / 1e3);
  else snprintf(b, sizeof b, "%.0f", n);
  return b;
}

std::string model_label(const std::string& id) {
  std::string s = id.rfind("claude-", 0) == 0 ? id.substr(7) : id;
  if (auto b = s.find('['); b != std::string::npos) s.resize(b);
  if (auto d = s.rfind('-'); d != std::string::npos && s.size() - d == 9) s.resize(d);
  std::string o;
  for (size_t i = 0; i < s.size(); i++) {
    bool num = i && isdigit((unsigned char)s[i - 1]) && i + 1 < s.size() && isdigit((unsigned char)s[i + 1]);
    o += s[i] == '-' ? (num ? '.' : ' ') : i == 0 ? (char)toupper((unsigned char)s[i]) : s[i];
  }
  return o.empty() ? id : o;
}

std::string fmt_money(double d) {
  char b[48];
  if (d > 0 && d < 0.005) return "<$0.01";
  if (d < 1000) {
    snprintf(b, sizeof b, "$%.2f", d);
    return b;
  }
  snprintf(b, sizeof b, "%.0f", d);
  std::string s = b;
  for (int i = (int)s.size() - 3; i > 0; i -= 3) s.insert((size_t)i, ",");
  return "$" + s;
}

std::string fmt_duration(double s) {
  if (s < 0) s = 0;
  long t = (long)s;
  char b[48];
  if (t >= 86400) snprintf(b, sizeof b, "%ldd %ldh", t / 86400, (t % 86400) / 3600);
  else if (t >= 3600) snprintf(b, sizeof b, "%ldh %ldm", t / 3600, (t % 3600) / 60);
  else if (t >= 60) snprintf(b, sizeof b, "%ldm", t / 60);
  else snprintf(b, sizeof b, "%lds", t);
  return b;
}

std::string fmt_until(double ts) {
  double d = ts - now();
  if (d <= 0) return "now";
  return "in " + fmt_duration(d);
}

std::string fmt_date(double ts, const char* f) {
  time_t t = (time_t)ts;
  struct tm tm;
  localtime_r(&t, &tm);
  char b[64];
  strftime(b, sizeof b, f, &tm);
  return b;
}

std::string fmt_size(double b) {
  char buf[32];
  if (b < 1024 * 1000) snprintf(buf, sizeof buf, "%d KB", std::max(1, (int)std::lround(b / 1024)));
  else if (b < 1024.0 * 1024 * 1000) snprintf(buf, sizeof buf, b < 1024 * 1024 * 10 ? "%.1f MB" : "%.0f MB", b / 1024 / 1024);
  else snprintf(buf, sizeof buf, "%.1f GB", b / 1024 / 1024 / 1024);
  return buf;
}
std::string fmt_clock(double ts) { return fmt_date(ts, "%H:%M"); }

double parse_iso(const std::string& s) {
  if (s.size() < 19) return 0;
  struct tm tm{};
  if (sscanf(s.c_str(), "%d-%d-%dT%d:%d:%d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday, &tm.tm_hour, &tm.tm_min,
             &tm.tm_sec) != 6)
    return 0;
  tm.tm_year -= 1900;
  tm.tm_mon -= 1;
  double t = (double)timegm(&tm);
  size_t p = 19;
  if (p < s.size() && s[p] == '.') {
    double frac = 0, scale = 0.1;
    for (p++; p < s.size() && isdigit((unsigned char)s[p]); p++, scale /= 10) frac += (s[p] - '0') * scale;
    t += frac;
  }
  if (p < s.size() && (s[p] == '+' || s[p] == '-')) {
    int hh = 0, mm = 0;
    sscanf(s.c_str() + p + 1, "%d:%d", &hh, &mm);
    double off = hh * 3600 + mm * 60;
    t += (s[p] == '+') ? -off : off;
  }
  return t;
}

std::string day_key(double ts) { return fmt_date(ts, "%Y-%m-%d"); }
std::string month_key(double ts) { return fmt_date(ts, "%Y-%m"); }

std::string encode_project(const std::string& path) {
  std::string out = path;
  for (auto& c : out)
    if (!isalnum((unsigned char)c)) c = '-';
  return out;
}

void spawn_detached(const std::vector<std::string>& argv, const std::vector<std::string>& env) {
  if (!argv.empty()) plat::spawn_detached(argv, env);
}

void open_url(const std::string& url) {
  if (!remote::open(url)) plat::open(url);
}
void set_clipboard(const std::string& s) {
  if (!remote::set_clipboard(s)) glfwSetClipboardString(nullptr, s.c_str());
}
std::string get_clipboard() {
  std::string s;
  if (remote::get_clipboard(s)) return s;
  const char* c = glfwGetClipboardString(nullptr);
  return c ? c : "";
}

}  // namespace util

namespace util {
// a plain scan: std::regex overflows the stack on long lines
void native_paths(json& in) {
  if (!plat::win || !in.is_object()) return;
  for (const char* k : {"file_path", "notebook_path", "path", "cwd"})
    if (auto it = in.find(k); it != in.end() && it->is_string())
      if (std::string p = *it; plat::is_abs(p)) *it = plat::norm(p);
}

std::vector<std::string> path_tokens(const std::string& hay0, const std::vector<std::string>& exts, size_t max) {
  std::vector<std::string> out;
  static const std::string delims = plat::win ? " \t\r\n'\"`<>|;&(),=[]{}" : " \t\r\n'\"`<>|;&(),=:\\[]{}";
  std::string hay = hay0;
  if (plat::win) {  // "C:\\a\\b" (also escaped as in JSON) -> "C:/a/b"
    hay.clear();
    for (char c : hay0) {
      if (c == '\\') c = '/';
      if (c != '/' || hay.empty() || hay.back() != '/' || (hay.size() > 1 && hay[hay.size() - 2] == ':')) hay += c;
    }
  }
  auto starts_path = [&hay](size_t i) {
    return hay[i] == '/' || hay[i] == '~' || (plat::win && i + 2 < hay.size() && isalpha((unsigned char)hay[i]) && hay[i + 1] == ':' && hay[i + 2] == '/');
  };
  size_t i = 0, n = hay.size();
  while (i < n && out.size() < max) {
    while (i < n && delims.find(hay[i]) != std::string::npos) i++;
    size_t j = i;
    while (j < n && delims.find(hay[j]) == std::string::npos) j++;
    if (j > i && starts_path(i) && j - i < 1024) {
      std::string tok = hay.substr(i, j - i);
      while (!tok.empty() && (tok.back() == '.' || tok.back() == ',' || tok.back() == ':'))
        tok.pop_back();
      std::string l = lower(tok);
      for (auto& e : exts)
        if (l.size() > e.size() && l.compare(l.size() - e.size(), e.size(), e) == 0) {
          out.push_back(tok);
          break;
        }
    }
    i = j;
  }
  return out;
}
}  // namespace util

namespace util {
// Byte offset moved forward to the start of a UTF-8 character, so substr never splits one.
size_t utf8_start(const std::string& s, size_t i) {
  while (i < s.size() && ((unsigned char)s[i] & 0xC0) == 0x80) i++;
  return i;
}
// Byte length cut back to end on a whole character.
size_t utf8_len(const std::string& s, size_t n) {
  if (n >= s.size()) return s.size();
  while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) n--;
  return n;
}
}  // namespace util

namespace util {
std::string strip_notes(const std::string& s) {
  size_t i = 0;
  for (;;) {
    while (i < s.size() && isspace((unsigned char)s[i])) i++;
    if (i < s.size() && s[i] == '[') {
      size_t e = s.find(']', i);
      if (e == std::string::npos || e - i > 4000) break;
      i = e + 1;
    } else if (i + 1 < s.size() && s[i] == '<' && (isalpha((unsigned char)s[i + 1]) || s[i + 1] == '/')) {
      size_t e = s.find('>', i);
      if (e == std::string::npos || e - i > 300) break;
      i = e + 1;
    } else break;
  }
  return i < s.size() ? s.substr(i) : s;
}
}  // namespace util

namespace util {
std::string join(const std::vector<std::string>& v, const std::string& sep) {
  std::string o;
  for (size_t i = 0; i < v.size(); i++) o += (i ? sep : "") + v[i];
  return o;
}
}  // namespace util
