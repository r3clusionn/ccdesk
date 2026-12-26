#ifndef _WIN32
#include <execinfo.h>
#endif
#include <fcntl.h>
#include <signal.h>
#include <unistd.h>

#include <cstring>

#include "app.h"

namespace {
json g_drafts = json::object();
bool g_loaded = false;
double g_dirty_since = 0;
std::map<const Session*, std::pair<std::string, size_t>> g_seen;
std::set<const Session*> g_restored;

std::string path() { return util::home() + "/.config/ccdesk/drafts.json"; }

void write_now() {
  util::write_later(path(), [d = g_drafts] { return d.dump(); });
  g_dirty_since = 0;
}

#ifndef _WIN32
void on_crash(int sig) {
  static char buf[512];
  std::string p = util::home() + "/.cache/ccdesk/crash.log";
  int fd = open(p.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0644);
  if (fd >= 0) {
    int n = snprintf(buf, sizeof buf, "\n=== crash: signal %d (%s) at %ld\n", sig, strsignal(sig), (long)time(nullptr));
    if (write(fd, buf, n) < 0) {}
    void* fr[64];
    int k = backtrace(fr, 64);
    backtrace_symbols_fd(fr, k, fd);
    close(fd);
  }
  signal(sig, SIG_DFL);
  raise(sig);
}
#endif
}  // namespace

#ifndef _WIN32
void drafts_install_crash_handler() {
  for (int sig : {SIGSEGV, SIGABRT, SIGBUS, SIGFPE, SIGILL}) signal(sig, on_crash);
}
#endif

void App::pump_drafts(bool flush) {
  if (!g_loaded) {
    g_loaded = true;
    g_drafts = util::read_json(path()).value_or(json::object());
    if (!g_drafts.is_object()) g_drafts = json::object();
  }
  double now = util::now();
  for (auto& sp : sessions) {
    Session* s = sp.get();
    if (s->id.empty()) continue;
    Composer& c = composers[s];
    if (g_restored.insert(s).second) {
      if (c.text.empty() && g_drafts.contains(s->id)) {
        auto& d = g_drafts[s->id];
        c.text = d.value("text", std::string());
        if (d.contains("attachments") && d["attachments"].is_array())
          for (auto& a : d["attachments"])
            if (a.is_string() && util::exists(a.get<std::string>())) c.attachments.push_back(a.get<std::string>());
      }
      g_seen[s] = {c.text, c.attachments.size()};
      continue;
    }
    auto& seen = g_seen[s];
    if (seen.first == c.text && seen.second == c.attachments.size()) continue;
    seen = {c.text, c.attachments.size()};
    if (c.text.empty() && c.attachments.empty()) g_drafts.erase(s->id);
    else g_drafts[s->id] = {{"text", c.text}, {"attachments", c.attachments}, {"t", now}};
    if (!g_dirty_since) g_dirty_since = now;
    g_dirty_since = now;  // debounce
  }
  if (g_dirty_since && (flush || now - g_dirty_since > 0.8)) write_now();
}
