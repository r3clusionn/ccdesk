#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <bcrypt.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
#include <algorithm>
#include <cstring>

#include "monocypher.h"
#include "net.h"
#include "util.h"

namespace net {
namespace {
constexpr uint32_t kMaxMsg = 256u << 20;
constexpr char kMagic[8] = {'C', 'C', 'D', 'E', 'S', 'K', '1', '\n'};
const char* kAsk = "ccdesk? 1";

#ifdef _WIN32
struct Wsa {
  Wsa() { WSADATA d; WSAStartup(MAKEWORD(2, 2), &d); }
};
void need() { static Wsa w; }
int last_err() { return WSAGetLastError(); }
bool in_progress(int e) { return e == WSAEWOULDBLOCK; }
void nonblock(Sock s, bool on) { u_long v = on; ioctlsocket(s, FIONBIO, &v); }
void timeouts(Sock s, int ms) {
  DWORD v = ms;
  setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (char*)&v, sizeof v);
  setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (char*)&v, sizeof v);
}
int pollfds(pollfd* p, int n, int ms) { return WSAPoll(p, n, ms); }
#else
void need() {}
int last_err() { return errno; }
bool in_progress(int e) { return e == EINPROGRESS; }
void nonblock(Sock s, bool on) { fcntl(s, F_SETFL, on ? fcntl(s, F_GETFL) | O_NONBLOCK : fcntl(s, F_GETFL) & ~O_NONBLOCK); }
void timeouts(Sock s, int ms) {
  timeval v{ms / 1000, (ms % 1000) * 1000};
  setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &v, sizeof v);
  setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &v, sizeof v);
}
int pollfds(pollfd* p, int n, int ms) { return poll(p, n, ms); }
#endif

#ifdef MSG_NOSIGNAL
constexpr int kFlags = MSG_NOSIGNAL;
#else
constexpr int kFlags = 0;
#endif

void random_bytes(void* p, size_t n) {
#ifdef _WIN32
  if (BCryptGenRandom(nullptr, (PUCHAR)p, (ULONG)n, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) abort();
#else
  if (getrandom(p, n, 0) != (ssize_t)n) abort();
#endif
}
bool send_all(Sock s, const void* p, size_t n) {
  auto* c = (const char*)p;
  while (n) {
    auto k = ::send(s, c, (int)std::min<size_t>(n, 1 << 20), kFlags);
    if (k <= 0) return false;
    c += k, n -= (size_t)k;
  }
  return true;
}
bool recv_all(Sock s, void* p, size_t n) {
  auto* c = (char*)p;
  while (n) {
    auto k = ::recv(s, c, (int)std::min<size_t>(n, 1 << 20), 0);
    if (k <= 0) return false;
    c += k, n -= (size_t)k;
  }
  return true;
}
void tune(Sock s) {
  int one = 1;
  setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (char*)&one, sizeof one);
#ifdef SO_NOSIGPIPE
  setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, (char*)&one, sizeof one);
#endif
}

Sock connect_to(const std::string& host, int port, int ms, std::string* err) {
  need();
  addrinfo hint{}, *res = nullptr;
  hint.ai_socktype = SOCK_STREAM;
  if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hint, &res) != 0 || !res) {
    *err = "can't find " + host;
    return kNoSock;
  }
  Sock out = kNoSock;
  *err = "no answer from " + host;
  for (addrinfo* a = res; a && out == kNoSock; a = a->ai_next) {
    Sock s = (Sock)::socket(a->ai_family, SOCK_STREAM, 0);
    if (s == kNoSock) continue;
    nonblock(s, true);
    int r = ::connect(s, a->ai_addr, (int)a->ai_addrlen);
    bool ok = r == 0;
    if (!ok && in_progress(last_err())) {
      pollfd p{s, POLLOUT, 0};
      int e = 0;
      socklen_t l = sizeof e;
      ok = pollfds(&p, 1, ms) == 1 && !(p.revents & (POLLERR | POLLHUP)) && getsockopt(s, SOL_SOCKET, SO_ERROR, (char*)&e, &l) == 0 && e == 0;
      if (p.revents & (POLLERR | POLLHUP)) *err = "CCDesk isn't open for connections on " + host;
    }
    nonblock(s, false);
    if (ok) out = s;
    else close_sock(s);
  }
  freeaddrinfo(res);
  if (out != kNoSock) tune(out);
  return out;
}

