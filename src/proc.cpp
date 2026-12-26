#include "proc.h"

#include <fcntl.h>
#include <signal.h>
#ifdef _WIN32
#include <windows.h>
#include "plat_win.h"
#else
#include <sys/wait.h>
#endif
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <thread>

using namespace std::chrono_literals;

namespace {
std::atomic<bool> g_quit{false};
void woke() {
  if (!g_quit && Proc::on_output) Proc::on_output();
}
#ifdef _WIN32
constexpr auto kGrace = 1200ms;  // closing stdin is the polite request there
#else
constexpr auto kGrace = 600ms;
#endif
}  // namespace

struct Proc::State {
  pid_t pid = -1;
#ifdef _WIN32
  void* proc = nullptr;
  void* job = nullptr;
  bool polite = true;
  ~State() {
    if (proc) CloseHandle(proc);
    if (job) CloseHandle(job);
  }
#endif
  std::string tag;
  std::mutex mu;
  std::deque<std::string> lines;
  std::string err_tail;
  std::mutex wmu;
  std::condition_variable wcv;
  std::deque<std::string> out;
  bool in_open = false;
  std::mutex emu;  // no kill() after it was collected: the number may be reused
  std::condition_variable ecv;
  std::atomic<bool> exited{false};
  std::atomic<int> exit_code{0}, open_streams{0};
  bool ending = false;

  void reader(int fd, bool is_err);
  void writer(int fd);
  void reap();
  void close_in() {
    std::lock_guard lk(wmu);
    in_open = false;
    wcv.notify_all();
  }
  bool gone_by(std::chrono::steady_clock::time_point t) {
    std::unique_lock lk(emu);
    return ecv.wait_until(lk, t, [&] { return exited.load(); });
  }
  void kill_now() {
    std::lock_guard lk(emu);
    if (exited) return;
#ifdef _WIN32
    TerminateJobObject(job, 143);
#else
    kill(-pid, SIGKILL);
#endif
  }
  static void run(const std::shared_ptr<State>& s, int in, int out, int err) {
    s->in_open = true, s->open_streams = 2;
    std::thread([s, in] { s->writer(in); }).detach();
    std::thread([s, out] { s->reader(out, false); }).detach();
    std::thread([s, err] { s->reader(err, true); }).detach();
  }
};

namespace {
std::mutex g_mu;
std::vector<std::weak_ptr<Proc::State>> g_ending;

void see_out(const std::function<bool(const Proc::State&)>& which) {
  std::vector<std::shared_ptr<Proc::State>> l;
  {
    std::lock_guard lk(g_mu);
    for (auto& w : g_ending)
      if (auto s = w.lock(); s && !s->exited && which(*s)) l.push_back(s);
  }
  auto t = std::chrono::steady_clock::now() + kGrace;
  for (auto& s : l)
    if (!s->gone_by(t)) s->kill_now();
  for (auto& s : l) s->gone_by(t + 1s);
}
}  // namespace

Proc::Proc() : s_(std::make_shared<State>()) {}
Proc::~Proc() { terminate(); }
bool Proc::running() const { return s_->pid > 0 && !s_->exited; }
bool Proc::exited() const { return s_->exited; }
int Proc::exit_code() const { return s_->exit_code; }
pid_t Proc::pid() const { return s_->pid; }
void Proc::close_stdin() { s_->close_in(); }

void Proc::wait_gone(const std::string& tag) {
  see_out([&](const State& s) { return !tag.empty() && s.tag == tag; });
}
void Proc::finish_all() {
  see_out([](const State&) { return true; });
  g_quit = true;
}

void Proc::terminate(bool wait) {
  close_stdin();
  if (!running()) return;
  auto s = s_;
  if (!s->ending) {
    s->ending = true;
    {
      std::lock_guard lk(g_mu);
      std::erase_if(g_ending, [](auto& w) { auto p = w.lock(); return !p || p->exited; });
      g_ending.push_back(s);
    }
    auto grace = std::chrono::milliseconds(kGrace);
#ifdef _WIN32
    if (!s->polite) grace = 0ms;
#else
    {
      std::lock_guard lk(s->emu);
      if (!s->exited) kill(-s->pid, SIGTERM);
    }
#endif
    std::thread([s, t = std::chrono::steady_clock::now() + grace] {
      if (!s->gone_by(t)) s->kill_now();
    }).detach();
  }
  if (wait) see_out([&](const State& x) { return &x == s.get(); });
}

