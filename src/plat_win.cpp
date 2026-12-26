#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <winioctl.h>
#include <fcntl.h>
#include <dbghelp.h>
#include <dwmapi.h>
#include <iphlpapi.h>
#include <mmsystem.h>
#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>

#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <filesystem>
#include <map>
#include <thread>

#include "plat.h"
#include "plat_win.h"
#include "stb_image.h"
#include "stb_image_write.h"
#include "util.h"

std::wstring plat::wide(const std::string& s) {
  if (s.empty()) return L"";
  int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
  std::wstring w((size_t)n, 0);
  MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
  return w;
}
std::string plat::utf8(const wchar_t* w, int len) {
  int n = WideCharToMultiByte(CP_UTF8, 0, w, len, nullptr, 0, nullptr, nullptr);
  std::string s((size_t)std::max(0, n), 0);
  WideCharToMultiByte(CP_UTF8, 0, w, len, s.data(), n, nullptr, nullptr);
  if (len < 0 && !s.empty()) s.pop_back();
  return s;
}
static std::string slashes(std::string s) {
  std::replace(s.begin(), s.end(), '\\', '/');
  return s;
}
static std::string env_utf8(const wchar_t* k) {
  wchar_t b[32768];
  DWORD n = GetEnvironmentVariableW(k, b, 32768);
  return n && n < 32768 ? plat::utf8(b, (int)n) : "";
}

std::string plat::home() {
  std::string h = env_utf8(L"CCDESK_HOME");
  if (h.empty()) h = env_utf8(L"USERPROFILE");
  h = slashes(h.empty() ? "C:/" : h);
  while (h.size() > 3 && h.back() == '/') h.pop_back();
  return h;
}
std::string plat::temp_dir() {
  wchar_t b[MAX_PATH + 2];
  DWORD n = GetTempPathW(MAX_PATH + 1, b);
  std::string s = slashes(utf8(b, (int)n));
  while (s.size() > 3 && s.back() == '/') s.pop_back();
  return s;
}
std::string plat::machine_name() {
  wchar_t b[256];
  DWORD n = 256;
  return GetComputerNameW(b, &n) ? utf8(b, (int)n) : "PC";
}
std::string plat::exe_path() {
  wchar_t b[32768];
  DWORD n = GetModuleFileNameW(nullptr, b, 32768);
  return slashes(utf8(b, (int)n));
}
std::string plat::norm(std::string p) {
  bool win_like = p.size() > 2 && isalpha((unsigned char)p[0]) && p[1] == ':' && (p[2] == '\\' || p[2] == '/');
  if (win_like || p.starts_with("\\\\") || (p.starts_with(".") && p.find('\\') != std::string::npos)) p = slashes(p);
  else if (p.size() > 2 && p[0] == '/' && isalpha((unsigned char)p[1]) && p[2] == '/')  // Git Bash: /c/Users/...
    p = std::string(1, (char)toupper((unsigned char)p[1])) + ":" + p.substr(2);
  if (p.size() > 1 && p[1] == ':') p[0] = (char)toupper((unsigned char)p[0]);
  return p;
}
bool plat::is_abs(const std::string& p) {
  return (p.size() > 2 && isalpha((unsigned char)p[0]) && p[1] == ':' && (p[2] == '/' || p[2] == '\\')) || p.starts_with("\\\\") || p.starts_with("//");
}
std::string plat::file_url(const std::string& p) {
  std::string o = "file:///";
  for (char c : slashes(p)) {
    if (c == ' ') o += "%20";
    else if (c == '#') o += "%23";
    else if (c == '%') o += "%25";
    else o += c;
  }
  return o;
}
std::string plat::from_file_url(const std::string& u) {
  if (!u.starts_with("file://")) return u;
  std::string s = u.substr(u.starts_with("file:///") ? 8 : 7), o;
  for (size_t i = 0; i < s.size(); i++) {
    if (s[i] == '%' && i + 2 < s.size() && isxdigit((unsigned char)s[i + 1]) && isxdigit((unsigned char)s[i + 2]))
      o += (char)strtol(s.substr(i + 1, 2).c_str(), nullptr, 16), i += 2;
    else o += s[i];
  }
  return o;
}