// SOCKS5 by name (Tailscale resolves its own names)
bool socks_connect(Sock s, const std::string& host, int port, std::string* err) {
  uint8_t hi[3] = {5, 1, 0}, r[4];
  if (!send_all(s, hi, 3) || !recv_all(s, r, 2) || r[1] != 0) return *err = "Tailscale's proxy refused", false;
  Bytes q = {5, 1, 0, 3, (uint8_t)host.size()};
  q.insert(q.end(), host.begin(), host.end());
  q.push_back((uint8_t)(port >> 8)), q.push_back((uint8_t)port);
  if (!send_all(s, q.data(), q.size()) || !recv_all(s, r, 4)) return *err = "no answer from " + host, false;
  if (r[1] != 0) return *err = r[1] == 5 ? "CCDesk isn't open for connections on " + host : "no answer from " + host, false;
  uint8_t skip[258], n = r[3] == 1 ? 4 : r[3] == 4 ? 16 : 0;
  if (r[3] == 3 && !recv_all(s, &n, 1)) return false;
  return recv_all(s, skip, (size_t)n + 2);
}

const char* kAlpha = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";  // 32 letters, no I, O, 0, 1
}  // namespace

void close_sock(Sock s) {
  if (s == kNoSock) return;
#ifdef _WIN32
  closesocket(s);
#else
  ::close(s);
#endif
}

bool wait_readable(Sock s, int ms) {
  pollfd p{s, POLLIN, 0};
  return pollfds(&p, 1, ms) == 1;
}

std::string new_code() {
  uint8_t b[16];
  random_bytes(b, sizeof b);
  std::string o;
  for (int i = 0; i < 16; i++) {
    if (i && i % 4 == 0) o += '-';
    o += kAlpha[b[i] & 31];
  }
  return o;
}

std::string clean_code(const std::string& s) {
  std::string o;
  int n = 0;
  for (char c : s) {
    c = (char)toupper((unsigned char)c);
    if (c == '-' || c == ' ' || c == '\n' || c == '\r' || c == '\t') continue;
    if (!strchr(kAlpha, c) || n == 16) return "";
    if (n && n % 4 == 0) o += '-';
    o += c, n++;
  }
  return n == 16 ? o : "";
}

Channel::~Channel() {
  close();
  close_sock(s_);
  crypto_wipe(kout_, 32), crypto_wipe(kin_, 32);
}

void Channel::close() {
  if (closed_.exchange(true)) return;
#ifdef _WIN32
  ::shutdown(s_, SD_BOTH);
#else
  ::shutdown(s_, SHUT_RDWR);
#endif
}

bool Channel::send(const Bytes& m) {
  std::lock_guard lk(mu_);
  if (closed_ || m.size() > kMaxMsg) return false;
  Bytes w(20 + m.size());
  uint32_t n = (uint32_t)m.size();
  memcpy(w.data(), &n, 4);
  uint8_t nonce[24] = {};
  memcpy(nonce, &nout_, 8), nout_++;
  crypto_aead_lock(w.data() + 20, w.data() + 4, kout_, nonce, w.data(), 4, m.data(), m.size());
  if (!send_all(s_, w.data(), w.size())) return close(), false;
  tx += w.size();
  return true;
}

bool Channel::recv(Bytes& m) {
  uint8_t h[20];
  uint32_t n;
  if (closed_ || !recv_all(s_, h, 20)) return close(), false;
  memcpy(&n, h, 4);
  if (n > kMaxMsg) return close(), false;
  m.resize(n);
  if (!recv_all(s_, m.data(), n)) return close(), false;
  uint8_t nonce[24] = {};
  memcpy(nonce, &nin_, 8), nin_++;
  if (crypto_aead_unlock(m.data(), h + 4, kin_, nonce, h, 4, m.data(), n) != 0) return close(), false;
  rx += 20 + n;
  return true;
}

