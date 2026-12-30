// a file with what it needs, to open it on a linked computer
#pragma once
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace bundle {
struct File {
  std::string to;
  std::string from;
  std::string data;
  bool own = false;
  int64_t size = 0;
};
struct Set {
  std::string open;
  std::vector<File> files;
  int64_t total = 0;
};
inline constexpr int64_t kMax = 2ll << 30;

// never anything that could run; text: open it as ".txt"
bool can_open(const std::string& path, bool* text = nullptr);
bool safe_name(const std::string& rel);
Set collect(const std::string& path, const std::atomic<bool>& stop);
}