#ifdef _WIN32
bool Proc::start(const std::vector<std::string>& argv0, const std::vector<std::string>& env0, const std::string& cwd,
                 std::string* err) {
  auto fail = [&](const std::string& what) {
    if (err) *err = what;
    return false;
  };
  auto argv = argv0, env = env0;
  State& s = *s_;
  s.tag = tag;
  s.polite = argv[0] != "/bin/sh";
  plat::sh_through_env(argv, env);
  std::wstring exe, line, wd = plat::wide(cwd), block = plat::env_block(env);
  if (!plat::command_line(argv, exe, line))
    return fail(argv[0] == "/bin/sh" ? "Git for Windows isn't installed (CCDesk runs its scripts in Git Bash)" : argv[0] + " not found");
  HANDLE r[3]{}, w[3]{};
  SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
  for (int i = 0; i < 3; i++) {
    if (!CreatePipe(&r[i], &w[i], &sa, 1 << 16)) return fail("no pipe");
    SetHandleInformation(i == 0 ? w[0] : r[i], HANDLE_FLAG_INHERIT, 0);
  }
  STARTUPINFOEXW si{};
  si.StartupInfo.cb = sizeof si;
  si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
  si.StartupInfo.hStdInput = r[0], si.StartupInfo.hStdOutput = w[1], si.StartupInfo.hStdError = w[2];
  // only these handles, or a child started at the same moment inherits the pipes
  HANDLE give[3] = {r[0], w[1], w[2]};
  SIZE_T n = 0;
  InitializeProcThreadAttributeList(nullptr, 1, 0, &n);
  std::vector<char> mem(n);
  si.lpAttributeList = (LPPROC_THREAD_ATTRIBUTE_LIST)mem.data();
  InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &n);
  UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, give, sizeof give, nullptr, nullptr);
  PROCESS_INFORMATION pi{};
  BOOL ok = CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, TRUE,
                           CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT, block.data(),
                           cwd.empty() ? nullptr : wd.c_str(), &si.StartupInfo, &pi);
  DWORD e = GetLastError();
  DeleteProcThreadAttributeList(si.lpAttributeList);
  CloseHandle(r[0]), CloseHandle(w[1]), CloseHandle(w[2]);
  if (!ok) {
    CloseHandle(w[0]), CloseHandle(r[1]), CloseHandle(r[2]);
    return fail("Windows error " + std::to_string(e) + " starting " + argv[0]);
  }
  // a job holds the process and everything it starts
  s.job = CreateJobObjectW(nullptr, nullptr);
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
  li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_BREAKAWAY_OK;
  SetInformationJobObject(s.job, JobObjectExtendedLimitInformation, &li, sizeof li);
  AssignProcessToJobObject(s.job, pi.hProcess);
  ResumeThread(pi.hThread);
  CloseHandle(pi.hThread);
  s.proc = pi.hProcess;
  s.pid = (pid_t)pi.dwProcessId;
  int in = _open_osfhandle((intptr_t)w[0], _O_BINARY);
  int o = _open_osfhandle((intptr_t)r[1], _O_BINARY | _O_RDONLY), er = _open_osfhandle((intptr_t)r[2], _O_BINARY | _O_RDONLY);
  State::run(s_, in, o, er);
  return true;
}

void Proc::State::reap() {
  if (pid <= 0) return;
  WaitForSingleObject(proc, INFINITE);
  DWORD code = 1;
  GetExitCodeProcess(proc, &code);
  std::lock_guard lk(emu);
  exit_code = (int)code;
  exited = true;
  ecv.notify_all();
}

