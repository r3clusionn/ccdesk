#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>
#include <optional>
#include <ctime>
#include "json.hpp"
#include "plat.h"

using json = nlohmann::json;
using ojson = nlohmann::ordered_json;

namespace util {
std::string home();
std::string expand(const std::string& p);
std::string tilde(const std::string& p);
std::string basename(const std::string& p);
std::string dirname(const std::string& p);
bool at_top(const std::string& p);
bool exists(const std::string& p);
bool is_dir(const std::string& p);
bool mkdirs(const std::string& p);
std::optional<std::string> read_file(const std::string& p);
void write_later(const std::string& p, std::function<std::string()> make);
void write_flush();
bool write_file(const std::string& p, std::string_view data);
std::optional<json> read_json(const std::string& p);
std::optional<ojson> read_ojson(const std::string& p);
bool write_json(const std::string& p, const ojson& j);
std::vector<std::string> list_dir(const std::string& p);
double mtime(const std::string& p);
int64_t fsize(const std::string& p);
std::string find_exe(const std::string& name);

std::string trim(std::string_view s);
std::vector<std::string> split(std::string_view s, char sep);
bool starts_with(std::string_view s, std::string_view pre);
bool ends_with(std::string_view s, std::string_view suf);
std::string lower(std::string s);
bool icontains(std::string_view hay, std::string_view needle);
std::string replace_all(std::string s, std::string_view from, std::string_view to);
std::string first_line(std::string_view s, size_t max = 120);
std::string ellipsize(std::string_view s, size_t max);

std::string uuid4();
double now();
std::string fmt_tokens(double n);
std::string model_label(const std::string& id);
std::string fmt_money(double d);
std::string fmt_duration(double secs);
std::string fmt_until(double unix_ts);
std::string fmt_date(double unix_ts, const char* f = "%b %d");
std::string fmt_size(double bytes);
std::string fmt_clock(double unix_ts);
double parse_iso(const std::string& s);
std::string day_key(double unix_ts);
std::string month_key(double unix_ts);

std::string encode_project(const std::string& path);

void open_url(const std::string& url);
std::string strip_notes(const std::string& s);
std::string join(const std::vector<std::string>& v, const std::string& sep);
size_t utf8_start(const std::string& s, size_t i);
size_t utf8_len(const std::string& s, size_t n);
void native_paths(json& tool_input);
std::vector<std::string> path_tokens(const std::string& hay, const std::vector<std::string>& exts, size_t max = 50);
void spawn_detached(const std::vector<std::string>& argv, const std::vector<std::string>& env = {});
void set_clipboard(const std::string& s);
std::string get_clipboard();

}  // namespace util