static bool attrs(const std::string& p, WIN32_FILE_ATTRIBUTE_DATA& d) {
  if (p.empty()) return false;
  std::wstring w = plat::wide(p);
  if (w.size() == 2 && w[1] == L':') w += L'/';
  if (!GetFileAttributesExW(w.c_str(), GetFileExInfoStandard, &d)) return false;
  if (d.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {  // a link: look at what it points to
    HANDLE h = CreateFileW(w.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION i;
    bool ok = GetFileInformationByHandle(h, &i);
    CloseHandle(h);
    if (!ok) return false;
    d.dwFileAttributes = i.dwFileAttributes;
    d.ftLastWriteTime = i.ftLastWriteTime;
    d.nFileSizeHigh = i.nFileSizeHigh, d.nFileSizeLow = i.nFileSizeLow;
  }
  return true;
}
bool plat::exists(const std::string& p) {
  WIN32_FILE_ATTRIBUTE_DATA d;
  return attrs(p, d);
}
bool plat::is_dir(const std::string& p) {
  WIN32_FILE_ATTRIBUTE_DATA d;
  return attrs(p, d) && (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
}
double plat::mtime(const std::string& p) {
  WIN32_FILE_ATTRIBUTE_DATA d;
  if (!attrs(p, d)) return 0;
  uint64_t t = ((uint64_t)d.ftLastWriteTime.dwHighDateTime << 32) | d.ftLastWriteTime.dwLowDateTime;
  return (double)t / 1e7 - 11644473600.0;
}
int64_t plat::fsize(const std::string& p) {
  WIN32_FILE_ATTRIBUTE_DATA d;
  if (!attrs(p, d)) return -1;
  return ((int64_t)d.nFileSizeHigh << 32) | d.nFileSizeLow;
}
bool plat::make_dir(const std::string& p) { return CreateDirectoryW(wide(p).c_str(), nullptr); }
bool plat::replace_file(const std::string& from, const std::string& to) {
  std::wstring a = wide(from), b = wide(to);
  WIN32_FILE_ATTRIBUTE_DATA d;
  // a hard link has to be written in place, or it breaks
  HANDLE h = CreateFileW(b.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
  bool linked = false;
  if (h != INVALID_HANDLE_VALUE) {
    BY_HANDLE_FILE_INFORMATION i;
    linked = GetFileInformationByHandle(h, &i) && i.nNumberOfLinks > 1;
    CloseHandle(h);
  }
  (void)d;
  for (int i = 0; i < 40; i++) {  // a virus scanner or a reader can hold it for a moment
    if (linked ? CopyFileW(a.c_str(), b.c_str(), FALSE) : MoveFileExW(a.c_str(), b.c_str(), MOVEFILE_REPLACE_EXISTING)) {
      if (linked) DeleteFileW(a.c_str());
      return true;
    }
    DWORD e = GetLastError();
    if (e != ERROR_SHARING_VIOLATION && e != ERROR_ACCESS_DENIED && e != ERROR_LOCK_VIOLATION) break;
    Sleep(15);
  }
  DeleteFileW(a.c_str());
  return false;
}
bool plat::link_exists(const std::string& at) { return GetFileAttributesW(wide(at).c_str()) != INVALID_FILE_ATTRIBUTES; }
bool plat::link(const std::string& target, const std::string& at) {
  if (!is_dir(target)) return CreateHardLinkW(wide(at).c_str(), wide(target).c_str(), nullptr);
  // junctions need no admin rights
  std::wstring dir = wide(at), sub = wide(target);
  std::replace(sub.begin(), sub.end(), L'/', L'\\');
  std::wstring nt = L"\\??\\" + sub;
  if (!CreateDirectoryW(dir.c_str(), nullptr)) return false;
  HANDLE h = CreateFileW(dir.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
  if (h == INVALID_HANDLE_VALUE) return RemoveDirectoryW(dir.c_str()), false;
  struct Buf {
    DWORD tag;
    WORD len, reserved, sub_off, sub_len, print_off, print_len;
    wchar_t path[1];
  };
  size_t sb = nt.size() * 2, pb = sub.size() * 2, plen = 8 + sb + 2 + pb + 2;
  std::vector<char> mem(8 + plen, 0);
  auto* b = (Buf*)mem.data();
  b->tag = IO_REPARSE_TAG_MOUNT_POINT;
  b->len = (WORD)plen;
  b->sub_len = (WORD)sb, b->print_off = (WORD)(sb + 2), b->print_len = (WORD)pb;
  memcpy(b->path, nt.data(), sb);
  memcpy((char*)b->path + sb + 2, sub.data(), pb);
  DWORD got;
  bool ok = DeviceIoControl(h, FSCTL_SET_REPARSE_POINT, b, (DWORD)mem.size(), nullptr, 0, &got, nullptr);
  CloseHandle(h);
  if (!ok) RemoveDirectoryW(dir.c_str());
  return ok;
}
bool plat::can_exec(const std::string& p) { return exists(p) && !is_dir(p); }

plat::MappedFile::MappedFile(const std::string& path, size_t n) : size(n) {
  HANDLE f = CreateFileW(wide(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
  if (f == INVALID_HANDLE_VALUE) return;
  if (HANDLE m = CreateFileMappingW(f, nullptr, PAGE_READONLY, 0, 0, nullptr)) {
    data = MapViewOfFile(m, FILE_MAP_READ, 0, 0, n);
    CloseHandle(m);
  }
  CloseHandle(f);
}
plat::MappedFile::~MappedFile() {
  if (data) UnmapViewOfFile(data);
}

std::string plat::git_sh() {
  static std::string found;
  static double tried = 0;
  if (!found.empty() || GetTickCount64() / 1000.0 - tried < 5) return found;
  tried = GetTickCount64() / 1000.0;
  std::vector<std::string> c;
  if (std::string g = env_utf8(L"CLAUDE_CODE_GIT_BASH_PATH"); !g.empty()) c.push_back(slashes(g));
  for (auto k : {L"ProgramFiles", L"LOCALAPPDATA", L"ProgramFiles(x86)"}) {
    std::string b = slashes(env_utf8(k));
    if (!b.empty()) c.push_back(b + "/Git/bin/bash.exe"), c.push_back(b + "/Programs/Git/bin/bash.exe");
  }
  for (auto& d : util::split(env_utf8(L"PATH"), ';')) {
    std::string s = slashes(d);
    if (util::ends_with(util::lower(s), "/git/cmd")) c.push_back(s.substr(0, s.size() - 4) + "/bin/bash.exe");
  }
  for (auto& p : c)
    if (exists(p)) return found = p;
  return "";
}

std::string plat::find_exe(const std::string& name, const std::string& path) {
  if (name == "sh" || name == "bash" || name == "/bin/sh") return git_sh();
  auto with_ext = [](const std::string& b) -> std::string {
    std::string l = util::lower(b);
    for (auto e : {".exe", ".cmd", ".bat"})
      if (util::ends_with(l, e)) return can_exec(b) ? b : "";
    for (auto e : {".exe", ".cmd", ".bat"})
      if (can_exec(b + e)) return b + e;
    return "";
  };
  if (name.find('/') != std::string::npos || name.find('\\') != std::string::npos) return with_ext(slashes(name));
  auto dirs = util::split(path, ';');
  dirs.insert(dirs.begin(), home() + "/.local/bin");
  for (auto& d : dirs) {
    if (d.empty()) continue;
    std::string s = slashes(util::replace_all(d, "\"", ""));
    if (util::lower(s).find("/windowsapps") != std::string::npos && name.starts_with("python")) continue;  // the Store's fake python
    if (auto f = with_ext(s + "/" + name); !f.empty()) return f;
  }
  if (name == "python3") return find_exe("python", path);
  return "";
}

// quoting as CommandLineToArgvW reads it back
static void quote_arg(std::wstring& out, const std::wstring& a) {
  if (!a.empty() && a.find_first_of(L" \t\n\v\"") == std::wstring::npos) {
    out += a;
    return;
  }
  out += L'"';
  for (size_t i = 0;; i++) {
    size_t bs = 0;
    while (i < a.size() && a[i] == L'\\') i++, bs++;
    if (i == a.size()) {
      out.append(bs * 2, L'\\');
      break;
    }
    if (a[i] == L'"') out.append(bs * 2 + 1, L'\\');
    else out.append(bs, L'\\');
    out += a[i];
  }
  out += L'"';
}

bool plat::command_line(const std::vector<std::string>& argv, std::wstring& exe, std::wstring& line) {
  std::string p = find_exe(argv[0], env_utf8(L"PATH"));
  if (p.empty()) return false;
  std::string back = p;
  std::replace(back.begin(), back.end(), '/', '\\');
  std::string l = util::lower(p);
  std::vector<std::string> a = argv;
  a[0] = back;
  line.clear();
  if (util::ends_with(l, ".cmd") || util::ends_with(l, ".bat")) {  // npm-style wrappers go through cmd.exe
    exe = wide(env_utf8(L"ComSpec"));
    line = L"cmd.exe /d /s /c \"";
    for (size_t i = 0; i < a.size(); i++) {
      if (i) line += L' ';
      std::wstring q;
      quote_arg(q, wide(a[i]));
      for (wchar_t c : q) {
        if (wcschr(L"^&|<>()%!", c) && q[0] != L'"') line += L'^';
        line += c;
      }
    }
    line += L'"';
    return true;
  }
  exe = wide(back);
  for (size_t i = 0; i < a.size(); i++) {
    if (i) line += L' ';
    quote_arg(line, wide(a[i]));
  }
  return true;
}

std::wstring plat::env_block(const std::vector<std::string>& extra) {
  struct Less {  // Windows wants the block sorted without case
    bool operator()(const std::wstring& a, const std::wstring& b) const { return _wcsicmp(a.c_str(), b.c_str()) < 0; }
  };
  std::map<std::wstring, std::wstring, Less> m;
  if (wchar_t* b = GetEnvironmentStringsW()) {
    for (wchar_t* p = b; *p; p += wcslen(p) + 1)
      if (wchar_t* eq = wcschr(p + 1, L'=')) m[std::wstring(p, eq)] = eq + 1;
    FreeEnvironmentStringsW(b);
  }
  for (auto& e : extra) {
    auto eq = e.find('=');
    if (eq == std::string::npos) continue;
    std::wstring k = wide(e.substr(0, eq)), v = wide(e.substr(eq + 1));
    if (v.empty()) m.erase(k);
    else m[k] = v;
  }
  std::wstring o;
  for (auto& [k, v] : m) o += k + L"=" + v + L'\0';
  o += L'\0';
  return o;
}

void plat::sh_through_env(std::vector<std::string>& argv, std::vector<std::string>& env) {
  if (argv.size() < 3 || argv[1] != "-c" || (argv[0] != "/bin/sh" && argv[0] != "sh" && argv[0] != "bash")) return;
  std::string s = "unset CCDESK_SH; set --";
  for (size_t i = 4; i < argv.size(); i++) {
    std::string n = "CCDESK_A" + std::to_string(i - 3);
    env.push_back(n + "=" + argv[i]);
    if (argv[i].empty()) s += " ''";
    else s += " \"$" + n + "\"";
  }
  env.push_back("CCDESK_SH=" + s + "\n" + argv[2]);
  argv = {argv[0], "-c", "eval \"$CCDESK_SH\"", argv.size() > 3 ? argv[3] : "sh"};
}

static bool launch(const std::vector<std::string>& argv0, const std::vector<std::string>& env0, const std::string& cwd, DWORD flags,
                   PROCESS_INFORMATION& pi) {
  auto argv = argv0, env = env0;
  plat::sh_through_env(argv, env);
  std::wstring exe, line, wd = plat::wide(cwd), block = plat::env_block(env);
  if (!plat::command_line(argv, exe, line)) return false;
  STARTUPINFOW si{};
  si.cb = sizeof si;
  return CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, FALSE, flags | CREATE_UNICODE_ENVIRONMENT, block.data(),
                        cwd.empty() ? nullptr : wd.c_str(), &si, &pi);
}

int plat::run_blocking(const std::vector<std::string>& argv, const std::string& cwd) {
  PROCESS_INFORMATION pi{};
  if (!launch(argv, {}, cwd, CREATE_NO_WINDOW, pi)) return -1;
  WaitForSingleObject(pi.hProcess, INFINITE);
  DWORD code = 1;
  GetExitCodeProcess(pi.hProcess, &code);
  CloseHandle(pi.hProcess), CloseHandle(pi.hThread);
  return (int)code;
}

void plat::spawn_detached(const std::vector<std::string>& argv, const std::vector<std::string>& env) {
  std::vector<std::string> a = argv;
  DWORD flags = CREATE_NO_WINDOW;
  if (a[0] == "@console") a.erase(a.begin()), flags = CREATE_NEW_CONSOLE;
  PROCESS_INFORMATION pi{};
  if (launch(a, env, home(), flags | CREATE_BREAKAWAY_FROM_JOB, pi) || launch(a, env, home(), flags, pi))
    CloseHandle(pi.hProcess), CloseHandle(pi.hThread);
}

static HANDLE g_instance;
void plat::relaunch(const std::string& exe) {
  if (g_instance) CloseHandle(g_instance), g_instance = nullptr;
  spawn_detached({exe}, {});
}

std::vector<std::string> plat::terminal_cmd(const std::string&, const std::string& script) {
  if (git_sh().empty()) return {};
  return {"@console", "bash", "-c", script};
}
void plat::open_terminal(const std::string& dir) {
  if (std::string wt = util::find_exe("wt"); !wt.empty()) spawn_detached({wt, "-d", dir}, {});
  else spawn_detached({"@console", "powershell", "-NoExit", "-Command", "Set-Location -LiteralPath '" + util::replace_all(dir, "'", "''") + "'"}, {});
}
void plat::open(const std::string& t) {
  std::string s = t;
  if (s.starts_with("file://")) s = from_file_url(s);
  std::wstring w = wide(s);
  if (is_abs(s)) std::replace(w.begin(), w.end(), L'/', L'\\');
  ShellExecuteW(nullptr, L"open", w.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

std::string plat::browser() {
  static std::string found;
  if (!found.empty()) return found;
  for (auto k : {L"ProgramFiles", L"ProgramFiles(x86)", L"LOCALAPPDATA"}) {
    std::string b = slashes(env_utf8(k));
    for (auto e : {"/Google/Chrome/Application/chrome.exe", "/Chromium/Application/chrome.exe",
                   "/BraveSoftware/Brave-Browser/Application/brave.exe", "/Microsoft/Edge/Application/msedge.exe"})
      if (!b.empty() && exists(b + e)) return found = b + e;
  }
  return "";
}

bool plat::other_instance_running() {
  if (g_instance) return false;
  std::string h = util::replace_all(util::lower(home()), "/", "_");
  g_instance = CreateMutexW(nullptr, FALSE, wide("Local\\ccdesk-" + util::replace_all(h, ":", "")).c_str());
  if (GetLastError() != ERROR_ALREADY_EXISTS) return false;
  if (g_instance) CloseHandle(g_instance);
  g_instance = nullptr;
  return true;
}

std::set<int> plat::listening_ports() {
  std::set<int> v;
  for (ULONG af : {(ULONG)AF_INET, (ULONG)AF_INET6}) {
    DWORD n = 0;
    GetExtendedTcpTable(nullptr, &n, FALSE, af, TCP_TABLE_OWNER_PID_LISTENER, 0);
    std::vector<char> b(n + 4096);
    n = (DWORD)b.size();
    if (GetExtendedTcpTable(b.data(), &n, FALSE, af, TCP_TABLE_OWNER_PID_LISTENER, 0) != NO_ERROR) continue;
    if (af == AF_INET) {
      auto* t = (MIB_TCPTABLE_OWNER_PID*)b.data();
      for (DWORD i = 0; i < t->dwNumEntries; i++) v.insert(ntohs((u_short)t->table[i].dwLocalPort));
    } else {
      auto* t = (MIB_TCP6TABLE_OWNER_PID*)b.data();
      for (DWORD i = 0; i < t->dwNumEntries; i++) v.insert(ntohs((u_short)t->table[i].dwLocalPort));
    }
  }
  return v;
}

bool plat::grab_screen(int& w, int& h, std::vector<unsigned char>& px) {
  int x = GetSystemMetrics(SM_XVIRTUALSCREEN), y = GetSystemMetrics(SM_YVIRTUALSCREEN);
  w = GetSystemMetrics(SM_CXVIRTUALSCREEN), h = GetSystemMetrics(SM_CYVIRTUALSCREEN);
  if (w <= 0 || h <= 0) return false;
  HDC scr = GetDC(nullptr), mem = CreateCompatibleDC(scr);
  BITMAPINFO bi{};
  bi.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
  void* bits = nullptr;
  HBITMAP bm = CreateDIBSection(scr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
  bool ok = false;
  if (bm && bits) {
    HGDIOBJ old = SelectObject(mem, bm);
    ok = BitBlt(mem, 0, 0, w, h, scr, x, y, SRCCOPY | CAPTUREBLT);
    GdiFlush();
    if (ok) {
      px.resize((size_t)w * h * 4);
      auto* s = (const unsigned char*)bits;
      for (size_t i = 0; i < px.size(); i += 4) px[i] = s[i + 2], px[i + 1] = s[i + 1], px[i + 2] = s[i], px[i + 3] = 255;
    }
    SelectObject(mem, old);
  }
  if (bm) DeleteObject(bm);
  DeleteDC(mem);
  ReleaseDC(nullptr, scr);
  return ok;
}

static bool open_clip() {
  for (int i = 0; i < 10; i++) {
    if (OpenClipboard(nullptr)) return true;
    Sleep(5);
  }
  return false;
}

bool plat::clipboard_image(const std::string& path) {
  static UINT png = RegisterClipboardFormatW(L"PNG");
  if (!IsClipboardFormatAvailable(png) && !IsClipboardFormatAvailable(CF_DIB)) return false;
  if (!open_clip()) return false;
  bool ok = false;
  if (HANDLE h = GetClipboardData(png)) {  // browsers and Snipping Tool put the PNG itself there
    if (void* p = GlobalLock(h)) {
      ok = util::write_file(path, std::string_view((const char*)p, GlobalSize(h)));
      GlobalUnlock(h);
    }
  }
  if (!ok)
    if (HANDLE h = GetClipboardData(CF_DIB))
      if (auto* bi = (BITMAPINFO*)GlobalLock(h)) {
        int w = bi->bmiHeader.biWidth, hh = std::abs(bi->bmiHeader.biHeight);
        std::vector<unsigned char> px((size_t)w * hh * 4);
        int colors = bi->bmiHeader.biClrUsed ? (int)bi->bmiHeader.biClrUsed : bi->bmiHeader.biBitCount <= 8 ? 1 << bi->bmiHeader.biBitCount : 0;
        const char* bits = (const char*)bi + bi->bmiHeader.biSize + colors * 4 + (bi->bmiHeader.biCompression == BI_BITFIELDS && bi->bmiHeader.biSize == 40 ? 12 : 0);
        HDC scr = GetDC(nullptr), mem = CreateCompatibleDC(scr);
        BITMAPINFO out{};
        out.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -hh, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
        void* dst = nullptr;
        if (HBITMAP bm = CreateDIBSection(scr, &out, DIB_RGB_COLORS, &dst, nullptr, 0)) {
          HGDIOBJ old = SelectObject(mem, bm);
          SetDIBitsToDevice(mem, 0, 0, (DWORD)w, (DWORD)hh, 0, 0, 0, (UINT)hh, bits, bi, DIB_RGB_COLORS);
          GdiFlush();
          auto* s = (const unsigned char*)dst;
          for (size_t i = 0; i < px.size(); i += 4) px[i] = s[i + 2], px[i + 1] = s[i + 1], px[i + 2] = s[i], px[i + 3] = 255;
          ok = stbi_write_png(path.c_str(), w, hh, 4, px.data(), w * 4) != 0;
          SelectObject(mem, old);
          DeleteObject(bm);
        }
        DeleteDC(mem);
        ReleaseDC(nullptr, scr);
        GlobalUnlock(h);
      }
  CloseClipboard();
  return ok;
}

void plat::copy_image(const std::string& file) {
  int w, h, n;
  unsigned char* px = stbi_load(file.c_str(), &w, &h, &n, 4);
  auto raw = util::read_file(file);
  if (!px || !raw || !open_clip()) {
    if (px) stbi_image_free(px);
    return;
  }
  EmptyClipboard();
  size_t row = (size_t)w * 4;
  if (HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, sizeof(BITMAPINFOHEADER) + row * h)) {
    auto* b = (BITMAPINFOHEADER*)GlobalLock(g);
    *b = {sizeof(BITMAPINFOHEADER), w, h, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
    auto* d = (unsigned char*)(b + 1);
    for (int y = 0; y < h; y++)
      for (int x = 0; x < w; x++) {
        auto* s = px + ((size_t)(h - 1 - y) * w + x) * 4;
        auto* o = d + (size_t)y * row + x * 4;
        o[0] = s[2], o[1] = s[1], o[2] = s[0], o[3] = s[3];
      }
    GlobalUnlock(g);
    SetClipboardData(CF_DIB, g);
  }
  if (util::ends_with(util::lower(file), ".png"))
    if (HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, raw->size())) {
      memcpy(GlobalLock(g), raw->data(), raw->size());
      GlobalUnlock(g);
      SetClipboardData(RegisterClipboardFormatW(L"PNG"), g);
    }
  CloseClipboard();
  stbi_image_free(px);
}

extern GLFWwindow* g_window;
static NOTIFYICONDATAW g_tray{};
void plat::notify(const std::string& title, const std::string& body) {
  if (!g_window) return;
  if (!g_tray.cbSize) {
    g_tray.cbSize = sizeof g_tray;
    g_tray.hWnd = glfwGetWin32Window(g_window);
    g_tray.uID = 1;
    g_tray.uFlags = NIF_ICON | NIF_TIP;
    g_tray.hIcon = LoadIconW(GetModuleHandleW(nullptr), L"GLFW_ICON");
    wcscpy(g_tray.szTip, L"CCDesk");
    Shell_NotifyIconW(NIM_ADD, &g_tray);
    atexit([] { Shell_NotifyIconW(NIM_DELETE, &g_tray); });
  }
  g_tray.uFlags = NIF_INFO | NIF_ICON | NIF_TIP;
  g_tray.dwInfoFlags = NIIF_USER;
  wcsncpy(g_tray.szInfoTitle, wide(title).substr(0, 60).c_str(), 63);
  wcsncpy(g_tray.szInfo, wide(body).substr(0, 250).c_str(), 255);
  Shell_NotifyIconW(NIM_MODIFY, &g_tray);
}

void plat::resync_held(GLFWwindow* w) {
  // Win+Shift+S swallows the key releases
  static double last = 0;
  double now = GetTickCount64() / 1000.0;
  if (now - last < 0.2) return;
  static const struct { int gk, vk; } keys[] = {{GLFW_KEY_LEFT_SHIFT, VK_LSHIFT}, {GLFW_KEY_RIGHT_SHIFT, VK_RSHIFT}, {GLFW_KEY_LEFT_CONTROL, VK_LCONTROL},
      {GLFW_KEY_RIGHT_CONTROL, VK_RCONTROL}, {GLFW_KEY_LEFT_ALT, VK_LMENU}, {GLFW_KEY_RIGHT_ALT, VK_RMENU}, {GLFW_KEY_LEFT_SUPER, VK_LWIN}, {GLFW_KEY_RIGHT_SUPER, VK_RWIN}};
  HWND h = glfwGetWin32Window(w);
  for (auto& k : keys)
    if (glfwGetKey(w, k.gk) == GLFW_PRESS && !(GetAsyncKeyState(k.vk) & 0x8000)) {
      last = now;
      UINT sc = MapVirtualKeyW((UINT)k.vk, MAPVK_VK_TO_VSC_EX);
      LPARAM lp = 1 | ((LPARAM)(sc & 0xff) << 16) | ((sc & 0xff00) ? (1 << 24) : 0) | (1 << 30) | (LPARAM)(1u << 31);
      PostMessageW(h, WM_KEYUP, (WPARAM)k.vk, lp);
    }
}

void plat::style_window(GLFWwindow* w) {
  BOOL on = TRUE;
  DwmSetWindowAttribute(glfwGetWin32Window(w), 20 , &on, sizeof on);
}
void plat::fatal(const char* what) {
  fprintf(stderr, "%s\n", what);
  MessageBoxW(nullptr, wide(what).c_str(), L"CCDesk", MB_ICONERROR);
}
float plat::default_scale() {
  float x = 1, y = 1;
  if (GLFWmonitor* m = glfwGetPrimaryMonitor()) glfwGetMonitorContentScale(m, &x, &y);
  int h = 0;
  if (GLFWmonitor* m = glfwGetPrimaryMonitor()) h = glfwGetVideoMode(m)->height;
  return std::max(x, h >= 1300 ? 1.25f : 1.0f);
}
void plat::keep_awake(bool on) {
  static bool was = false;
  if (on == was) return;
  was = on;
  SetThreadExecutionState(ES_CONTINUOUS | (on ? ES_SYSTEM_REQUIRED | ES_AWAYMODE_REQUIRED : 0));
}

bool plat::autostart(int set) {
  HKEY k;
  if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, nullptr, 0, KEY_READ | KEY_WRITE, nullptr, &k, nullptr)) return false;
  if (set == 1) {
    std::wstring v = L"\"" + wide(util::replace_all(exe_path(), "/", "\\")) + L"\"";
    RegSetValueExW(k, L"CCDesk", 0, REG_SZ, (const BYTE*)v.c_str(), (DWORD)(v.size() + 1) * 2);
  } else if (set == 0) RegDeleteValueW(k, L"CCDesk");
  bool on = RegQueryValueExW(k, L"CCDesk", nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
  RegCloseKey(k);
  return on;
}

std::string plat::emoji_font() {
  std::string f = slashes(env_utf8(L"SystemRoot")) + "/Fonts/seguiemj.ttf";
  return exists(f) ? f : "";
}

namespace {
struct WaveMic : plat::Mic {
  HWAVEIN h = nullptr;
  HANDLE ev = nullptr;
  WAVEHDR hdr[4]{};
  std::vector<int16_t> mem[4];
  int next = 0, off = 0;
  ~WaveMic() override {
    if (h) {
      waveInReset(h);
      for (auto& x : hdr) waveInUnprepareHeader(h, &x, sizeof x);
      waveInClose(h);
    }
    if (ev) CloseHandle(ev);
  }
  int read(int16_t* buf, int frames) override {
    auto& x = hdr[next];
    for (int i = 0; !(x.dwFlags & WHDR_DONE); i++) {
      if (i > 20) return -1;
      WaitForSingleObject(ev, 50);
    }
    int have = (int)(x.dwBytesRecorded / 2) - off, n = std::min(have, frames);
    if (n > 0) memcpy(buf, (int16_t*)x.lpData + off, (size_t)n * 2);
    off += std::max(0, n);
    if (off >= (int)(x.dwBytesRecorded / 2)) {
      off = 0;
      x.dwFlags &= ~WHDR_DONE;
      x.dwBytesRecorded = 0;
      waveInAddBuffer(h, &x, sizeof x);
      next = (next + 1) % 4;
    }
    return n;
  }
};
}  // namespace
std::unique_ptr<plat::Mic> plat::Mic::open(const std::string&, int rate, std::string& err) {
  auto m = std::make_unique<WaveMic>();
  m->ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  WAVEFORMATEX f{WAVE_FORMAT_PCM, 1, (DWORD)rate, (DWORD)rate * 2, 2, 16, 0};
  if (MMRESULT r = waveInOpen(&m->h, WAVE_MAPPER, &f, (DWORD_PTR)m->ev, 0, CALLBACK_EVENT); r != MMSYSERR_NOERROR) {
    wchar_t t[256] = L"";
    waveInGetErrorTextW(r, t, 256);
    err = "Couldn't open the microphone: " + utf8(t, -1);
    m->h = nullptr;
    return nullptr;
  }
  for (int i = 0; i < 4; i++) {
    m->mem[i].resize((size_t)rate / 10);
    m->hdr[i].lpData = (LPSTR)m->mem[i].data();
    m->hdr[i].dwBufferLength = (DWORD)m->mem[i].size() * 2;
    waveInPrepareHeader(m->h, &m->hdr[i], sizeof(WAVEHDR));
    waveInAddBuffer(m->h, &m->hdr[i], sizeof(WAVEHDR));
  }
  waveInStart(m->h);
  return m;
}

static LONG WINAPI on_crash(EXCEPTION_POINTERS* e) {
  std::string p = plat::home() + "/.cache/ccdesk/crash";
  if (FILE* f = fopen((p + ".log").c_str(), "a")) {
    HMODULE me = GetModuleHandleW(nullptr);
    fprintf(f, "\n=== crash: 0x%08lx at ccdesk+0x%llx, %lld\n", e->ExceptionRecord->ExceptionCode,
            (unsigned long long)((char*)e->ExceptionRecord->ExceptionAddress - (char*)me), (long long)time(nullptr));
    void* fr[62];
    int n = CaptureStackBackTrace(0, 62, fr, nullptr);
    for (int i = 0; i < n; i++) fprintf(f, "  ccdesk+0x%llx\n", (unsigned long long)((char*)fr[i] - (char*)me));
    fclose(f);
  }
  HANDLE d = CreateFileW(plat::wide(p + ".dmp").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
  if (d != INVALID_HANDLE_VALUE) {
    MINIDUMP_EXCEPTION_INFORMATION mi{GetCurrentThreadId(), e, FALSE};
    MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), d, MiniDumpNormal, &mi, nullptr, nullptr);
    CloseHandle(d);
  }
  return EXCEPTION_CONTINUE_SEARCH;
}
void drafts_install_crash_handler() {
  std::filesystem::create_directories(plat::wide(plat::home() + "/.cache/ccdesk"));
  SetUnhandledExceptionFilter(on_crash);
}

void plat::init() {
  WSADATA d;
  WSAStartup(MAKEWORD(2, 2), &d);
  timeBeginPeriod(1);
  _set_fmode(_O_BINARY);
  std::string lb = util::replace_all(home() + "/.local/bin", "/", "\\"), path = env_utf8(L"PATH");
  if (util::lower(path).find(util::lower(lb)) == std::string::npos) SetEnvironmentVariableW(L"PATH", wide(lb + ";" + path).c_str()), _putenv_s("PATH", (lb + ";" + path).c_str());
  if (!git_sh().empty() && env_utf8(L"CLAUDE_CODE_GIT_BASH_PATH").empty())
    SetEnvironmentVariableW(L"CLAUDE_CODE_GIT_BASH_PATH", wide(util::replace_all(git_sh(), "/", "\\")).c_str());
}

#include "plat_common.inc"
