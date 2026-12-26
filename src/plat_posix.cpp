#include "plat.h"

#include <algorithm>
#include <alsa/asoundlib.h>
#include <execinfo.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <sys/wait.h>
#include <unistd.h>
#define GLFW_EXPOSE_NATIVE_X11
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>

#include <atomic>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <thread>

#include "util.h"

void plat::init() { signal(SIGPIPE, SIG_IGN); }
std::string plat::home() {
  const char* h = getenv("HOME");
  return h ? h : "/";
}
std::string plat::temp_dir() { return "/tmp"; }
std::string plat::machine_name() {
  char b[256] = "";
  gethostname(b, sizeof b - 1);
  return b;
}
std::string plat::exe_path() {
  char b[4096];
  ssize_t n = readlink("/proc/self/exe", b, sizeof b);
  std::string p = n > 0 ? std::string(b, (size_t)n) : "";
  // Linux adds " (deleted)" once the file was replaced
  if (const std::string gone = " (deleted)"; p.ends_with(gone)) p.resize(p.size() - gone.size());
  return p;
}
std::string plat::norm(std::string p) { return p; }
bool plat::is_abs(const std::string& p) { return !p.empty() && p[0] == '/'; }
std::string plat::file_url(const std::string& p) { return "file://" + p; }
std::string plat::from_file_url(const std::string& u) { return u.starts_with("file://") ? u.substr(7) : u; }

bool plat::exists(const std::string& p) {
  struct stat st;
  return stat(p.c_str(), &st) == 0;
}
bool plat::is_dir(const std::string& p) {
  struct stat st;
  return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}
double plat::mtime(const std::string& p) {
  struct stat st;
  if (stat(p.c_str(), &st) != 0) return 0;
  return st.st_mtim.tv_sec + st.st_mtim.tv_nsec / 1e9;
}
int64_t plat::fsize(const std::string& p) {
  struct stat st;
  if (stat(p.c_str(), &st) != 0) return -1;
  return st.st_size;
}
bool plat::make_dir(const std::string& p) { return mkdir(p.c_str(), 0755) == 0; }
bool plat::replace_file(const std::string& from, const std::string& to) {
  struct stat st;  // keep the permissions of an existing file (settings can be 0600)
  if (stat(to.c_str(), &st) == 0) chmod(from.c_str(), st.st_mode & 07777);
  return rename(from.c_str(), to.c_str()) == 0;
}
bool plat::link(const std::string& target, const std::string& at) { return symlink(target.c_str(), at.c_str()) == 0; }
bool plat::link_exists(const std::string& at) {
  struct stat st;
  return lstat(at.c_str(), &st) == 0;
}
bool plat::can_exec(const std::string& p) { return access(p.c_str(), X_OK) == 0; }

plat::MappedFile::MappedFile(const std::string& path, size_t n) : size(n) {
  int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) return;
  void* m = mmap(nullptr, n, PROT_READ, MAP_PRIVATE, fd, 0);
  close(fd);
  if (m != MAP_FAILED) data = m;
}
plat::MappedFile::~MappedFile() {
  if (data) munmap(const_cast<void*>(data), size);
}

std::string plat::find_exe(const std::string& name, const std::string& path) {
  if (name.find('/') != std::string::npos) return can_exec(name) ? name : "";
  auto dirs = util::split(path.empty() ? "/usr/bin:/bin" : path, ':');
  dirs.push_back(home() + "/.local/bin");
  for (auto& d : dirs)
    if (std::string c = d + "/" + name; can_exec(c)) return c;
  return "";
}