std::unique_ptr<Channel> handshake(Sock s, const std::string& code, bool server, std::string* err) {
  timeouts(s, 6000);
  uint8_t K[32], sec[32], pub[32], other[32], mac[32], theirs[32], shared[32], keys[64], both[64], buf[8];
  std::string salted = "ccdesk remote link 1 " + code;
  crypto_blake2b(K, 32, (const uint8_t*)salted.data(), salted.size());
  random_bytes(sec, 32);
  crypto_x25519_public_key(pub, sec);
  auto tag = [&](uint8_t* out, const char* who) {  // proves: I know the code, for exactly these two keys
    Bytes b(who, who + 6);
    b.insert(b.end(), both, both + 64);
    crypto_blake2b_keyed(out, 32, K, 32, b.data(), b.size());
  };
  auto fail = [&](const char* why) -> std::unique_ptr<Channel> {
    if (err) *err = why;
    close_sock(s);
    return nullptr;
  };
  if (!send_all(s, kMagic, 8) || !send_all(s, pub, 32) || !recv_all(s, buf, 8) || memcmp(buf, kMagic, 8) || !recv_all(s, other, 32))
    return fail("that isn't a CCDesk");
  memcpy(both, server ? other : pub, 32), memcpy(both + 32, server ? pub : other, 32);
  // the client proves first that it knows the code
  if (server) {
    tag(mac, "client");
    if (!recv_all(s, theirs, 32) || crypto_verify32(mac, theirs)) return fail("wrong pairing code");
    tag(mac, "server");
    if (!send_all(s, mac, 32)) return fail("connection lost");
  } else {
    tag(mac, "client");
    if (!send_all(s, mac, 32)) return fail("connection lost");
    tag(mac, "server");
    if (!recv_all(s, theirs, 32) || crypto_verify32(mac, theirs)) return fail("wrong pairing code");
  }
  crypto_x25519(shared, sec, other);
  Bytes b(shared, shared + 32);
  b.insert(b.end(), both, both + 64);
  crypto_blake2b_keyed(keys, 64, K, 32, b.data(), b.size());
  auto c = std::make_unique<Channel>();
  c->s_ = s;
  memcpy(c->kout_, keys + (server ? 32 : 0), 32), memcpy(c->kin_, keys + (server ? 0 : 32), 32);
  crypto_wipe(keys, 64), crypto_wipe(shared, 32), crypto_wipe(sec, 32), crypto_wipe(K, 32), crypto_wipe(b.data(), b.size());
  timeouts(s, 15000);
  return c;
}

std::unique_ptr<Channel> dial(const std::string& host, int port, const std::string& code, const std::string& socks, std::string* err) {
  Sock s;
  if (socks.empty()) {
    s = connect_to(host, port, 4000, err);
    if (s == kNoSock) return nullptr;
  } else {
    auto i = socks.rfind(':');
    s = connect_to(socks.substr(0, i), atoi(socks.c_str() + i + 1), 1500, err);
    if (s == kNoSock) return *err = "Tailscale isn't running on this computer", nullptr;
    timeouts(s, 8000);
    if (!socks_connect(s, host, port, err)) return close_sock(s), nullptr;
  }
  auto c = handshake(s, code, false, err);
  if (c) c->peer = host;
  return c;
}

Sock listen_on(int port, std::string* err) {
  need();
  Sock s = (Sock)::socket(AF_INET, SOCK_STREAM, 0);
  if (s == kNoSock) return *err = "no network", kNoSock;
  int one = 1;
#ifdef _WIN32
  setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (char*)&one, sizeof one);
#else
  setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (char*)&one, sizeof one);
#endif
  sockaddr_in a{};
  a.sin_family = AF_INET, a.sin_port = htons((uint16_t)port), a.sin_addr.s_addr = htonl(INADDR_ANY);
  if (::bind(s, (sockaddr*)&a, sizeof a) != 0 || ::listen(s, 8) != 0) {
    *err = "port " + std::to_string(port) + " is taken (is another CCDesk open?)";
    close_sock(s);
    return kNoSock;
  }
  return s;
}

Sock accept_one(Sock l, std::string* from) {
  if (!wait_readable(l, 500)) return kNoSock;
  sockaddr_in a{};
  socklen_t n = sizeof a;
  Sock s = (Sock)::accept(l, (sockaddr*)&a, &n);
  if (s == kNoSock) return s;
  char b[64] = "";
  inet_ntop(AF_INET, &a.sin_addr, b, sizeof b);
  *from = b;
  tune(s);
  return s;
}

