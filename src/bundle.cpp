// finds the files a web page uses: every quoted text and url() that names a file here
#include "bundle.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>

#include "plat.h"
#include "util.h"

namespace fs = std::filesystem;

namespace {
fs::path pth(const std::string& s) { return fs::path((const char8_t*)s.c_str()); }
std::string str(const fs::path& p) {
  auto u = p.generic_u8string();
  return std::string((const char*)u.data(), u.size());
}
std::string ext_of(const std::string& p) {
  std::string b = util::basename(p);
  auto dot = b.rfind('.');
  return dot == std::string::npos ? "" : util::lower(b.substr(dot));
}
bool is_file(const std::string& p) {
  std::error_code ec;
  return fs::is_regular_file(pth(p), ec);
}

const std::set<std::string> kView = {".html", ".htm", ".pdf", ".svg", ".png", ".jpg", ".jpeg", ".gif", ".webp", ".bmp", ".avif", ".ico", ".tif", ".tiff",
                                     ".mp4", ".webm", ".mov", ".mkv", ".avi", ".m4v", ".mpg", ".mpeg", ".mp3", ".wav", ".ogg", ".oga", ".opus", ".flac", ".m4a", ".aac",
                                     ".md", ".txt", ".csv", ".json", ".log", ".docx", ".xlsx", ".pptx", ".odt", ".ods", ".odp", ".epub"};
const std::set<std::string> kPart = {".css", ".js", ".mjs", ".wasm", ".woff", ".woff2", ".ttf", ".otf", ".map", ".glb", ".gltf", ".bin", ".stl", ".obj", ".mtl", ".hdr", ".exr",
                                     ".ktx2", ".vtt", ".srt", ".xml", ".tsv", ".geojson", ".webmanifest", ".glsl", ".vert", ".frag", ".m3u8", ".ts", ".m4s", ".mpd"};
bool page_part(const std::string& e) { return kView.count(e) || kPart.count(e); }
bool is_page(const std::string& e) { return e == ".html" || e == ".htm"; }

std::string decode(const std::string& s) {
  std::string o;
  for (size_t i = 0; i < s.size(); i++) {
    if (s[i] == '%' && i + 2 < s.size() && isxdigit((unsigned char)s[i + 1]) && isxdigit((unsigned char)s[i + 2])) o += (char)strtol(s.substr(i + 1, 2).c_str(), nullptr, 16), i += 2;
    else o += s[i];
  }
  return util::replace_all(o, "&amp;", "&");
}
std::string encode(const std::string& s) {
  std::string o;
  char b[4];
  for (unsigned char c : s)
    if (isalnum(c) || strchr("-_.~/", c)) o += (char)c;
    else snprintf(b, sizeof b, "%%%02X", c), o += b;
  return o;
}

std::set<std::string> names(const std::string& t) {
  std::set<std::string> out;
  auto add = [&](std::string s) {
    s = util::trim(s);
    if (s.empty() || s.size() > 1000 || s[0] == '#' || s.starts_with("//") || s.starts_with("data:")) return;
    if (s.find("://") != std::string::npos && !s.starts_with("file://")) return;
    out.insert(s);
  };
  for (size_t i = 0; i < t.size(); i++) {
    char c = t[i];
    if (c == '"' || c == '\'' || c == '`') {
      size_t e = i + 1, end = std::min(t.size(), i + 1000);
      while (e < end && t[e] != c && t[e] != '\n') e++;
      if (e >= end || t[e] != c || e == i + 1) continue;
      std::string s = t.substr(i + 1, e - i - 1);
      add(s);
      if (s.find_first_of(", ") != std::string::npos)
        for (auto& part : util::split(s, ',')) {
          part = util::trim(part);
          add(part.substr(0, part.find(' ')));
        }
    } else if ((c == '(' && i >= 3 && t.compare(i - 3, 3, "url") == 0) || (c == '=' && i + 1 < t.size() && !strchr("\"' =>", t[i + 1]))) {
      size_t e = i + 1, end = std::min(t.size(), i + 1000);
      while (e < end && !strchr(" \t\n\r>)\"'", t[e])) e++;
      if (e > i + 1) add(t.substr(i + 1, e - i - 1));
    }
  }
  return out;
}
}

bool bundle::can_open(const std::string& path, bool* text) {
  if (text) *text = false;
  if (kView.count(ext_of(path))) return true;
  if (!text || util::fsize(path) > 20 << 20) return false;
  std::ifstream f(pth(path), std::ios::binary);
  char b[8192];
  f.read(b, sizeof b);
  if (f.bad() || (f.gcount() <= 0 && util::fsize(path) != 0) || memchr(b, 0, (size_t)f.gcount())) return false;
  return *text = true;
}

bool bundle::safe_name(const std::string& rel) {
  if (rel.empty() || rel.size() > 600 || rel[0] == '/') return false;
  for (unsigned char c : rel)
    if (c < 32 || strchr("<>:\"\\|?*", c)) return false;
  for (auto& p : util::split(rel, '/'))
    if (p.empty() || p == "." || p == ".." || p.back() == '.' || p.back() == ' ') return false;
  return true;
}

