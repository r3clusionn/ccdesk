#pragma once
#include <sys/types.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

class Proc {
 public:
  Proc();
  ~Proc();
  Proc(const Proc&) = delete;
  Proc& operator=(const Proc&) = delete;

  // "K=V" adds, "K=" removes
  bool start(const std::vector<std::string>& argv, const std::vector<std::string>& env, const std::string& cwd,
             std::string* err = nullptr);
  void write_line(const std::string& line);  // thread-safe, appends '\n'
  bool next_line(std::string& out);  // non-blocking pop
  void close_stdin();
  void terminate(bool wait = false);  // kills it after a grace period
  bool running() const;
  bool exited() const;
  int exit_code() const;
  std::string stderr_tail();
  pid_t pid() const;

  std::string tag;
  static void wait_gone(const std::string& tag);  // at most about a second
  static void finish_all();

  // called from the reader thread
  static inline std::function<void()> on_output;

  struct State;

 private:
  std::shared_ptr<State> s_;
};