Sock beacon_open(int port) {
  need();
  Sock s = (Sock)::socket(AF_INET, SOCK_DGRAM, 0);
  if (s == kNoSock) return s;
  int one = 1;
  setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (char*)&one, sizeof one);
  sockaddr_in a{};
  a.sin_family = AF_INET, a.sin_port = htons((uint16_t)port), a.sin_addr.s_addr = htonl(INADDR_ANY);
  if (::bind(s, (sockaddr*)&a, sizeof a) != 0) return close_sock(s), kNoSock;
  nonblock(s, true);
  return s;
}

void beacon_answer(Sock s, const std::string& name) {
  if (s == kNoSock) return;
  char b[64];
  sockaddr_in a{};
  socklen_t n = sizeof a;
  for (int i = 0; i < 8; i++) {
    auto k = ::recvfrom(s, b, sizeof b, 0, (sockaddr*)&a, &n);
    if (k <= 0) return;
    if (std::string(b, (size_t)k) != kAsk) continue;
    std::string r = "ccdesk! " + name;
    ::sendto(s, r.data(), (int)r.size(), 0, (sockaddr*)&a, n);
  }
}

std::vector<Found> beacon_ask(int port, int ms) {
  need();
  std::vector<Found> out;
  Sock s = (Sock)::socket(AF_INET, SOCK_DGRAM, 0);
  if (s == kNoSock) return out;
  int one = 1;
  setsockopt(s, SOL_SOCKET, SO_BROADCAST, (char*)&one, sizeof one);
  sockaddr_in a{};
  a.sin_family = AF_INET, a.sin_port = htons((uint16_t)port), a.sin_addr.s_addr = htonl(INADDR_BROADCAST);
  ::sendto(s, kAsk, (int)strlen(kAsk), 0, (sockaddr*)&a, sizeof a);
  double end = util::now() + ms / 1000.0;
  while (util::now() < end && wait_readable(s, std::max(1, (int)((end - util::now()) * 1000)))) {
    char b[256], ip[64] = "";
    socklen_t n = sizeof a;
    auto k = ::recvfrom(s, b, sizeof b, 0, (sockaddr*)&a, &n);
    std::string r(b, k > 0 ? (size_t)k : 0);
    if (!r.starts_with("ccdesk! ")) continue;
    inet_ntop(AF_INET, &a.sin_addr, ip, sizeof ip);
    out.push_back({ip, r.substr(8)});
  }
  close_sock(s);
  return out;
}

std::vector<std::string> own_addresses() {
  std::vector<std::string> v;
  auto add = [&](const sockaddr* sa) {
    char b[64] = "";
    inet_ntop(AF_INET, &((const sockaddr_in*)sa)->sin_addr, b, sizeof b);
    std::string s = b;
    if (s.empty() || s.starts_with("127.") || s.starts_with("169.254.")) return;
    int o = s.starts_with("100.") ? atoi(s.c_str() + 4) : 0;
    if (o >= 64 && o < 128) v.insert(v.begin(), s);
    else v.push_back(s);
  };
#ifdef _WIN32
  need();
  ULONG n = 32768;
  std::vector<char> buf(n);
  auto* aa = (IP_ADAPTER_ADDRESSES*)buf.data();
  if (GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr, aa, &n) == ERROR_BUFFER_OVERFLOW) {
    buf.resize(n), aa = (IP_ADAPTER_ADDRESSES*)buf.data();
    if (GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr, aa, &n) != 0) return v;
  }
  for (auto* a = aa; a; a = a->Next)
    if (a->OperStatus == IfOperStatusUp)
      for (auto* u = a->FirstUnicastAddress; u; u = u->Next) add(u->Address.lpSockaddr);
#else
  ifaddrs* ifa = nullptr;
  if (getifaddrs(&ifa) == 0) {
    for (auto* i = ifa; i; i = i->ifa_next)
      if (i->ifa_addr && i->ifa_addr->sa_family == AF_INET && (i->ifa_flags & IFF_UP)) add(i->ifa_addr);
    freeifaddrs(ifa);
  }
#endif
  return v;
}
}  // namespace net
