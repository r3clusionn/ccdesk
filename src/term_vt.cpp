#include <vterm.h>

#ifdef _WIN32
#include <winsock2.h>
#include <windows.h>
#include "plat_win.h"
#else
#include <fcntl.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
#endif

#include <atomic>
#include <deque>
#include <mutex>
#include <thread>

#include "app.h"
#include "imgui_internal.h"

using namespace theme;

namespace {
struct Pty {
#ifdef _WIN32
  HPCON con = nullptr;
  HANDLE in = nullptr, out = nullptr, proc = nullptr;
#else
  int fd = -1;
  pid_t pid = 0;
#endif
  std::thread thr;
  std::mutex m;
  std::string got;
  std::atomic<bool> dead{false};

  bool start(const std::string& cwd, int cols, int rows) {
#ifdef _WIN32
    HANDLE pin, pout;
    if (!CreatePipe(&pin, &in, nullptr, 0) || !CreatePipe(&out, &pout, nullptr, 0)) return false;
    if (FAILED(CreatePseudoConsole({(SHORT)cols, (SHORT)rows}, pin, pout, 0, &con))) return false;
    CloseHandle(pin), CloseHandle(pout);
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof si;
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;  // no handles: the pseudo console provides them
    SIZE_T n = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &n);
    std::vector<char> mem(n);
    si.lpAttributeList = (LPPROC_THREAD_ATTRIBUTE_LIST)mem.data();
    InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &n);
    UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE, con, sizeof con, nullptr, nullptr);
    std::wstring exe, line, wd = plat::wide(cwd), env = plat::env_block({"CLAUDECODE="});
    std::string sh = util::find_exe("pwsh").empty() ? "powershell" : "pwsh";
    if (!plat::command_line({sh, "-NoLogo"}, exe, line)) return false;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, FALSE, EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT, env.data(),
                        wd.c_str(), &si.StartupInfo, &pi))
      return false;
    CloseHandle(pi.hThread);
    proc = pi.hProcess;
    thr = std::thread([this] {
      std::thread([p = proc, this] { WaitForSingleObject(p, INFINITE); dead = true; wake(); }).detach();
      char b[65536];
      DWORD k;
      while (ReadFile(out, b, sizeof b, &k, nullptr) && k) push(b, k);
    });
#else
    fd = posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC);
    if (fd < 0 || grantpt(fd) || unlockpt(fd)) return false;
    std::string name = ptsname(fd);
    resize(cols, rows);
    const char* shell = getenv("SHELL");
    pid = fork();
    if (pid == 0) {
      setsid();
      int s = open(name.c_str(), O_RDWR);
      ioctl(s, TIOCSCTTY, 0);
      dup2(s, 0), dup2(s, 1), dup2(s, 2);
      if (chdir(cwd.c_str())) {}
      unsetenv("CLAUDECODE");
      setenv("TERM", "xterm-256color", 1);
      execl(shell && *shell ? shell : "/bin/sh", shell && *shell ? shell : "sh", (char*)nullptr);
      _exit(127);
    }
    thr = std::thread([this] {
      char b[65536];
      ssize_t k;
      while ((k = ::read(fd, b, sizeof b)) > 0) push(b, (size_t)k);
      dead = true;
      wake();
    });
#endif
    return true;
  }
  static void wake() {
    if (Proc::on_output) Proc::on_output();
  }
  void push(const char* b, size_t n) {
    for (;;) {  // `yes` must not fill the memory
      std::unique_lock l(m);
      if (got.size() < 1 << 20) {
        got.append(b, n);
        break;
      }
      l.unlock();
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
      if (dead) return;
    }
    wake();
  }
  void write(const char* b, size_t n) {
    if (dead) return;
#ifdef _WIN32
    DWORD k;
    WriteFile(in, b, (DWORD)n, &k, nullptr);
#else
    while (n) {
      ssize_t k = ::write(fd, b, n);
      if (k <= 0) break;
      b += k, n -= (size_t)k;
    }
#endif
  }
  void resize(int cols, int rows) {
#ifdef _WIN32
    if (con) ResizePseudoConsole(con, {(SHORT)cols, (SHORT)rows});
#else
    winsize ws{(unsigned short)rows, (unsigned short)cols, 0, 0};
    ioctl(fd, TIOCSWINSZ, &ws);
#endif
  }
  ~Pty() {
    bool was = dead.exchange(true);
    (void)was;
#ifdef _WIN32
    if (con) ClosePseudoConsole(con);
    if (proc) TerminateProcess(proc, 0);
    if (thr.joinable()) thr.join();
    if (in) CloseHandle(in);
    if (out) CloseHandle(out);
#else
    if (pid > 0) kill(-pid, SIGHUP), kill(pid, SIGKILL), waitpid(pid, nullptr, 0);
    if (thr.joinable()) thr.join();
    if (fd >= 0) close(fd);
#endif
  }
};