bundle::Set bundle::collect(const std::string& path, const std::atomic<bool>& stop) {
  Set out;
  bool text = false;
  if (!is_file(path) || !can_open(path, &text)) return out;
  const std::string main = str(pth(path).lexically_normal());
  if (!is_page(ext_of(main))) {
    std::string n = util::basename(main) + (text ? ".txt" : "");
    for (char& c : n)
      if ((unsigned char)c < 32 || strchr("<>:\"/\\|?*", c)) c = '_';
    out.files.push_back({n, main, "", false, util::fsize(main)});
    out.open = n, out.total = out.files[0].size;
    return out;
  }

  struct Doc { std::string text; std::map<std::string, std::string> refs; };
  std::vector<std::string> order = {main};
  std::set<std::string> have = {main};
  std::map<std::string, Doc> docs;
  int64_t total = util::fsize(main);
  auto take = [&](const std::string& f) {
    if (have.count(f)) return true;
    int64_t n = util::fsize(f);
    if (order.size() >= 3000 || n < 0 || total + n > kMax) return false;
    total += n, have.insert(f), order.push_back(f);
    return true;
  };
  const std::string home = util::dirname(main);
  for (size_t k = 0; k < order.size() && !stop; k++) {
    std::string f = order[k], e = ext_of(f);
    if (!is_page(e) && e != ".css" && e != ".js" && e != ".mjs" && e != ".svg" && e != ".gltf") continue;
    if (util::fsize(f) > 20 << 20 || (k && is_page(e) && total > 300 << 20)) continue;
    Doc d;
    d.text = util::read_file(f).value_or("");
    for (auto& raw : names(d.text)) {
      if (stop) break;
      std::string n = raw;
      if (size_t v = n.find("${"); v != std::string::npos) n.resize(n.rfind('/', v) == std::string::npos ? 0 : n.rfind('/', v) + 1);
      n = n.substr(0, n.find_first_of("?#"));
      if (n.empty() || n == "/" || n == "." || n == "./" || n == "..") continue;
      bool folder = n.back() == '/' || ext_of(n).empty();
      if (!folder && !page_part(ext_of(n))) continue;
      if (folder && n.find('/') == std::string::npos) continue;
      n = n.starts_with("file://") ? plat::from_file_url(n) : n;
      n = plat::norm(decode(n));
      bool abs = plat::is_abs(n);
      if (abs && folder) continue;
      for (const std::string& base : {util::dirname(f), home}) {
        std::string p = str(pth(abs ? n : base + "/" + n).lexically_normal());
        if (folder) {
          if (!p.empty() && p.back() == '/') p.pop_back();
          if (p == home || home.starts_with(p + "/") || !util::is_dir(p)) continue;
          for (auto& c : util::list_dir(p))
            if (page_part(ext_of(c)) && is_file(p + "/" + c)) take(p + "/" + c);
        } else if (is_file(p) && take(p)) {
          if (abs) d.refs[raw] = p;
        } else continue;
        break;
      }
    }
    if (!d.refs.empty()) docs[f] = std::move(d);
  }
  if (stop) return out;

  int up = 0;
  auto ups = [&](const std::string& f) {
    std::string r = str(pth(f).lexically_relative(pth(home)));
    if (r.empty() || plat::is_abs(r)) return 99;
    int n = 0;
    while (r.starts_with("../")) r.erase(0, 3), n++;
    return n;
  };
  for (auto& f : order)
    if (int n = ups(f); n <= 4) up = std::max(up, n);
  std::string top = home;
  for (int i = 0; i < up; i++) top = util::dirname(top);
  std::map<std::string, std::string> to;
  int far_n = 0;
  for (auto& f : order) {
    std::string r = ups(f) <= 4 ? str(pth(f).lexically_relative(pth(top))) : "";
    if (!safe_name(r)) {
      r = "other/" + std::to_string(++far_n) + ext_of(f);
      if (f == main) r = "page.html";
    }
    to[f] = r;
  }
  for (auto& f : order) {
    File o{to[f], f, "", false, util::fsize(f)};
    if (auto d = docs.find(f); d != docs.end()) {
      o.own = true, o.data = std::move(d->second.text);
      std::vector<std::pair<std::string, std::string>> refs(d->second.refs.begin(), d->second.refs.end());
      std::sort(refs.begin(), refs.end(), [](auto& a, auto& b) { return a.first.size() > b.first.size(); });
      std::string dir = util::dirname("/" + to[is_page(ext_of(f)) || ext_of(f) == ".css" ? f : main]);
      for (auto& [raw, p] : refs) {
        std::string rel = encode(str(pth("/" + to[p]).lexically_relative(pth(dir))));
        for (char q : {'"', '\'', '`'}) o.data = util::replace_all(o.data, q + raw, q + rel);
        o.data = util::replace_all(o.data, "url(" + raw, "url(" + rel);
        o.data = util::replace_all(o.data, "=" + raw, "=" + rel);
      }
      o.size = (int64_t)o.data.size();
    }
    out.total += o.size;
    out.files.push_back(std::move(o));
  }
  out.open = to[main];
  return out;
}
