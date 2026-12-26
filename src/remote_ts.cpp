#include "remote_ts.h"

#include <memory>

#include "app.h"
#include "proc.h"
#include "util.h"

namespace {
const char* kSocks = "127.0.0.1:47811";
struct T {
  ts::St st = ts::St::None;
  std::string err, ip, url;
  std::vector<ts::Peer> peers;
  std::unique_ptr<Proc> daemon, job, up, install;
  std::string out;
  double next = 0, started = 0;
  bool want_login = false, checked = false;
} X;

std::string dir() { return util::home() + "/.local/share/ccdesk/tailscale"; }
std::string cli() {
  if (plat::win) {
    static std::string p;
    if (p.empty()) {
      p = util::find_exe("tailscale");
      if (p.empty() && util::exists("C:/Program Files/Tailscale/tailscale.exe")) p = "C:/Program Files/Tailscale/tailscale.exe";
    }
    return p;
  }
  return util::exists(dir() + "/tailscaled") ? dir() + "/tailscale" : "";
}
std::vector<std::string> call(std::vector<std::string> a) {
  std::vector<std::string> v = {cli()};
  if (!plat::win) v.push_back("--socket=" + dir() + "/ts.sock");
  v.insert(v.end(), a.begin(), a.end());
  return v;
}

void read_status(const std::string& txt) {
  json j = json::parse(txt, nullptr, false);
  if (!j.is_object()) return;
  std::string b = j.value("BackendState", std::string());
  X.url = j.contains("AuthURL") && j["AuthURL"].is_string() ? j["AuthURL"].get<std::string>() : "";
  X.st = b == "Running" ? ts::St::On : b == "NeedsLogin" || b == "NeedsMachineAuth" ? ts::St::Login : b == "Stopped" ? ts::St::Off : ts::St::Starting;
  X.ip.clear(), X.peers.clear();
  auto ip4 = [](const json& n) -> std::string {
    if (n.contains("TailscaleIPs") && n["TailscaleIPs"].is_array())
      for (auto& i : n["TailscaleIPs"])
        if (i.is_string() && i.get<std::string>().find(':') == std::string::npos) return i;
    return "";
  };
  if (j.contains("Self") && j["Self"].is_object()) X.ip = ip4(j["Self"]);
  if (j.contains("Peer") && j["Peer"].is_object())
    for (auto& [k, p] : j["Peer"].items()) {
      ts::Peer q{p.value("HostName", std::string()), ip4(p), p.value("OS", std::string()), p.value("Online", false)};
      if (!q.ip.empty()) X.peers.push_back(q);
    }
  if (X.st == ts::St::Login && X.want_login && X.url.starts_with("https://login.tailscale.com/")) X.want_login = false, util::open_url(X.url);
}

bool finish(std::unique_ptr<Proc>& p, std::string* out) {
  std::string l;
  while (p->next_line(l))
    if (out) *out += l + "\n";
  if (!p->exited()) return false;
  while (p->next_line(l))
    if (out) *out += l + "\n";
  return true;
}
}  // namespace

ts::St ts::state() { return X.st; }
const std::string& ts::error() { return X.err; }
const std::vector<ts::Peer>& ts::peers() { return X.peers; }
std::string ts::my_ip() { return X.ip; }
std::string ts::socks() { return !plat::win && !cli().empty() ? kSocks : ""; }

void ts::setup() {
  X.err.clear();
  if (plat::win) {
    if (cli().empty()) util::open_url("https://tailscale.com/download/windows");
    X.next = 0;
    return;
  }
  if (!cli().empty() || X.install) return;
  X.st = St::Installing;
  X.install = std::make_unique<Proc>();
  std::string e;
  if (!X.install->start({"/bin/sh", "-c",
                         "set -e; mkdir -p \"$1\"; cd \"$1\"; a=amd64; [ \"$(uname -m)\" = aarch64 ] && a=arm64; "
                         "f=$(curl -fsSL 'https://pkgs.tailscale.com/stable/?mode=json' | grep -o \"tailscale_[0-9.]*_$a.tgz\" | head -1); [ -n \"$f\" ]; "
                         "curl -fsSL -o t.tgz \"https://pkgs.tailscale.com/stable/$f\"; s=$(curl -fsSL \"https://pkgs.tailscale.com/stable/$f.sha256\"); "
                         "echo \"$s  t.tgz\" | sha256sum -c - >/dev/null; rm -rf x; mkdir x; tar xzf t.tgz -C x --strip-components=1; "
                         "mv x/tailscale x/tailscaled .; rm -rf x t.tgz",
                         "sh", dir()},
                        {}, util::home(), &e))
    X.err = e, X.st = St::None, X.install.reset();
}

void ts::login() {
  X.want_login = true, X.next = 0;
  if (X.up && !X.up->exited()) return;
  X.up = std::make_unique<Proc>();
  X.err.clear();
  std::vector<std::string> a = {"up"};
  if (!plat::win) a.insert(a.end(), {"--accept-dns=false", "--hostname=" + plat::machine_name()});
  if (!X.up->start(call(a), {}, util::home(), &X.err)) X.up.reset();
}

void ts::pump(bool want) {
  if (X.install && finish(X.install, &X.out)) {
    X.err = X.install->exit_code() ? "Tailscale couldn't be downloaded: " + util::ellipsize(util::trim(X.install->stderr_tail()), 160) : "";
    X.install.reset(), X.out.clear();
    X.st = St::None, X.next = 0;
    if (X.err.empty()) want = true;
  }
  if (X.install) return;
  if (X.job) {
    if (finish(X.job, &X.out)) {
      int c = X.job->exit_code();
      X.job.reset();
      if (X.out.find("BackendState") != std::string::npos) read_status(X.out);
      else if (c && !plat::win && want && !X.daemon) {
        X.daemon = std::make_unique<Proc>();
        std::string e;
        if (X.daemon->start({dir() + "/tailscaled", "--tun=userspace-networking", std::string("--socks5-server=") + kSocks, "--statedir=" + dir(),
                             "--socket=" + dir() + "/ts.sock", "--port=0", "--no-logs-no-support"}, {}, util::home(), &e))
          X.st = St::Starting, X.next = util::now() + 1, X.started = util::now();
        else X.err = e, X.daemon.reset();
      } else if (c && plat::win) X.st = St::Off;
      X.out.clear();
    }
    return;
  }
  if (X.daemon) {
    std::string l;
    while (X.daemon->next_line(l)) {}
    if (X.daemon->exited()) X.daemon.reset(), X.st = St::Off, X.next = util::now() + 10;
  }
  if (X.up && finish(X.up, nullptr)) {
    if (X.up->exit_code()) X.want_login = false, X.err = "Tailscale couldn't sign in: " + util::ellipsize(util::trim(X.up->stderr_tail()), 200);
    X.up.reset(), X.next = 0;
  }
  if (X.up) want = true;
  if (!want && !X.checked && cli().empty()) return;
  if (!want && X.daemon) {
    X.daemon.reset(), X.st = St::Off;
    return;
  }
  if (cli().empty() || (!want && X.checked) || util::now() < X.next) return;
  X.checked = true;
  X.next = util::now() + (X.st == St::On ? 60 : 2);
  X.job = std::make_unique<Proc>();
  if (!X.job->start(call({"status", "--json"}), {}, util::home())) X.job.reset();
}

void ts::shutdown() { X.job.reset(), X.up.reset(), X.install.reset(), X.daemon.reset(); }