struct Vt {
  VTerm* vt = nullptr;
  VTermScreen* scr = nullptr;
  std::unique_ptr<Pty> pty;
  int cols = 0, rows = 0;
  VTermPos cur{0, 0};
  bool cur_on = true, alt = false;
  int mouse = 0;
  std::deque<std::vector<VTermScreenCell>> back;
  int off = 0;
  int sa = -1, sb = -1;  // line * 4096 + column
  bool drag = false;
  int look = -1;
  ~Vt() {
    pty.reset();
    if (vt) vterm_free(vt);
  }
};
std::map<std::string, std::unique_ptr<Vt>> g_vt;

int cb_move(VTermPos p, VTermPos, int, void* u) { return ((Vt*)u)->cur = p, 1; }
int cb_prop(VTermProp p, VTermValue* v, void* u) {
  auto* t = (Vt*)u;
  if (p == VTERM_PROP_CURSORVISIBLE) t->cur_on = v->boolean;
  if (p == VTERM_PROP_ALTSCREEN) t->alt = v->boolean, t->off = 0;
  if (p == VTERM_PROP_MOUSE) t->mouse = v->number;
  return 1;
}
int cb_push(int cols, const VTermScreenCell* c, void* u) {
  auto* t = (Vt*)u;
  t->back.emplace_back(c, c + cols);
  if (t->back.size() > 5000) {
    t->back.pop_front();
    if (t->sa >= 0) t->sa -= 4096, t->sb -= 4096;
    if (t->sa < 0 || t->sb < 0) t->sa = t->sb = -1;
  } else if (t->off) t->off++;
  return 1;
}
int cb_pop(int cols, VTermScreenCell* c, void* u) {
  auto* t = (Vt*)u;
  if (t->back.empty()) return 0;
  auto& l = t->back.back();
  for (int i = 0; i < cols; i++) {
    if (i < (int)l.size()) c[i] = l[(size_t)i];
    else c[i] = VTermScreenCell{}, c[i].width = 1, vterm_state_get_default_colors(vterm_obtain_state(t->vt), &c[i].fg, &c[i].bg);
  }
  t->back.pop_back();
  return 1;
}
const VTermScreenCallbacks kCb = {nullptr, nullptr, cb_move, cb_prop, nullptr, nullptr, cb_push, cb_pop, nullptr};

ImU32 col(const VTermScreen* s, VTermColor c) {
  if (VTERM_COLOR_IS_DEFAULT_FG(&c)) return theme::text;
  if (VTERM_COLOR_IS_DEFAULT_BG(&c)) return code_bg;
  vterm_screen_convert_color_to_rgb(s, &c);
  return IM_COL32(c.rgb.red, c.rgb.green, c.rgb.blue, 255);
}

bool cell(Vt& t, int line, int c, VTermScreenCell& out) {
  int nb = (int)t.back.size();
  if (line < nb) {
    auto& l = t.back[(size_t)line];
    if (c >= (int)l.size()) return false;
    out = l[(size_t)c];
    return true;
  }
  return vterm_screen_get_cell(t.scr, {line - nb, c}, &out);
}

std::string selected(Vt& t) {
  int a = std::min(t.sa, t.sb), b = std::max(t.sa, t.sb);
  if (a < 0 || a == b) return "";
  std::string o;
  for (int l = a / 4096; l <= b / 4096; l++) {
    std::string row;
    for (int c = l == a / 4096 ? a % 4096 : 0; c < (l == b / 4096 ? b % 4096 : t.cols); c++) {
      VTermScreenCell k{};
      if (!cell(t, l, c, k) || k.chars[0] == (uint32_t)-1) continue;
      if (!k.chars[0]) row += ' ';
      for (int i = 0; i < VTERM_MAX_CHARS_PER_CELL && k.chars[i]; i++) {
        char u[5];
        ImTextCharToUtf8(u, k.chars[i]);
        row += u;
      }
    }
    while (!row.empty() && row.back() == ' ') row.pop_back();
    o += row + (l < b / 4096 ? "\n" : "");
  }
  return o;
}
}  // namespace

void vt_shutdown() { g_vt.clear(); }