#else
bool Proc::start(const std::vector<std::string>& argv, const std::vector<std::string>& env, const std::string& cwd,
                 std::string* err) {
  int in[2], out[2], er[2];
  if (pipe2(in, O_CLOEXEC) || pipe2(out, O_CLOEXEC) || pipe2(er, O_CLOEXEC)) {
    if (err) *err = strerror(errno);
    return false;
  }

  // no allocation after fork
  std::map<std::string, std::string> envmap;
  for (char** e = environ; *e; e++) {
    std::string s = *e;
    auto eq = s.find('=');
    if (eq != std::string::npos) envmap[s.substr(0, eq)] = s.substr(eq + 1);
  }
  for (auto& e : env) {
    auto eq = e.find('=');
    if (eq == std::string::npos) continue;
    std::string k = e.substr(0, eq), v = e.substr(eq + 1);
    if (v.empty()) envmap.erase(k);
    else envmap[k] = v;
  }
  std::vector<std::string> envs;
  for (auto& [k, v] : envmap) envs.push_back(k + "=" + v);
  std::vector<char*> envp, args;
  for (auto& s : envs) envp.push_back(const_cast<char*>(s.c_str()));
  envp.push_back(nullptr);
  for (auto& s : argv) args.push_back(const_cast<char*>(s.c_str()));
  args.push_back(nullptr);

  pid_t pid = fork();
  if (pid < 0) {
    if (err) *err = strerror(errno);
    return false;
  }
  if (pid == 0) {
    dup2(in[0], 0);
    dup2(out[1], 1);
    dup2(er[1], 2);
    setpgid(0, 0);  // own process group so terminate() reaches its children too
    if (!cwd.empty() && chdir(cwd.c_str()) != 0) _exit(126);
    execvpe(args[0], args.data(), envp.data());
    _exit(127);
  }
  close(in[0]);
  close(out[1]);
  close(er[1]);
  s_->tag = tag;
  s_->pid = pid;
  State::run(s_, in[1], out[0], er[0]);
  return true;
}

void Proc::State::reap() {
  if (pid <= 0) return;
  siginfo_t si;
  while (waitid(P_PID, (id_t)pid, &si, WEXITED | WNOWAIT) < 0 && errno == EINTR) {}
  std::lock_guard lk(emu);
  int st = 0;
  if (waitpid(pid, &st, 0) == pid) exit_code = WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
  exited = true;
  ecv.notify_all();
}

#endif

void Proc::State::reader(int fd, bool is_err) {
  std::string buf;
  char tmp[65536];
  for (;;) {
    ssize_t n = read(fd, tmp, sizeof tmp);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) break;
    if (is_err) {
      std::lock_guard lk(mu);
      err_tail.append(tmp, (size_t)n);
      if (err_tail.size() > 16384) err_tail.erase(0, err_tail.size() - 16384);
      continue;
    }
    buf.append(tmp, (size_t)n);
    size_t start = 0, nl;
    bool any = false;
    {
      std::lock_guard lk(mu);
      while ((nl = buf.find('\n', start)) != std::string::npos) {
        size_t e = nl > start && buf[nl - 1] == '\r' ? nl - 1 : nl;  // some Windows programs end lines with \r\n
        if (e > start) lines.emplace_back(buf, start, e - start);
        start = nl + 1;
        any = true;
      }
    }
    buf.erase(0, start);
    if (any) woke();
  }
  close(fd);
  if (!is_err && !buf.empty()) {
    std::lock_guard lk(mu);
    lines.push_back(buf);
  }
  if (--open_streams == 0) {
    reap();
    woke();
  }
}

void Proc::State::writer(int fd) {
  std::unique_lock lk(wmu);
  for (;;) {
    wcv.wait(lk, [&] { return !out.empty() || !in_open; });
    if (out.empty()) break;
    std::string l = std::move(out.front());
    out.pop_front();
    lk.unlock();
    size_t at = 0;
    while (at < l.size()) {
      ssize_t n = write(fd, l.data() + at, l.size() - at);
      if (n < 0 && errno == EINTR) continue;
      if (n <= 0) break;
      at += (size_t)n;
    }
    lk.lock();
    if (at < l.size()) in_open = false, out.clear();
  }
  lk.unlock();
  close(fd);
}

void Proc::write_line(const std::string& line) {
  std::lock_guard lk(s_->wmu);
  if (!s_->in_open) return;
  s_->out.push_back(line + "\n");
  s_->wcv.notify_all();
}

bool Proc::next_line(std::string& out) {
  std::lock_guard lk(s_->mu);
  if (s_->lines.empty()) return false;
  out = std::move(s_->lines.front());
  s_->lines.pop_front();
  return true;
}

std::string Proc::stderr_tail() {
  std::lock_guard lk(s_->mu);
  return s_->err_tail;
}
