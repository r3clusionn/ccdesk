#include "update.h"

#include <GLFW/glfw3.h>

#include <memory>

#include "app.h"
#include "settings_ui.h"
#include "imgui_internal.h"
#include "proc.h"
#include "util.h"
#include "version.h"

void wake_ui();
extern GLFWwindow* g_window;

using namespace theme;
namespace {
const char* kReleases = "https://github.com/r3clusionn/ccdesk/releases";
struct Up {
  App* app = nullptr;
  std::string exe, ready, err, out;
  double next = 0, checked = 0, sure = 0;
  std::unique_ptr<Proc> job;
  bool asked = false, restart = false, enabled = false;
} U;

// $1 this program, $2 releases page, $3 this version
const char* kScript = R"SH(
v=$(curl -fsSLI --max-time 30 -o /dev/null -w '%{url_effective}' "$2/latest") || { echo "No connection to GitHub"; exit 1; }
v=${v##*/}
case "$v" in v[0-9]*) ;; *) echo same; exit 0 ;; esac
[ "$v" = "$3" ] && { echo same; exit 0; }
to=$(dirname "$1"); new="$to/ccdesk-new"
[ -w "$to" ] || { echo "$v is out, but $to can't be written to"; exit 1; }
rm -rf "$new"; mkdir "$new" && cd "$new" || exit 1
trap 'cd "$to"; rm -rf "$new"' EXIT
case "$1" in
  *.exe) f=ccdesk-windows-x64.zip exe=ccdesk.exe tar="$SYSTEMROOT/System32/tar.exe" ;;
  *) f=ccdesk-linux-x86_64.tar.gz exe=ccdesk tar=tar ;;
esac
curl -fsSL -o "$f" "$2/download/$v/$f" || { echo "The download failed"; exit 1; }
"$tar" -xf "$f" || { echo "The download couldn't be unpacked"; exit 1; }
[ "$("./$exe" --version)" = "$v" ] || { echo "The new version doesn't start"; exit 1; }
rm -f "$1.old"
mv -f "$1" "$1.old" && { mv -f "$exe" "$1" || { mv -f "$1.old" "$1"; false; }; } || { echo "The old version couldn't be replaced"; exit 1; }
echo "ready $v"
)SH";

int working() {
  int n = 0;
  App& a = *U.app;
  for (auto& s : a.sessions) {
    auto& m = a.store.session_meta(s->id);
    if (s->busy || !s->bg_live.empty() || !s->loop.empty() || a.limit_wait.count(s->id) || a.docs_first.count(s->id) ||
        a.wrapping.count(s->id) || m.overnight_until > util::now())
      n++;
  }
  return n;
}
bool automatic() { return U.app->store.cfg.value("auto_update", true); }

void go() {
  json l = json::array();
  App& a = *U.app;
  for (auto& s : a.sessions)
    if (!s->id.empty() && !s->retired) l.push_back({{"id", s->id}, {"cwd", s->cwd}, {"cur", s.get() == a.cur()}});
  a.store.cfg["reopen"] = {{"chats", l}, {"project", a.project}, {"at", util::now()}};
  a.save_config();
  U.restart = true;
  glfwSetWindowShouldClose(g_window, 1);
  wake_ui();
}
void ask() {
  int n = working();
  if (n && util::now() - U.sure > 6) {
    U.sure = util::now();
    U.app->toast(std::to_string(n) + (n == 1 ? " chat is" : " chats are") + " still working and would stop. Press again to restart anyway.", warn);
    return;
  }
  go();
}
std::string when(double t) {
  int m = (int)((util::now() - t) / 60);
  return t <= 0 ? "not yet" : m < 2 ? "just now" : std::to_string(m) + " minutes ago";
}
}  // namespace

std::string update::version() { return CCDESK_VERSION; }
std::string update::relaunch() {
  if (!U.restart) return "";
  return U.exe;
}
void update::check() {
  U.next = 0, U.asked = true;
  wake_ui();
}

void update::init(App& app) {
  U.app = &app;
  U.exe = plat::exe_path();
  U.next = util::now() + 20;
  U.enabled = version()[0] == 'v' && !version().contains('-');
  struct Planned {
    App& a;
    ~Planned() { a.reopen_planned(); }
  } planned{app};
  json r = app.store.cfg.value("reopen", json());
  if (!r.is_object()) return;
  app.store.cfg.erase("reopen");
  app.save_config();
  if (util::now() - r.value("at", 0.0) > 600) return;
  std::string cur;
  for (auto& c : r.value("chats", json::array())) {
    std::string id = c.value("id", std::string());
    for (auto& si : app.store.sessions_for(c.value("cwd", std::string())))
      if (si.id == id) {
        app.open_session(si);
        if (c.value("cur", false)) cur = id;
        break;
      }
  }
  if (std::string p = r.value("project", std::string()); !p.empty()) app.project = p;
  if (Session* s = app.find(cur)) app.select(s);
  app.toast("CCDesk is up to date", ok);
}

void update::pump(App& app) {
  double now = util::now();
  if (U.job) {
    std::string l;
    bool done = U.job->exited();
    while (U.job->next_line(l)) U.out = l;
    if (done) {
      U.checked = now;
      if (U.out.starts_with("ready ")) U.ready = U.out.substr(6), U.err.clear();
      else if (U.out == "same") U.err.clear();
      else U.err = U.out.empty() ? U.job->stderr_tail() : U.out;
      if (U.asked && U.ready.empty()) app.toast(U.err.empty() ? "CCDesk is up to date" : "Update failed: " + U.err, U.err.empty() ? ok : warn);
      U.asked = false;
      U.job.reset();
    }
  }
  if (!U.enabled) return;
  if (now >= U.next && !U.job && U.ready.empty() && (automatic() || U.asked)) {
    U.next = now + 1800;
    U.out.clear();
    U.job = std::make_unique<Proc>();
    std::string e;
    if (!U.job->start({"/bin/sh", "-c", kScript, "sh", U.exe, kReleases, version()}, {}, util::home(), &e)) U.err = e, U.job.reset();
  }
}

void update::draw_button(float w) {
  if (U.ready.empty()) return;
  if (ui::ghost_button(IC_REFRESH "  Update ready: restart", ImVec2(w, 0))) ask();
  if (ImGui::IsItemHovered())
    ui::tooltip("Closes and opens CCDesk again with the same chats.");
}

void update::draw_card(App& app) {
  sui::status("Version", version() + (U.ready.empty() ? "" : ", a newer one is ready"), U.ready.empty() ? 0 : ok);
  if (!U.err.empty()) sui::status("Last try", U.err, warn);
  if (!U.enabled) {
    sui::status("Updates", "Built from source, so it doesn't update itself");
    return;
  }
  bool on = automatic();
  if (sui::sw("Download updates by itself", &on, "Gets each new release. You restart with the button in the sidebar; your chats open again.",
              "automatic updates"))
    app.store.cfg["auto_update"] = on, sui::touch();
  if (!U.ready.empty()) {
    if (sui::action("The new version is ready", IC_REFRESH "  Restart now", nullptr, "update")) ask();
  } else if (sui::action(("Looked for updates: " + (U.job ? std::string("looking now…") : when(U.checked))).c_str(), IC_REFRESH "  Look now")) {
    check();
  }
}
