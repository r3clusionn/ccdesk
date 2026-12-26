#pragma once
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace net {
using Bytes = std::vector<uint8_t>;
#ifdef _WIN32
using Sock = uintptr_t;
#else
using Sock = int;
#endif
inline constexpr Sock kNoSock = (Sock)-1;

class Channel {
 public:
  ~Channel();
  bool send(const Bytes& msg);
  bool recv(Bytes& msg);  // false: the connection is gone (or silent for 15 s)
  void close();
  std::string peer;
  std::atomic<uint64_t> tx{0}, rx{0};

 private:
  friend std::unique_ptr<Channel> handshake(Sock, const std::string&, bool, std::string*);
  Sock s_ = kNoSock;
  uint8_t kout_[32], kin_[32];
  uint64_t nout_ = 0, nin_ = 0;
  std::mutex mu_;
  std::atomic<bool> closed_{false};
};

std::string new_code();  // "ABCD-EFGH-JKLM-NPQR", 80 random bits
std::string clean_code(const std::string&);  // as typed (lower case, no dashes) -> the form above, "" when it isn't one

// socks: "host:port" of Tailscale's proxy
std::unique_ptr<Channel> dial(const std::string& host, int port, const std::string& code, const std::string& socks, std::string* err);
Sock listen_on(int port, std::string* err);
Sock accept_one(Sock l, std::string* from);  // waits up to 0.5 s; kNoSock when nobody came
std::unique_ptr<Channel> handshake(Sock s, const std::string& code, bool server, std::string* err);
void close_sock(Sock s);
bool wait_readable(Sock s, int ms);

struct Found { std::string host, name; };
Sock beacon_open(int port);
void beacon_answer(Sock s, const std::string& name);
std::vector<Found> beacon_ask(int port, int ms);
std::vector<std::string> own_addresses();  // IPv4, Tailscale's 100.x first
}  // namespace net