int plat::run_blocking(const std::vector<std::string>& argv, const std::string& cwd) {
  pid_t pid = fork();
  if (pid == 0) {
    if (!cwd.empty() && chdir(cwd.c_str()) != 0) _exit(126);
    std::vector<char*> a;
    for (auto& s : argv) a.push_back(const_cast<char*>(s.c_str()));
    a.push_back(nullptr);
    int nul = ::open("/dev/null", 0);
    dup2(nul, 0);
    dup2(nul, 1);
    dup2(nul, 2);
    execvp(a[0], a.data());
    _exit(127);
  }
  int st = 0;
  if (pid > 0) waitpid(pid, &st, 0);
  return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

void plat::relaunch(const std::string& exe) {
  close_range(3, ~0U, 0);
  execl(exe.c_str(), exe.c_str(), (char*)nullptr);
}

void plat::spawn_detached(const std::vector<std::string>& argv, const std::vector<std::string>& env) {
  if (argv.empty()) return;
  pid_t pid = fork();
  if (pid == 0) {
    setsid();
    if (fork() != 0) _exit(0);  // double fork: no zombie, not our child
    int nul = ::open("/dev/null", O_RDWR);
    dup2(nul, 0);
    dup2(nul, 1);
    dup2(nul, 2);
    for (auto& e : env) putenv(strdup(e.c_str()));
    std::vector<char*> a;
    for (auto& s : argv) a.push_back(const_cast<char*>(s.c_str()));
    a.push_back(nullptr);
    execvp(a[0], a.data());
    _exit(127);
  }
  if (pid > 0) waitpid(pid, nullptr, 0);
}

std::vector<std::string> plat::terminal_cmd(const std::string&, const std::string& script) {
  static const std::pair<const char*, const char*> terminals[] = {
      {"x-terminal-emulator", "-e"}, {"alacritty", "-e"}, {"kitty", "-e"}, {"foot", "-e"}, {"wezterm", "-e"}, {"konsole", "-e"},
      {"gnome-terminal", "--"}, {"ptyxis", "--"}, {"xfce4-terminal", "-x"}, {"st", "-e"}, {"xterm", "-e"}};
  for (auto& [name, flag] : terminals)
    if (std::string exe = util::find_exe(name); !exe.empty()) return {exe, flag, "sh", "-c", script};
  return {};
}

void plat::open_terminal(const std::string& dir) {
  auto cmd = terminal_cmd("", "cd \"$1\" && exec \"${SHELL:-/bin/sh}\"");
  if (cmd.empty()) return;
  cmd.push_back("sh"), cmd.push_back(dir);
  spawn_detached(cmd, {});
}

// without one xdg-open does nothing, silently
static bool has_app(const std::string& mime) {
  std::string h = plat::home();
  for (const std::string& f : {h + "/.config/mimeapps.list", h + "/.local/share/applications/mimeapps.list", h + "/.local/share/applications/mimeinfo.cache",
                               std::string("/etc/xdg/mimeapps.list"), std::string("/usr/local/share/applications/mimeinfo.cache"),
                               std::string("/usr/share/applications/mimeapps.list"), std::string("/usr/share/applications/mimeinfo.cache")}) {
    std::ifstream in(f);
    for (std::string l; std::getline(in, l);)
      if (l.starts_with(mime + "=") && l.size() > mime.size() + 1) return true;
  }
  return false;
}

void plat::open(const std::string& target) {
  std::string path = target.starts_with("file://") ? from_file_url(target) : target;
  std::string opener = util::find_exe("xdg-open");
  if (is_abs(path)) {
    std::error_code ec;
    bool dir = std::filesystem::is_directory(path, ec);
    std::string l = util::lower(path), ext = l.substr(std::min(l.size(), l.rfind('.')));
    static const std::pair<const char*, const char*> kinds[] = {
        {".html", "text/html"},      {".htm", "text/html"},      {".pdf", "application/pdf"}, {".svg", "image/svg+xml"}, {".png", "image/png"},
        {".jpg", "image/jpeg"},      {".jpeg", "image/jpeg"},    {".webp", "image/webp"},     {".gif", "image/gif"},     {".mp4", "video/mp4"},
        {".webm", "video/webm"},     {".mkv", "video/x-matroska"}, {".mp3", "audio/mpeg"},    {".wav", "audio/x-wav"},   {".m4a", "audio/mp4"},
        {".ogg", "audio/ogg"}};
    std::string mime = dir ? "inode/directory" : "text/plain";
    if (!dir)
      for (auto& [e, m] : kinds)
        if (ext == e) mime = m;
    if (opener.empty() || !has_app(mime)) {
      if (dir) return open_terminal(path);
      std::string b = mime.starts_with("video") || mime.starts_with("audio") ? util::find_exe("mpv") : "";
      if (b.empty() && mime != "text/plain") b = browser();
      if (!b.empty()) return spawn_detached({b, path}, {});
      const char* e = getenv("EDITOR");
      std::string ed = e && *e ? e : "vi";
      auto cmd = terminal_cmd(util::basename(path), "exec " + ed + " \"$1\"");
      if (!cmd.empty()) return cmd.push_back("sh"), cmd.push_back(path), spawn_detached(cmd, {});
    }
  }
  if (opener.empty()) opener = browser();
  if (!opener.empty()) spawn_detached({opener, target}, {});
}

std::string plat::browser() {
  for (auto b : {"google-chrome-stable", "google-chrome", "chromium", "chromium-browser", "brave-browser", "microsoft-edge-stable", "vivaldi-stable"})
    if (auto p = util::find_exe(b); !p.empty()) return p;
  return "";
}

bool plat::other_instance_running() {
  std::error_code ec;
  for (auto& e : std::filesystem::directory_iterator("/proc", ec)) {
    std::string pid = e.path().filename().string();
    if (pid.empty() || !isdigit((unsigned char)pid[0]) || pid == std::to_string(getpid())) continue;
    std::ifstream comm("/proc/" + pid + "/comm");
    std::string name;
    if (!std::getline(comm, name) || name != "ccdesk") continue;
    std::ifstream envf("/proc/" + pid + "/environ", std::ios::binary);
    std::string var;
    while (std::getline(envf, var, '\0'))
      if (var == "HOME=" + util::home()) return true;
  }
  return false;
}

// ports something listens on (from /proc/net/tcp*)
std::set<int> plat::listening_ports() {
  std::set<int> v;
  for (const char* f : {"/proc/net/tcp", "/proc/net/tcp6"})
    for (auto& l : util::split(util::read_file(f).value_or(""), '\n')) {
      std::vector<std::string> w;
      for (auto& x : util::split(util::trim(l), ' '))
        if (!x.empty()) w.push_back(x);
      if (w.size() > 3 && w[3] == "0A") {
        auto c = w[1].rfind(':');
        if (c != std::string::npos) v.insert((int)strtol(w[1].c_str() + c + 1, nullptr, 16));
      }
    }
  return v;
}

bool plat::grab_screen(int& w, int& h, std::vector<unsigned char>& px) {
  Display* dpy = glfwGetX11Display();
  if (!dpy) return false;
  Window root = DefaultRootWindow(dpy);
  XWindowAttributes wa;
  XGetWindowAttributes(dpy, root, &wa);
  XImage* img = XGetImage(dpy, root, 0, 0, wa.width, wa.height, AllPlanes, ZPixmap);
  if (!img) return false;
  auto mask_info = [](unsigned long m, int& shift, int& bits) {
    shift = 0;
    bits = 0;
    if (!m) return;
    while (!(m & 1)) {
      m >>= 1;
      shift++;
    }
    while (m & 1) {
      m >>= 1;
      bits++;
    }
  };
  int rs, rb, gs, gb, bs, bb;
  mask_info(img->red_mask, rs, rb);
  mask_info(img->green_mask, gs, gb);
  mask_info(img->blue_mask, bs, bb);
  w = wa.width, h = wa.height;
  px.resize((size_t)w * h * 4);
  for (int y = 0; y < wa.height; y++) {
    const unsigned char* row = (const unsigned char*)img->data + (size_t)y * img->bytes_per_line;
    for (int x = 0; x < wa.width; x++) {
      uint32_t v = img->bits_per_pixel == 32 ? ((const uint32_t*)row)[x] : (uint32_t)XGetPixel(img, x, y);
      unsigned char* p = &px[((size_t)y * wa.width + x) * 4];
      auto ch = [&](int s, int b) { return (unsigned char)(b ? ((v >> s) & ((1u << b) - 1)) * 255 / ((1u << b) - 1) : 0); };
      p[0] = ch(rs, rb);
      p[1] = ch(gs, gb);
      p[2] = ch(bs, bb);
      p[3] = 255;
    }
  }
  XDestroyImage(img);
  return true;
}

bool plat::clipboard_image(const std::string& path) {
  std::string xclip = util::find_exe("xclip");
  if (xclip.empty()) return false;
  std::string cmd = "'" + xclip + "' -selection clipboard -t image/png -o > '" + path + "' 2>/dev/null";
  if (system(cmd.c_str()) != 0 || fsize(path) <= 0) {
    unlink(path.c_str());
    return false;
  }
  return true;
}
void plat::copy_image(const std::string& png) {
  spawn_detached({"sh", "-c", "xclip -selection clipboard -t image/png -i \"$0\"", png}, {});
}
void plat::notify(const std::string& title, const std::string& body) {
  std::string ns = util::find_exe("notify-send");
  if (!ns.empty()) spawn_detached({ns, "-a", "CCDesk", title, body}, {});
}
void plat::style_window(GLFWwindow*) {}
void plat::fatal(const char* what) { fprintf(stderr, "%s\n", what); }
float plat::default_scale() {
  float x = 1, y = 1;
  if (GLFWmonitor* m = glfwGetPrimaryMonitor()) glfwGetMonitorContentScale(m, &x, &y);
  return std::clamp(x, 1.0f, 3.0f);
}
void plat::keep_awake(bool) {}
bool plat::autostart(int) { return false; }
std::string plat::emoji_font() {
  std::string own = home() + "/.local/share/fonts/";
  for (const std::string& d : {own, own + "noto/", std::string("/usr/share/fonts/noto/"), std::string("/usr/share/fonts/noto-emoji/"),
                               std::string("/usr/share/fonts/truetype/noto/"), std::string("/usr/share/fonts/google-noto-emoji-fonts/")})
    if (exists(d + "NotoColorEmoji.ttf")) return d + "NotoColorEmoji.ttf";
  return "";
}

// A tool that grabs the keyboard swallows the key releases, so GLFW thinks they are still held.
void plat::resync_held(GLFWwindow* g_window) {
  static double last = 0;
  if (util::now() - last < 0.2) return;
  static const struct { int gk; KeySym ks; unsigned m; } keys[] = {
      {GLFW_KEY_LEFT_SHIFT, XK_Shift_L, ShiftMask},     {GLFW_KEY_RIGHT_SHIFT, XK_Shift_R, ShiftMask},
      {GLFW_KEY_LEFT_CONTROL, XK_Control_L, ControlMask}, {GLFW_KEY_RIGHT_CONTROL, XK_Control_R, ControlMask},
      {GLFW_KEY_LEFT_ALT, XK_Alt_L, Mod1Mask},          {GLFW_KEY_RIGHT_ALT, XK_Alt_R, Mod1Mask},
      {GLFW_KEY_LEFT_SUPER, XK_Super_L, Mod4Mask},      {GLFW_KEY_RIGHT_SUPER, XK_Super_R, Mod4Mask}};
  bool any = glfwGetMouseButton(g_window, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS;
  for (auto& k : keys) any = any || glfwGetKey(g_window, k.gk) == GLFW_PRESS;
  if (!any) return;
  last = util::now();
  Display* d = glfwGetX11Display();
  Window w = glfwGetX11Window(g_window), root, child;
  int rx, ry, wx, wy;
  unsigned mask = 0;
  if (!d || !XQueryPointer(d, w, &root, &child, &rx, &ry, &wx, &wy, &mask)) return;
  bool sent = false;
  for (auto& k : keys)
    if (glfwGetKey(g_window, k.gk) == GLFW_PRESS && !(mask & k.m)) {
      XEvent e{};
      e.xkey = {KeyRelease, 0, True, d, w, root, None, CurrentTime, wx, wy, rx, ry, mask | k.m,
                (unsigned)XKeysymToKeycode(d, k.ks), True};
      XSendEvent(d, w, True, KeyReleaseMask, &e);
      sent = true;
    }
  if (glfwGetMouseButton(g_window, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS && !(mask & Button1Mask)) {
    XEvent e{};
    e.xbutton = {ButtonRelease, 0, True, d, w, root, None, CurrentTime, wx, wy, rx, ry, mask | Button1Mask, Button1, True};
    XSendEvent(d, w, True, ButtonReleaseMask, &e);
    sent = true;
  }
  if (sent) XFlush(d);
}

namespace {
struct AlsaMic : plat::Mic {
  snd_pcm_t* h = nullptr;
  ~AlsaMic() override { if (h) snd_pcm_close(h); }
  int read(int16_t* buf, int frames) override {
    snd_pcm_sframes_t got = snd_pcm_readi(h, buf, (snd_pcm_uframes_t)frames);
    if (got < 0) snd_pcm_recover(h, (int)got, 1);
    // built-in digital mics have a big constant offset and click when they start
    for (int i = 0; i < got; i++) {
      float x = buf[i];
      if (!seen) in = x;
      out = x - in + 0.985f * out, in = x;
      buf[i] = seen++ < skip ? 0 : (int16_t)std::clamp(out, -32768.0f, 32767.0f);
    }
    return (int)got;
  }
  float in = 0, out = 0;
  int64_t seen = 0, skip = 0;
};
}  // namespace
// "default" is often the headset jack, silent with nothing in it
static std::string pick_mic() {
  std::string dmic;
  for (int c = -1; snd_card_next(&c) == 0 && c >= 0;) {
    snd_hctl_t* h = nullptr;
    if (snd_hctl_open(&h, ("hw:" + std::to_string(c)).c_str(), 0) < 0) continue;
    bool in = false;
    snd_hctl_load(h);
    for (auto* e = snd_hctl_first_elem(h); e; e = snd_hctl_elem_next(e)) {
      std::string n = snd_hctl_elem_get_name(e);
      if (n.find("Mic") == std::string::npos || !n.ends_with(" Jack") || n.find("Phantom") != std::string::npos) continue;
      snd_ctl_elem_value_t* v;
      snd_ctl_elem_value_alloca(&v);
      if (snd_hctl_elem_read(e, v) == 0 && snd_ctl_elem_value_get_boolean(v, 0)) in = true;
    }
    snd_hctl_close(h);
    if (in) return "plughw:" + std::to_string(c) + ",0";
  }
  std::ifstream f("/proc/asound/pcm");  // "01-00: DMIC capture dmic-hifi-0 :  : capture 1"
  for (std::string l; std::getline(f, l);)
    if (int c, d; l.find("DMIC") != std::string::npos && l.find("capture 1") != std::string::npos && sscanf(l.c_str(), "%d-%d", &c, &d) == 2)
      return "plughw:" + std::to_string(c) + "," + std::to_string(d);
  return "default";
}
std::unique_ptr<plat::Mic> plat::Mic::open(const std::string& want, int rate, std::string& err) {
  std::string dev = want == "default" ? pick_mic() : want;
  auto m = std::make_unique<AlsaMic>();
  int r = snd_pcm_open(&m->h, dev.c_str(), SND_PCM_STREAM_CAPTURE, 0);
  if (r >= 0) r = snd_pcm_set_params(m->h, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED, 1, (unsigned)rate, 1, 500000);
  if (r < 0) {
    err = r == -EBUSY ? "Another program is using the microphone, maybe a browser tab. Close it and record again."
                      : "Couldn't open the microphone (" + dev + "): " + snd_strerror(r);
    return nullptr;
  }
  m->skip = rate / 5;
  return m;
}

#include "plat_common.inc"
