#pragma once
#include <cstdint>
#include <memory>
#include <set>
#include <string>
#include <vector>

struct GLFWwindow;

namespace plat {
#ifdef _WIN32
inline constexpr bool win = true;
#else
inline constexpr bool win = false;
#endif

void init();
std::string home();
std::string temp_dir();
std::string machine_name();
std::string exe_path();
std::string norm(std::string p);  // "C:\a\b" and "/c/a/b" -> "C:/a/b" (unchanged on Linux)
bool is_abs(const std::string& p); // "/x", or "C:/x" and "C:\x" on Windows
std::string file_url(const std::string& path);
std::string from_file_url(const std::string& url);

bool exists(const std::string& p);
bool is_dir(const std::string& p);
double mtime(const std::string& p);
int64_t fsize(const std::string& p);
bool make_dir(const std::string& p);
bool replace_file(const std::string& from, const std::string& to);  // atomic rename over an existing file
bool link(const std::string& target, const std::string& at);  // symlink; on Windows a junction or hard link
bool link_exists(const std::string& at);  // anything there, also a dangling link
bool can_exec(const std::string& p);

struct MappedFile {  // data is null when it can't be opened
  const void* data = nullptr;
  size_t size;
  MappedFile(const std::string& path, size_t size);
  ~MappedFile();
  MappedFile(const MappedFile&) = delete;
};

std::string find_exe(const std::string& name, const std::string& path);  // "" when not found
int run_blocking(const std::vector<std::string>& argv, const std::string& cwd);
void spawn_detached(const std::vector<std::string>& argv, const std::vector<std::string>& env);
void relaunch(const std::string& exe);
std::vector<std::string> terminal_cmd(const std::string& title, const std::string& script);
void open_terminal(const std::string& dir);
void open(const std::string& url_or_path);
std::string browser();
bool other_instance_running();
std::set<int> listening_ports();

void style_window(GLFWwindow* w);
void fatal(const char* what);
float default_scale();
bool grab_screen(int& w, int& h, std::vector<unsigned char>& rgba);
bool clipboard_image(const std::string& to_png);
void copy_image(const std::string& png);
void notify(const std::string& title, const std::string& body);
void resync_held(GLFWwindow* w);
void keep_awake(bool on);
bool autostart(int set = -1);  // -1 only reads
std::string emoji_font();

struct Mic {
  virtual ~Mic() = default;
  virtual int read(int16_t* buf, int frames) = 0;  // blocks ~100 ms; <0 on a hiccup
  static std::unique_ptr<Mic> open(const std::string& dev, int rate, std::string& err);
};
int record_main(const char* path);  // `ccdesk --record x.wav`: records until its stdin closes
}  // namespace plat