void App::draw_terminal(Session* s, float x, float y, float w, float h) {
  if (!s) return;
  float fs = text_size() * 0.92f, pad = S(6);
  float cw = F.mono->CalcTextSizeA(fs, FLT_MAX, 0, "MMMMMMMMMM").x / 10, ch = std::round(fs * 1.28f);
  int cols = std::clamp((int)((w - pad * 2) / cw), 10, 1000), rows = std::clamp((int)((h - pad * 2) / ch), 2, 500);
  auto& p = g_vt[s->id];
  if (p && p->pty->dead && !p->pty->thr.joinable()) p.reset();
  if (!p) {
    p = std::make_unique<Vt>();
    p->vt = vterm_new(rows, cols);
    p->cols = cols, p->rows = rows;
    vterm_set_utf8(p->vt, 1);
    p->scr = vterm_obtain_screen(p->vt);
    vterm_screen_set_callbacks(p->scr, &kCb, p.get());
    vterm_screen_enable_altscreen(p->scr, 1);
    vterm_screen_reset(p->scr, 1);
    p->pty = std::make_unique<Pty>();
    vterm_output_set_callback(p->vt, [](const char* b, size_t n, void* u) { ((Pty*)u)->write(b, n); }, p->pty.get());
    if (!p->pty->start(s->cwd, cols, rows)) {
      p.reset();
      term_open = false;
      toast("Couldn't start the terminal.", bad);
      return;
    }
  }
  Vt& t = *p;
  if (t.look != scheme_gen) {
    t.look = scheme_gen;
    auto vc = [](ImU32 c) {
      VTermColor r;
      vterm_color_rgb(&r, c & 0xff, (c >> 8) & 0xff, (c >> 16) & 0xff);
      return r;
    };
    VTermColor fg = vc(theme::text), bgc = vc(code_bg);
    vterm_screen_set_default_colors(t.scr, &fg, &bgc);
    for (int i = 0; i < 16; i++) {
      VTermColor c = vc(term_colors[i]);
      vterm_state_set_palette_color(vterm_obtain_state(t.vt), i, &c);
    }
  }
  std::string in;
  {
    std::lock_guard l(t.pty->m);
    in.swap(t.pty->got);
  }
  if (!in.empty()) vterm_input_write(t.vt, in.data(), in.size());
  if (t.pty->dead && in.empty()) {
    p.reset();
    term_open = false;
    return;
  }
  if (cols != t.cols || rows != t.rows) {
    t.cols = cols, t.rows = rows;
    vterm_set_size(t.vt, rows, cols);
    t.pty->resize(cols, rows);
    t.sa = t.sb = -1;
  }

  ImGui::SetCursorScreenPos(ImVec2(x, y));
  ImGui::PushStyleColor(ImGuiCol_ChildBg, code_bg);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
  ImGui::BeginChild("##vt", ImVec2(w, h), 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoNav);
  ImGuiIO& io = ImGui::GetIO();
  ImGui::InvisibleButton("##k", ImVec2(w, h));
  static std::string want_focus;
  if (ImGui::IsWindowAppearing() || want_focus != s->id) ImGui::SetWindowFocus(), ImGui::ClearActiveID(), want_focus = s->id;
  ImGuiContext& g = *ImGui::GetCurrentContext();
  bool typing = g.ActiveId && g.InputTextState.ID == g.ActiveId;
  bool hov = ImGui::IsItemHovered(), foc = ImGui::IsWindowFocused() && !typing;
  terminal_focused = foc;
  if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_TextInput);
  int nb = (int)t.back.size(), top = nb - t.off;
  auto at_mouse = [&] {
    int c = std::clamp((int)std::floor((io.MousePos.x - x - pad) / cw + 0.5f), 0, cols);
    int l = std::clamp((int)std::floor((io.MousePos.y - y - pad) / ch), 0, rows - 1) + top;
    return std::max(0, l) * 4096 + c;
  };
  auto mod = (VTermModifier)((io.KeyShift ? VTERM_MOD_SHIFT : 0) | (io.KeyCtrl ? VTERM_MOD_CTRL : 0) | (io.KeyAlt ? VTERM_MOD_ALT : 0));
  auto paste = [&] {
    const char* c = ImGui::GetClipboardText();
    if (!c || !*c) return;
    vterm_keyboard_start_paste(t.vt);
    std::string v = util::replace_all(util::replace_all(c, "\r\n", "\r"), "\n", "\r");
    t.pty->write(v.data(), v.size());
    vterm_keyboard_end_paste(t.vt);
    t.off = 0;
  };
  if (hov) ui::raw_wheel();
  if (hov && io.MouseWheel != 0) {
    if (t.mouse) {
      vterm_mouse_move(t.vt, (int)((io.MousePos.y - y - pad) / ch), (int)((io.MousePos.x - x - pad) / cw), mod);
      vterm_mouse_button(t.vt, io.MouseWheel > 0 ? 4 : 5, true, mod);
    } else if (t.alt) {  // less, vim: the arrows scroll
      for (int i = 0; i < 3; i++) vterm_keyboard_key(t.vt, io.MouseWheel > 0 ? VTERM_KEY_UP : VTERM_KEY_DOWN, VTERM_MOD_NONE);
    } else t.off = std::clamp(t.off + (int)std::lround(io.MouseWheel * 3), 0, nb);
  }
  bool to_app = t.mouse && !io.KeyShift;  // a program that uses the mouse gets it; Shift selects anyway
  if (to_app && hov) {
    vterm_mouse_move(t.vt, (int)((io.MousePos.y - y - pad) / ch), (int)((io.MousePos.x - x - pad) / cw), mod);
    for (int b = 0; b < 3; b++) {
      if (ImGui::IsMouseClicked(b)) vterm_mouse_button(t.vt, b == 0 ? 1 : b == 1 ? 3 : 2, true, mod);
      if (ImGui::IsMouseReleased(b)) vterm_mouse_button(t.vt, b == 0 ? 1 : b == 1 ? 3 : 2, false, mod);
    }
  } else {
    if (hov && ImGui::IsMouseClicked(0)) t.sa = t.sb = at_mouse(), t.drag = true;
    if (t.drag && ImGui::IsMouseDown(0)) t.sb = at_mouse();
    if (!ImGui::IsMouseDown(0)) t.drag = false;
    if (hov && ImGui::IsMouseDoubleClicked(0)) {
      int m = at_mouse(), l = m / 4096, a = std::min(m % 4096, cols - 1), b = a;
      auto word = [&](int c) {
        VTermScreenCell k{};
        return c >= 0 && c < cols && cell(t, l, c, k) && k.chars[0] && k.chars[0] != ' ';
      };
      while (word(a - 1)) a--;
      while (word(b)) b++;
      t.sa = l * 4096 + a, t.sb = l * 4096 + b, t.drag = false;
    }
    if (hov && ImGui::IsMouseClicked(1)) {
      if (std::string v = selected(t); !v.empty()) util::set_clipboard(v), t.sa = t.sb = -1;
      else paste();
    }
  }
  if (foc) {
    ImGui::GetCurrentContext()->WantTextInputNextFrame = 1;
    bool sel = t.sa >= 0 && t.sa != t.sb, altgr = io.KeyCtrl && io.KeyAlt && io.InputQueueCharacters.Size;
    auto pressed = [](ImGuiKey k) { return ImGui::IsKeyPressed(k, true); };
    static const struct { ImGuiKey k; VTermKey v; } keys[] = {
        {ImGuiKey_Enter, VTERM_KEY_ENTER}, {ImGuiKey_KeypadEnter, VTERM_KEY_ENTER}, {ImGuiKey_Tab, VTERM_KEY_TAB}, {ImGuiKey_Backspace, VTERM_KEY_BACKSPACE},
        {ImGuiKey_Escape, VTERM_KEY_ESCAPE}, {ImGuiKey_UpArrow, VTERM_KEY_UP}, {ImGuiKey_DownArrow, VTERM_KEY_DOWN}, {ImGuiKey_LeftArrow, VTERM_KEY_LEFT},
        {ImGuiKey_RightArrow, VTERM_KEY_RIGHT}, {ImGuiKey_Insert, VTERM_KEY_INS}, {ImGuiKey_Delete, VTERM_KEY_DEL}, {ImGuiKey_Home, VTERM_KEY_HOME},
        {ImGuiKey_End, VTERM_KEY_END}, {ImGuiKey_PageUp, VTERM_KEY_PAGEUP}, {ImGuiKey_PageDown, VTERM_KEY_PAGEDOWN}};
    bool typed = false;
    for (auto& k : keys)
      if (pressed(k.k)) {
        if (io.KeyShift && (k.k == ImGuiKey_PageUp || k.k == ImGuiKey_PageDown)) {
          t.off = std::clamp(t.off + (k.k == ImGuiKey_PageUp ? rows - 1 : 1 - rows), 0, nb);
          continue;
        }
        vterm_keyboard_key(t.vt, k.v, k.v == VTERM_KEY_BACKSPACE || k.v == VTERM_KEY_ENTER ? VTERM_MOD_NONE : mod), typed = true;
      }
    for (int i = 1; i <= 12; i++)
      if (pressed((ImGuiKey)(ImGuiKey_F1 + i - 1))) vterm_keyboard_key(t.vt, (VTermKey)VTERM_KEY_FUNCTION(i), mod), typed = true;
    if (io.KeyCtrl && !altgr) {
      for (int k = ImGuiKey_A; k <= ImGuiKey_Z; k++) {
        if (!pressed((ImGuiKey)k)) continue;
        if (k == ImGuiKey_C && (io.KeyShift || sel)) util::set_clipboard(selected(t)), t.sa = t.sb = -1;
        else if (k == ImGuiKey_V && (io.KeyShift || plat::win)) paste();
        else vterm_keyboard_unichar(t.vt, (uint32_t)('a' + k - ImGuiKey_A), VTERM_MOD_CTRL), typed = true;
      }
      if (pressed(ImGuiKey_LeftBracket)) vterm_keyboard_unichar(t.vt, '[', VTERM_MOD_CTRL), typed = true;
      if (pressed(ImGuiKey_Space)) vterm_keyboard_unichar(t.vt, ' ', VTERM_MOD_CTRL), typed = true;
    } else {
      for (ImWchar c : io.InputQueueCharacters)
        if (c >= 32 && c != 127) vterm_keyboard_unichar(t.vt, c, io.KeyAlt && !altgr ? VTERM_MOD_ALT : VTERM_MOD_NONE), typed = true;
    }
    if (typed) t.off = 0, t.sa = t.sb = -1;
  }

  ImDrawList* dl = ImGui::GetWindowDrawList();
  top = (int)t.back.size() - t.off;
  int s0 = std::min(t.sa, t.sb), s1 = std::max(t.sa, t.sb);
  std::string run;
  for (int r = 0; r < rows; r++) {
    float py = y + pad + r * ch, rx = 0;
    ImU32 rc = 0;
    bool rb = false;
    run.clear();
    auto flush = [&] {
      if (!run.empty()) dl->AddText(rb ? F.mono_bold : F.mono, fs, ImVec2(rx, py + (ch - fs) * 0.5f), rc, run.c_str(), run.c_str() + run.size());
      run.clear();
    };
    int skip = 0;
    for (int c = 0; c < cols; c++) {
      if (skip > 0) { skip--; continue; }
      VTermScreenCell k{};
      float px = x + pad + c * cw;
      if (!cell(t, top + r, c, k)) { flush(); continue; }
      ImU32 fg = col(t.scr, k.fg), bgc = col(t.scr, k.bg);
      if (k.attrs.reverse) std::swap(fg, bgc);
      int wd = std::max(1, (int)k.width), at = (top + r) * 4096 + c;
      if (at >= s0 && at < s1 && s0 >= 0) bgc = mix(accent, code_bg, 0.55f);
      if (bgc != (code_bg | 0xff000000)) dl->AddRectFilled(ImVec2(px, py), ImVec2(px + cw * wd, py + ch), bgc);
      if (k.attrs.underline) dl->AddLine(ImVec2(px, py + ch - S(1)), ImVec2(px + cw * wd, py + ch - S(1)), fg, S(1));
      skip = wd - 1;
      if (!k.chars[0] || k.chars[0] == ' ' || k.attrs.conceal) { flush(); continue; }
      bool own = wd > 1 || k.chars[0] > 0x24F;  // other fonts have other widths: place those one by one
      if (own || run.empty() || rc != fg || rb != (bool)k.attrs.bold) flush();
      if (run.empty()) rx = px, rc = fg, rb = k.attrs.bold;
      for (int i = 0; i < VTERM_MAX_CHARS_PER_CELL && k.chars[i]; i++) {
        char u[5];
        ImTextCharToUtf8(u, k.chars[i]);
        run += u;
      }
      if (own) flush();
    }
    flush();
  }
  if (t.cur_on && !t.off) {
    ImVec2 a(x + pad + t.cur.col * cw, y + pad + t.cur.row * ch), b(a.x + cw, a.y + ch);
    if (foc) dl->AddRectFilled(a, b, (theme::text & 0xffffff) | 0x90000000);
    else dl->AddRect(a, b, dim);
  }
  if (t.off) {
    float bh = std::max(S(20), h * rows / (nb + rows)), by = y + (h - bh) * (1 - (float)t.off / std::max(1, nb));
    dl->AddRectFilled(ImVec2(x + w - S(4), by), ImVec2(x + w - S(1), by + bh), faint, S(2));
  }
  ImGui::EndChild();
  ImGui::PopStyleVar();
  ImGui::PopStyleColor();
}
