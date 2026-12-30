#include "remote.h"

#include <condition_variable>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <thread>
#include <unordered_map>

#include "app.h"
#include "bundle.h"
#include "settings_ui.h"
#include "gl.h"
#include "images.h"
#include "imgui_impl_opengl3.h"
#include "imgui_internal.h"
#include "imgui_stdlib.h"
#include "net.h"
#include "remote_ts.h"
#include "stb_image.h"
#include "stb_image_write.h"
#include "zstd.h"
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

using namespace theme;
using net::Bytes;
void wake_ui();  // main.cpp: these four say how soon it has to be drawn
void wake_output();
void wake_moves();
void wake_picture();
extern GLFWwindow* g_window;
namespace fs = std::filesystem;

namespace {
constexpr int kProto = 1;  // both sides must agree
constexpr uint64_t kAtlas = 1ull << 32;

enum Msg : uint8_t {
  M_HELLO = 1, M_PING, M_PONG,
  M_FRAME, M_TEX, M_TEXDEL, M_NOTE, M_CLIP, M_CLIPIMG, M_OPEN, M_FILE, M_SHOT, M_TOAST,
  M_INPUT, M_VIEW, M_ACK, M_DROP, M_SHOTREQ, M_ATTACH,
  M_FILES, M_PART, M_GOT, M_TOKENS,
  M_OPENED = 200  // never sent: the reader thread tells the main one
};

struct W {
  Bytes b;
  template <class T> void put(const T& v) { auto* p = (const uint8_t*)&v; b.insert(b.end(), p, p + sizeof v); }
  void raw(const void* p, size_t n) { b.insert(b.end(), (const uint8_t*)p, (const uint8_t*)p + n); }
  void str(const std::string& s) { put((uint32_t)s.size()), raw(s.data(), s.size()); }
};
struct R {
  const uint8_t *p, *e;
  bool ok = true;
  explicit R(const Bytes& b, size_t skip = 0) : p(b.data() + skip), e(b.data() + b.size()) {}
  const uint8_t* take(size_t n) {
    if (!ok || (size_t)(e - p) < n) return ok = false, nullptr;
    p += n;
    return p - n;
  }
  template <class T> T get() {
    T v{};
    if (auto* q = take(sizeof v)) memcpy(&v, q, sizeof v);
    return v;
  }
  std::string str() {
    uint32_t n = get<uint32_t>();
    auto* q = take(n);
    return q ? std::string((const char*)q, n) : "";
  }
};

uint64_t hash64(const void* data, size_t n) {
  auto* p = (const uint8_t*)data;
  uint64_t h = 0x9E3779B97F4A7C15ull ^ n;
  auto mix = [&](uint64_t k) {
    k *= 0x87c37b91114253d5ull, k = (k << 31) | (k >> 33), k *= 0x4cf5ad432745937full;
    h ^= k, h = ((h << 27) | (h >> 37)) * 5 + 0x52dce729;
  };
  for (; n >= 8; p += 8, n -= 8) {
    uint64_t k;
    memcpy(&k, p, 8), mix(k);
  }
  uint64_t k = 0;
  memcpy(&k, p, n), mix(k);
  h ^= h >> 33, h *= 0xff51afd7ed558ccdull, h ^= h >> 33;
  return h;
}

bool only_moves(const Bytes& m) {  // an M_INPUT without a key or a click
  for (size_t i = 1; i < m.size(); i += 9)  // both are 9 bytes long
    if (m[i] != ImGuiInputEventType_MousePos && m[i] != ImGuiInputEventType_MouseWheel) return false;
  return true;
}

struct Link {
  std::unique_ptr<net::Channel> ch;
  std::deque<Bytes> in, out;  // [type][payload]
  std::mutex mi, mo;
  std::condition_variable cv;
  std::atomic<bool> dead{false};
  std::atomic<float> lat{0};
  std::atomic<bool> held{false};  // a picture waits for the other side's answer
  std::thread rd, wr, fs_;
  const bool client;

  Link(std::unique_ptr<net::Channel> c, bool client_) : ch(std::move(c)), client(client_) {
    rd = std::thread([this] { reader(); });
    wr = std::thread([this] { writer(); });
  }
  ~Link() {
    dead = true;
    ch->close();
    cv.notify_all();
    { std::lock_guard lk(mf); }
    cvf.notify_all();
    rd.join(), wr.join();
    if (fs_.joinable()) fs_.join();
  }
  void send_files(const std::string& path, json head) {
    std::lock_guard lk(mf);
    for (auto& [p, h] : jobs)
      if (p == path) return;
    jobs.push_back({path, std::move(head)});
    if (!fs_.joinable()) fs_ = std::thread([this] { files(); });
    cvf.notify_all();
  }
  void post(uint8_t type, Bytes&& payload) {
    Bytes m;
    m.reserve(payload.size() + 1);
    m.push_back(type), m.insert(m.end(), payload.begin(), payload.end());
    {
      std::lock_guard lk(mo);
      out.push_back(std::move(m));
    }
    cv.notify_one();
  }
  bool poll(Bytes& m) {
    std::lock_guard lk(mi);
    if (in.empty()) return false;
    m = std::move(in.front()), in.pop_front();
    return true;
  }
  bool waiting() {
    std::lock_guard lk(mi);
    return !in.empty();
  }

 private:
  std::mutex mf;
  std::condition_variable cvf;
  std::deque<std::pair<std::string, json>> jobs;
  int64_t flying = 0;

  void files() {
    auto say = [&](const std::string& t) {
      W w;
      w.str(t);
      post(M_TOAST, std::move(w.b));
    };
    for (uint32_t id = 1;; id++) {
      std::pair<std::string, json> job;
      {
        std::unique_lock lk(mf);
        cvf.wait(lk, [this] { return !jobs.empty() || dead; });
        if (dead) return;
        job = jobs.front();
      }
      std::string name = util::basename(job.first);
      bundle::Set b = bundle::collect(job.first, dead);
      if (dead) return;
      if (b.files.empty()) say("Couldn't read " + name + " on the PC.");
      else {
        if (b.total > 30 << 20) say("Copying " + name + " from the PC (" + util::fmt_size((double)b.total) + ")…");
        json list = json::array();
        for (auto& f : b.files) list.push_back({f.to, f.size});
        job.second["id"] = id, job.second["open"] = b.open, job.second["files"] = std::move(list);
        W w;
        w.str(job.second.dump(-1, ' ', false, json::error_handler_t::replace));
        post(M_FILES, std::move(w.b));
        for (auto& f : b.files) {
          std::ifstream in;
          if (!f.own) in.open(fs::path((const char8_t*)f.from.c_str()), std::ios::binary);
          for (int64_t at = 0; at < f.size;) {
            size_t n = (size_t)std::min<int64_t>(f.size - at, 64 << 10);
            Bytes o(4 + n);
            memcpy(o.data(), &id, 4);
            if (f.own) memcpy(o.data() + 4, f.data.data() + at, n);
            else if (in) in.read((char*)o.data() + 4, (std::streamsize)n);
            {  // little at a time, so the picture and the keys never wait behind a film
              std::unique_lock lk(mf);
              cvf.wait(lk, [&] { return flying < 512 << 10 || dead; });
              if (dead) return;
              flying += (int64_t)n;
            }
            post(M_PART, std::move(o)), at += (int64_t)n;
          }
        }
      }
      std::lock_guard lk(mf);
      jobs.pop_front();
    }
  }

  struct Incoming {
    json head;
    uint32_t id = 0;
    std::string dir;
    std::vector<std::pair<std::string, int64_t>> files;
    size_t k = 0;
    int64_t left = 0;
    std::ofstream out;
    bool bad = false;
  } inc;
  void next_file() {
    for (;; inc.k++) {
      if (inc.out.is_open()) inc.out.close(), inc.bad |= inc.out.fail();
      if (inc.k >= inc.files.size()) break;
      std::string p = inc.dir + "/" + inc.files[inc.k].first;
      util::mkdirs(util::dirname(p));
      inc.out.clear();
      inc.out.open(fs::path((const char8_t*)p.c_str()), std::ios::binary | std::ios::trunc);
      inc.bad |= !inc.out;
      if ((inc.left = inc.files[inc.k].second) > 0) return;
    }
    W w;
    w.put((uint8_t)M_OPENED), w.put((uint8_t)inc.bad), w.str(inc.dir + "/" + inc.head["open"].get<std::string>());
    w.put((uint8_t)(inc.head.value("page", false))), w.str(inc.head.value("anchor", std::string()));
    inc.id = 0;
    {
      std::lock_guard lk(mi);
      in.push_back(std::move(w.b));
    }
    wake_ui();
  }
  void take_files(const Bytes& m) {
    if (m[0] == M_PART) {
      R r(m, 1);
      uint32_t id = r.get<uint32_t>(), n = (uint32_t)(r.e - r.p);
      W w;
      w.put(n);
      post(M_GOT, std::move(w.b));
      if (!id || id != inc.id || n > inc.left) return;
      inc.out.write((const char*)r.p, n), inc.left -= n;
      if (!inc.left) inc.k++, next_file();
      return;
    }
    R r(m, 1);
    json j = json::parse(r.str(), nullptr, false);
    inc = Incoming();
    if (!j.is_object() || !j["files"].is_array() || !j["open"].is_string() || !j["id"].is_number_unsigned()) return;
    bool found = false;
    int64_t total = 0;
    for (auto& f : j["files"]) {
      if (!f.is_array() || f.size() != 2 || !f[0].is_string() || !f[1].is_number_integer()) return;
      std::string n = f[0];
      int64_t size = f[1];
      if (!bundle::safe_name(n) || size < 0 || size > bundle::kMax || (total += size) > bundle::kMax + (100 << 20)) return;
      found |= n == j["open"].get<std::string>();
      inc.files.push_back({n, size});
    }
    if (!found || !bundle::can_open(j["open"])) return;  // never something that could run
    std::string box = util::home() + "/.cache/ccdesk/from-other-pc";
    for (auto& d : util::list_dir(box))
      if (d.starts_with("open-") && util::now() - util::mtime(box + "/" + d) > 2 * 86400) {
        std::error_code ec;
        fs::remove_all(fs::path((const char8_t*)(box + "/" + d).c_str()), ec);
      }
    inc.dir = box + "/open-" + std::to_string((long long)(util::now() * 1000));
    inc.id = j["id"], inc.head = std::move(j);
    next_file();
  }

  void writer() {
    ZSTD_CCtx* z = ZSTD_createCCtx();  // frames share one zstd stream
    ZSTD_CCtx_setParameter(z, ZSTD_c_compressionLevel, 1);
    ZSTD_CCtx_setParameter(z, ZSTD_c_windowLog, 23);
    ZSTD_CCtx_setParameter(z, ZSTD_c_enableLongDistanceMatching, 1);
    ZSTD_CCtx_setParameter(z, ZSTD_c_ldmHashLog, 18);
    ZSTD_CCtx* one = ZSTD_createCCtx();
    double last_ping = 0;
    while (!dead) {
      Bytes m;
      {
        std::unique_lock lk(mo);
        cv.wait_for(lk, std::chrono::seconds(2), [this] { return !out.empty() || dead; });
        if (!out.empty()) m = std::move(out.front()), out.pop_front();
      }
      if (dead) break;
      if (double t = util::now(); t - last_ping > 3.9) {
        last_ping = t;
        W w;
        w.put((uint8_t)M_PING), w.put((uint8_t)0), w.put((uint32_t)8), w.put(t);
        if (!ch->send(w.b)) break;
      }
      if (m.empty()) continue;
      Bytes o(6);
      uint32_t n = (uint32_t)m.size() - 1;
      o[0] = m[0], o[1] = 0;
      memcpy(&o[2], &n, 4);
      if (m[0] == M_FRAME) {
        o[1] = 2;
        ZSTD_inBuffer ib{m.data() + 1, n, 0};
        size_t left;
        do {
          size_t at = o.size();
          o.resize(at + ZSTD_CStreamOutSize());
          ZSTD_outBuffer ob{o.data() + at, o.size() - at, 0};
          left = ZSTD_compressStream2(z, &ob, &ib, ZSTD_e_flush);
          o.resize(at + ob.pos);
        } while (!ZSTD_isError(left) && left);
      } else if (n > 200 && m[0] != M_SHOT) {
        size_t cap = ZSTD_compressBound(n);
        o.resize(6 + cap);
        size_t k = ZSTD_compressCCtx(one, o.data() + 6, cap, m.data() + 1, n, 1);
        if (ZSTD_isError(k) || k >= n) o.resize(6), o.insert(o.end(), m.begin() + 1, m.end());
        else o[1] = 1, o.resize(6 + k);
      } else o.insert(o.end(), m.begin() + 1, m.end());
      if (!ch->send(o)) break;
    }
    ZSTD_freeCCtx(z), ZSTD_freeCCtx(one);
    dead = true;
    ch->close();
    wake_ui();
  }
  void reader() {
    ZSTD_DCtx* z = ZSTD_createDCtx();
    ZSTD_DCtx* one = ZSTD_createDCtx();
    ZSTD_DCtx_setParameter(z, ZSTD_d_windowLogMax, 24);
    Bytes b;
    while (!dead && ch->recv(b)) {
      if (b.size() < 6) break;
      uint32_t n;
      memcpy(&n, &b[2], 4);
      if (n > 256u << 20) break;
      Bytes m(1 + (size_t)n);
      m[0] = b[0];
      if (b[1] == 0) {
        if (b.size() - 6 != n) break;
        memcpy(m.data() + 1, b.data() + 6, n);
      } else if (b[1] == 1) {
        if (ZSTD_decompressDCtx(one, m.data() + 1, n, b.data() + 6, b.size() - 6) != n) break;
      } else {
        ZSTD_inBuffer ib{b.data() + 6, b.size() - 6, 0};
        ZSTD_outBuffer ob{m.data() + 1, n, 0};
        bool bad = false;
        while (ib.pos < ib.size && !bad) {
          size_t i0 = ib.pos, o0 = ob.pos, r = ZSTD_decompressStream(z, &ob, &ib);
          bad = ZSTD_isError(r) || (ib.pos == i0 && ob.pos == o0);
        }
        if (bad || ob.pos != n) break;
      }
      if (m[0] == M_PING) {
        post(M_PONG, Bytes(m.begin() + 1, m.end()));
        continue;
      }
      if (m[0] == M_PONG) {
        if (n == 8) {
          double t;
          memcpy(&t, &m[1], 8);
          lat = (float)(util::now() - t);
        }
        continue;
      }
      uint8_t type = m[0];
      if (type >= M_OPENED) continue;
      if (type == M_GOT) {
        uint32_t k = 0;
        if (n == 4) memcpy(&k, &m[1], 4);
        std::lock_guard lk(mf);
        flying = std::max<int64_t>(0, flying - k);
        cvf.notify_all();
        continue;
      }
      if (type == M_FILES || type == M_PART) {
        if (client) take_files(m);
        continue;
      }
      bool moves = type == M_INPUT && only_moves(m);
      {
        std::lock_guard lk(mi);
        in.push_back(std::move(m));
      }
      // An answer to a picture doesn't wake the PC: it drew the next one, got the next answer, and so on, 600 times a second.
      if (type == M_ACK) {
        if (held) wake_output();
      } else if (type == M_FRAME || type == M_TEX || type == M_TEXDEL) wake_picture();
      else if (moves) wake_moves();
      else wake_ui();
    }
    ZSTD_freeDCtx(z), ZSTD_freeDCtx(one);
    dead = true;
    ch->close();
    cv.notify_all();
    wake_ui();
  }
};

App* A = nullptr;
json& cfg() { return A->store.cfg; }

std::string hello() {
  json j = {{"proto", kProto}, {"imgui", IMGUI_VERSION_NUM}, {"name", plat::machine_name()}, {"win", plat::win}, {"files", 1}, {"streak", cfg().value("streak", json::array())}};
  return j.dump();
}

void say_tokens(Link& l, double& told, std::string& last) {
  double at = A->store.tokens.counted_at();
  if (at <= told) return;
  told = at;
  std::string now = A->store.tokens.own();
  if (now == last) return;
  last = now;
  W w;
  w.str(plat::machine_name()), w.str(now);
  l.post(M_TOKENS, std::move(w.b));
}
void hear_tokens(R& r) {
  std::string name = r.str(), counts = r.str();
  if (r.ok) A->store.tokens.add_other(name, counts);
}

void say_hello(Link& l, json& told) {
  json now = cfg().value("streak", json::array());
  if (told == now) return;
  told = now;
  W w;
  w.str(hello());
  l.post(M_HELLO, std::move(w.b));
}

struct Server {
  std::thread acc;
  std::atomic<bool> stop{false};
  std::mutex m;
  std::unique_ptr<net::Channel> incoming;
  std::string err;
  std::string code;

  std::unique_ptr<Link> link;
  std::string who;
  bool viewing = false, control = false;
  bool focus = true;
  int w = 0, h = 0;
  float scale = 2, mine = 0, applied = 0;
  std::vector<uint64_t> prev;
  uint32_t sent = 0, acked = 0;
  uint64_t last_head = 0;
  std::set<uint64_t> known;
  std::map<uint64_t, ImRect> dirty;
  std::set<unsigned> changed;
  std::vector<Bytes> events;
  std::string clip, clip_img;
  double shot_at = 0;
  int left = 0;
  bool titled = false;
  json streak;
  double local_at = 0;
  ImVec2 anchor = ImVec2(-1, -1);
  double tokens_at = 0;
  std::string tokens;
  bool takes_files = false;
  double anchor_at = 0;
  std::unique_ptr<ImDrawList> cover;
} Sv;
std::unordered_map<unsigned, std::pair<int, int>> gl_size;

void serve_accept() {
  std::string name = plat::machine_name();
  net::Sock beacon = net::kNoSock, l = net::kNoSock;
  auto busy = std::make_shared<std::atomic<int>>(0);
  while (!Sv.stop) {
    if (l == net::kNoSock) {
      std::string e;
      l = net::listen_on(remote::kPort, &e);
      {
        std::lock_guard lk(Sv.m);
        if (Sv.err != e) Sv.err = e, wake_ui();
      }
      if (l == net::kNoSock) {
        for (int i = 0; i < 20 && !Sv.stop; i++) std::this_thread::sleep_for(std::chrono::milliseconds(150));
        continue;
      }
      beacon = net::beacon_open(remote::kPort);
    }
    std::string from;
    net::Sock c = net::accept_one(l, &from);
    net::beacon_answer(beacon, name);
    if (c == net::kNoSock) continue;
    if (*busy >= 8) {
      net::close_sock(c);
      continue;
    }
    ++*busy;
    std::thread([c, from, busy, code = Sv.code] {
      std::string e;
      auto ch = net::handshake(c, code, true, &e);
      if (ch) {
        ch->peer = from;
        std::lock_guard lk(Sv.m);
        Sv.incoming = std::move(ch);
        wake_ui();
      } else {
        std::this_thread::sleep_for(std::chrono::seconds(1));  // wrong code: no quick guessing
      }
      --*busy;
    }).detach();
  }
  net::close_sock(l), net::close_sock(beacon);
}

void serve_set(bool on) {
  if (on == Sv.acc.joinable()) return;
  if (on) {
    std::string c = net::clean_code(cfg().value("link_code", std::string()));
    if (c.empty()) cfg()["link_code"] = c = net::new_code(), A->save_config();
    Sv.code = c, Sv.stop = false;
    Sv.acc = std::thread(serve_accept);
  } else {
    Sv.stop = true;
    Sv.acc.join();
    Sv.link.reset();
    std::lock_guard lk(Sv.m);
    Sv.incoming.reset(), Sv.err.clear();
  }
  plat::keep_awake(on);
}

void release_input() {
  ImGuiIO& io = ImGui::GetIO();
  for (int i = 0; i < 5; i++) io.AddMouseButtonEvent(i, false);
  ImGui::GetIO().ClearInputKeys();
}

void set_control(bool on) {
  if (Sv.control == on) return;
  Sv.control = on, Sv.left = 0, Sv.anchor = ImVec2(-1, -1), Sv.events.clear(), Sv.last_head = 0;
  if (on) Sv.mine = scale, scale = Sv.applied = Sv.scale;
  else scale = Sv.mine;
  release_input();
}

void drop_link() {
  set_control(false);
  Sv.link.reset();
  Sv.viewing = false, Sv.events.clear();
}

void play(const Bytes& m) {
  ImGuiIO& io = ImGui::GetIO();
  R r(m, 1);
  while (r.ok && r.p < r.e) {
    switch (r.get<uint8_t>()) {
      case ImGuiInputEventType_MousePos: {
        float x = r.get<float>(), y = r.get<float>();
        if (r.ok) io.AddMousePosEvent(x, y);
        break;
      }
      case ImGuiInputEventType_MouseWheel: {
        float x = r.get<float>(), y = r.get<float>();
        if (r.ok) io.AddMouseWheelEvent(x, y);
        break;
      }
      case ImGuiInputEventType_MouseButton: {
        int b = r.get<uint8_t>(), d = r.get<uint8_t>();
        if (r.ok && b < 5) io.AddMouseButtonEvent(b, d != 0);
        break;
      }
      case ImGuiInputEventType_Key: {
        uint32_t k = r.get<uint32_t>();
        int d = r.get<uint8_t>();
        float v = r.get<float>();
        if (r.ok && (ImGui::IsNamedKey((ImGuiKey)k) || (k & ImGuiMod_Mask_))) io.AddKeyAnalogEvent((ImGuiKey)k, d != 0, v);
        break;
      }
      case ImGuiInputEventType_Text: io.AddInputCharacter(r.get<uint32_t>()); break;
      case ImGuiInputEventType_Focus: Sv.focus = r.get<uint8_t>() != 0; break;
      default: return;
    }
  }
}

bool read_gl(unsigned id, int w, int h, Bytes& px) {
  static GLuint fbo = 0;
  if (!fbo) glGenFramebuffers(1, &fbo);
  GLint was;
  glGetIntegerv(GL_FRAMEBUFFER_BINDING, &was);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, id, 0);
  bool ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
  px.resize((size_t)w * h * 4);
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  if (ok) glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
  glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)was);
  return ok;
}

enum TexFmt : uint8_t { TF_RGBA, TF_ALPHA, TF_JPEG };  // ALPHA: white with this transparency (glyphs)

void send_tex(uint64_t id, int W_, int H_, int x, int y, int w, int h, const uint8_t* px, size_t pitch, int bpp) {
  bool white = true, opaque = bpp == 4;
  for (int j = 0; j < h && (white || opaque); j++)
    for (int i = 0; i < w; i++) {
      const uint8_t* p = px + j * pitch + (size_t)i * bpp;
      if (bpp == 4) white &= p[0] == 255 && p[1] == 255 && p[2] == 255, opaque &= p[3] == 255;
    }
  W o;
  TexFmt f = white ? TF_ALPHA : opaque && w * h > 128 * 128 ? TF_JPEG : TF_RGBA;
  o.put(id);
  for (int v : {W_, H_, x, y, w, h}) o.put((uint16_t)v);
  o.put((uint8_t)f);
  size_t at = o.b.size();
  if (f == TF_JPEG) {
    Bytes tight;
    const uint8_t* src = px;
    if (pitch != (size_t)w * 4) {
      tight.resize((size_t)w * h * 4);
      for (int j = 0; j < h; j++) memcpy(&tight[(size_t)j * w * 4], px + j * pitch, (size_t)w * 4);
      src = tight.data();
    }
    stbi_write_jpg_to_func([](void* u, void* d, int n) { ((W*)u)->raw(d, (size_t)n); }, &o, w, h, 4, src, 88);
  } else {
    o.b.resize(at + (size_t)w * h * (f == TF_ALPHA ? 1 : 4));
    uint8_t* d = o.b.data() + at;
    for (int j = 0; j < h; j++) {
      const uint8_t* p = px + j * pitch;
      if (f == TF_RGBA) memcpy(d, p, (size_t)w * 4), d += (size_t)w * 4;
      else
        for (int i = 0; i < w; i++) *d++ = bpp == 1 ? p[i] : p[i * 4 + 3];
    }
  }
  Sv.link->post(M_TEX, std::move(o.b));
}

template <class T, class F> void column(W& o, int n, F f) {
  size_t at = o.b.size();
  o.b.resize(at + (size_t)n * sizeof(T));
  auto* d = o.b.data() + at;
  for (int i = 0; i < n; i++) {
    T v = f(i);
    memcpy(d + (size_t)i * sizeof(T), &v, sizeof(T));
  }
}
uint64_t tex_id(const ImDrawCmd& c) {
  return c.TexRef._TexData ? kAtlas | (uint32_t)c.TexRef._TexData->UniqueID : (uint64_t)(uint32_t)(uintptr_t)c.TexRef._TexID;
}

// columns, each as the difference to the value before, so zstd squeezes them well
void put_list(W& o, const ImDrawList* l) {
  std::vector<const ImDrawCmd*> cmds;
  for (auto& c : l->CmdBuffer)
    if (!c.UserCallback && c.ElemCount) cmds.push_back(&c);
  int nv = l->VtxBuffer.Size, ni = l->IdxBuffer.Size;
  o.put((uint32_t)nv), o.put((uint32_t)ni), o.put((uint32_t)cmds.size());
  for (auto* c : cmds) o.put(c->ClipRect), o.put(tex_id(*c)), o.put(c->VtxOffset), o.put(c->IdxOffset), o.put(c->ElemCount);
  auto* v = l->VtxBuffer.Data;
  for (int k = 0; k < 2; k++) {  // positions in 1/16 pixel, low and high halves apart
    std::vector<uint32_t> d((size_t)nv);
    int32_t last = 0;
    for (int i = 0; i < nv; i++) {
      int32_t q = (int32_t)lrintf(std::clamp((&v[i].pos.x)[k], -1e6f, 1e6f) * 16);
      int32_t e = q - last;
      d[(size_t)i] = ((uint32_t)e << 1) ^ (uint32_t)(e >> 31), last = q;
    }
    column<uint16_t>(o, nv, [&](int i) { return (uint16_t)d[(size_t)i]; });
    column<uint16_t>(o, nv, [&](int i) { return (uint16_t)(d[(size_t)i] >> 16); });
  }
  column<ImVec2>(o, nv, [&](int i) { return v[i].uv; });
  column<ImU32>(o, nv, [&](int i) { return v[i].col; });
  auto* x = l->IdxBuffer.Data;
  column<uint16_t>(o, ni, [&](int i) { return (uint16_t)(x[i] - (i ? x[i - 1] : 0)); });
}
static_assert(sizeof(ImDrawIdx) == 2);

void serve_present(ImDrawData* d) {
  if (!Sv.link) return;
  if (d->Textures)
    for (ImTextureData* t : *d->Textures) {
      uint64_t id = kAtlas | (uint32_t)t->UniqueID;
      if (t->Status == ImTextureStatus_WantCreate || t->Status == ImTextureStatus_WantDestroy || t->Status == ImTextureStatus_Destroyed) Sv.known.erase(id), Sv.dirty.erase(id);
      else if (t->Status == ImTextureStatus_WantUpdates) {
        ImRect r((float)t->UpdateRect.x, (float)t->UpdateRect.y, (float)(t->UpdateRect.x + t->UpdateRect.w), (float)(t->UpdateRect.y + t->UpdateRect.h));
        auto [it, fresh] = Sv.dirty.try_emplace(id, r);
        if (!fresh) it->second.Add(r);
      }
    }
  if (!Sv.viewing) return;
  Sv.link->held = Sv.sent - Sv.acked >= 2;  // a slow line: the next answer brings this picture
  if (Sv.link->held) {
    if (Sv.link->waiting()) wake_output();  // that answer is already here
    return;
  }

  std::set<uint64_t> used;
  std::vector<uint64_t> hs;
  std::vector<W> body;
  for (auto* l : d->CmdLists) {
    for (auto& c : l->CmdBuffer)
      if (!c.UserCallback && c.ElemCount) used.insert(tex_id(c));
    W o;
    put_list(o, l);
    hs.push_back(hash64(o.b.data(), o.b.size()));
    body.push_back(std::move(o));
  }
  bool tex = false;
  for (uint64_t id : used) {
    if (id & kAtlas) {
      ImTextureData* t = nullptr;
      if (d->Textures)
        for (ImTextureData* c : *d->Textures)
          if ((uint32_t)c->UniqueID == (uint32_t)id) t = c;
      if (!t || !t->Pixels) continue;
      auto it = Sv.dirty.find(id);
      if (!Sv.known.count(id)) {
        send_tex(id, t->Width, t->Height, 0, 0, t->Width, t->Height, t->Pixels, (size_t)t->GetPitch(), t->BytesPerPixel);
        Sv.known.insert(id), tex = true;
      } else if (it != Sv.dirty.end()) {
        int x = (int)it->second.Min.x, y = (int)it->second.Min.y, w = (int)it->second.GetWidth(), h = (int)it->second.GetHeight();
        if (w > 0 && h > 0) send_tex(id, t->Width, t->Height, x, y, w, h, (const uint8_t*)t->GetPixelsAt(x, y), (size_t)t->GetPitch(), t->BytesPerPixel), tex = true;
      }
      if (it != Sv.dirty.end()) Sv.dirty.erase(it);
    } else if (!Sv.known.count(id) || Sv.changed.count((unsigned)id)) {
      auto sz = gl_size.find((unsigned)id);
      Bytes px;
      if (sz == gl_size.end() || !read_gl((unsigned)id, sz->second.first, sz->second.second, px)) continue;
      auto [w, h] = sz->second;
      while (std::max(w, h) > 2048) {
        for (int y = 0; y < h / 2; y++)
          for (int x = 0; x < w / 2; x++)
            for (int c = 0; c < 4; c++)
              px[((size_t)y * (w / 2) + x) * 4 + c] = (uint8_t)((px[((size_t)y * 2 * w + x * 2) * 4 + c] + px[((size_t)y * 2 * w + x * 2 + 1) * 4 + c] +
                                                                  px[((size_t)(y * 2 + 1) * w + x * 2) * 4 + c] + px[((size_t)(y * 2 + 1) * w + x * 2 + 1) * 4 + c]) / 4);
        w /= 2, h /= 2;
      }
      send_tex(id, w, h, 0, 0, w, h, px.data(), (size_t)w * 4, 4);
      Sv.known.insert(id), Sv.changed.erase((unsigned)id), tex = true;
    }
  }

  W f;
  f.put(++Sv.sent), f.put(d->DisplaySize), f.put((uint8_t)(ImGui::GetMouseCursor() + 1)), f.put((uint8_t)Sv.control), f.put((uint16_t)body.size());
  uint64_t head = hash64(f.b.data() + 4, f.b.size() - 4) ^ hash64(hs.data(), hs.size() * 8);
  if (head == Sv.last_head && !tex) {
    --Sv.sent;
    return;
  }
  for (size_t i = 0; i < body.size(); i++) {
    auto p = std::find(Sv.prev.begin(), Sv.prev.end(), hs[i]);
    if (p != Sv.prev.end()) f.put((uint8_t)0), f.put((uint16_t)(p - Sv.prev.begin()));
    else f.put((uint8_t)1), f.b.insert(f.b.end(), body[i].b.begin(), body[i].b.end());
  }
  Sv.last_head = head, Sv.prev = std::move(hs);
  Sv.link->post(M_FRAME, std::move(f.b));
}

std::string inbox_path(const std::string& name) {
  std::string dir = util::home() + "/.cache/ccdesk/from-other-pc", n = util::basename(util::replace_all(name, "\\", "/"));
  util::mkdirs(dir);
  for (char& c : n)
    if ((unsigned char)c < 32 || strchr("<>:\"/|?*", c)) c = '_';
  if (n.empty() || n == "." || n == "..") n = "file";
  return dir + "/" + n;
}

void send_shot() {
  int w, h;
  std::vector<unsigned char> px;
  W o;
  std::string path;
  if (plat::grab_screen(w, h, px)) {
    for (size_t i = 3; i < px.size(); i += 4) px[i] = 255;
    stbi_write_jpg_to_func([](void* u, void* d, int n) { ((W*)u)->raw(d, (size_t)n); }, &o, w, h, 4, px.data(), 85);
    path = util::home() + "/.cache/ccdesk/pc-screen.jpg";
    util::write_file(path, std::string((const char*)o.b.data(), o.b.size()));
  }
  Sv.link->post(M_SHOT, std::move(o.b));
}

void serve_msg(const Bytes& m) {
  R r(m, 1);
  switch (m[0]) {
    case M_HELLO: {
      json j = json::parse(r.str(), nullptr, false);
      if (j.is_object()) Sv.takes_files = j.value("files", 0) > 0, Sv.who = j.value("name", std::string("another computer")), A->streak_merge(j.value("streak", json()));
      break;
    }
    case M_VIEW: {
      bool on = r.get<uint8_t>() != 0;
      int take = r.get<uint8_t>();
      int w = r.get<uint16_t>(), h = r.get<uint16_t>();
      float sc = r.get<float>();
      if (!r.ok) break;
      Sv.viewing = on;
      if (on && w >= 200 && h >= 200) Sv.w = w, Sv.h = h;
      if (sc >= 0.5f && sc <= 5 && sc != Sv.scale) {
        Sv.scale = sc;
        if (Sv.control) scale = Sv.applied = sc;
      }
      if (!on) set_control(false);
      else if (take == 1 || (take == 2 && util::now() - Sv.local_at > 5)) set_control(true);
      break;
    }
    case M_INPUT:
      if (Sv.control) Sv.events.push_back(m);  // else it would all be played later
      break;
    case M_ACK: Sv.acked = r.get<uint32_t>(); break;
    case M_TOKENS: hear_tokens(r); break;
    case M_CLIP: Sv.clip = r.str(), Sv.clip_img.clear(); break;
    case M_CLIPIMG: Sv.clip_img = r.str(), Sv.clip.clear(); break;
    case M_SHOTREQ:
      if (r.get<uint8_t>() && g_window && !glfwGetWindowAttrib(g_window, GLFW_ICONIFIED)) glfwIconifyWindow(g_window), Sv.shot_at = util::now() + 0.7;
      else Sv.shot_at = util::now();
      break;
    case M_ATTACH:
      if (Session* s = A->cur()) {
        std::string p = util::home() + "/.cache/ccdesk/pc-screen-" + util::fmt_date(util::now(), "%H%M%S") + ".jpg";
        if (auto d = util::read_file(util::home() + "/.cache/ccdesk/pc-screen.jpg")) util::write_file(p, *d), A->add_attachments(A->composers[s], {p});
        A->view = View::Chat;
      } else A->toast("Open a chat first, then attach the picture.", warn);
      break;
    case M_DROP: {
      std::string name = r.str(), data = r.str();
      if (!r.ok) break;
      std::string p = inbox_path(name);
      util::write_file(p, data);
      if (Session* s = A->cur()) A->add_attachments(A->composers[s], {p}), A->view = View::Chat;
      break;
    }
  }
}

void serve_pump() {
  bool want = cfg().value("link_serve", false);
  serve_set(want);
  if (!want) return;
  {
    std::unique_ptr<net::Channel> c;
    {
      std::lock_guard lk(Sv.m);
      c = std::move(Sv.incoming);
    }
    if (c) {
      drop_link();
      Sv.known.clear(), Sv.dirty.clear(), Sv.prev.clear(), Sv.changed.clear();
      Sv.sent = Sv.acked = 0, Sv.last_head = 0, Sv.who = "another computer", Sv.clip.clear(), Sv.clip_img.clear(), Sv.shot_at = 0;
      Sv.link = std::make_unique<Link>(std::move(c), false);
      Sv.streak = json(), Sv.tokens_at = 0, Sv.tokens.clear(), Sv.takes_files = false;
    }
  }
  if (Sv.link && Sv.link->dead) drop_link();
  if (Sv.link) {
    Bytes m;
    while (Sv.link && Sv.link->poll(m)) serve_msg(m);
    if (Sv.link) say_hello(*Sv.link, Sv.streak), say_tokens(*Sv.link, Sv.tokens_at, Sv.tokens);
    if (Sv.shot_at && util::now() >= Sv.shot_at) Sv.shot_at = 0, send_shot();
  }
  if (Sv.control && scale != Sv.applied) Sv.scale = Sv.applied = scale;
  if (Sv.control != Sv.titled && g_window) {
    Sv.titled = Sv.control;
    glfwSetWindowTitle(g_window, Sv.control ? ("CCDesk, used from " + Sv.who + " ").c_str() : "CCDesk");
  }
}

struct RList { std::unique_ptr<ImDrawList> l; std::vector<uint64_t> tex; };
struct Client {
  std::mutex m;
  bool dialing = false;
  std::unique_ptr<net::Channel> got;
  std::string got_err;
  std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>>(true);
  double next_try = 0;
  int tries = 0;
  std::string err;

  std::unique_ptr<Link> link;
  std::string name;
  bool wrong_version = false;
  bool show = false, control = false, told = false;
  int told_w = 0, told_h = 0;
  float told_scale = 0;
  bool ask = false;
  double soft_at = 0;
  json streak;
  std::unordered_map<uint64_t, Tex> tex;
  double tokens_at = 0;
  std::string tokens;
  std::vector<std::shared_ptr<RList>> lists;
  uint32_t frame = 0;
  int W = 0, H = 0, cursor = 0;
  GLuint fbo = 0, pic = 0;
  int pw = 0, ph = 0;
  bool redraw = false;
  ImVec2 at;
  float k = 1;
  bool hot = false;
  bool held[5] = {};
  ImVec2 sent_pos = ImVec2(-1, -1);
  std::string sent_clip;
  Tex shot;
  std::string shot_jpg;
  bool shot_open = false, shot_wait = false, shot_live = false;
  double shot_time = 0;
} C;

json& pc() {
  json& p = cfg()["link_pc"];
  if (!p.is_object()) p = json::object();
  return p;
}

void client_drop() {
  C.link.reset();
  for (auto& [id, t] : C.tex) images::destroy(t);
  C.tex.clear(), C.lists.clear();
  C.W = C.H = 0, C.told = C.control = false, C.sent_pos = ImVec2(-1, -1), C.sent_clip.clear(), C.shot_wait = C.shot_live = false;
}

void client_dial() {
  std::string host = pc().value("host", std::string()), code = net::clean_code(pc().value("code", std::string()));
  if (host.empty() || code.empty()) return;
  bool tail = host.starts_with("100.");
  std::string socks = tail ? ts::socks() : "";
  std::string alt = pc().value("lan", std::string());
  C.dialing = true;
  std::thread([host, alt, code, socks, alive = C.alive] {
    std::string e, e2;
    std::unique_ptr<net::Channel> c;
    if (!alt.empty()) c = net::dial(alt, remote::kPort, code, "", &e2);
    if (!c) c = net::dial(host, remote::kPort, code, socks, &e);
    if (!*alive) return;
    std::lock_guard lk(C.m);
    C.got = std::move(c), C.got_err = e, C.dialing = false;
    wake_ui();
  }).detach();
}

std::shared_ptr<RList> read_list(R& r) {
  auto o = std::make_shared<RList>();
  uint32_t nv = r.get<uint32_t>(), ni = r.get<uint32_t>(), nc = r.get<uint32_t>();
  if (!r.ok || nv > 20000000 || ni > 60000000 || nc > 1000000) return r.ok = false, o;
  o->l = std::make_unique<ImDrawList>(ImGui::GetDrawListSharedData());
  ImDrawList& l = *o->l;
  l.CmdBuffer.resize(0);
  for (uint32_t i = 0; i < nc && r.ok; i++) {
    ImDrawCmd c;
    c.ClipRect = r.get<ImVec4>();
    o->tex.push_back(r.get<uint64_t>());
    c.VtxOffset = r.get<uint32_t>(), c.IdxOffset = r.get<uint32_t>(), c.ElemCount = r.get<uint32_t>();
    if (c.VtxOffset > nv || c.IdxOffset > ni || c.ElemCount > ni - c.IdxOffset) r.ok = false;
    l.CmdBuffer.push_back(c);
  }
  const uint8_t* col[4];
  for (auto& c : col) c = r.take((size_t)nv * 2);
  auto *uv = r.take((size_t)nv * 8), *cl = r.take((size_t)nv * 4), *ix = r.take((size_t)ni * 2);
  if (!r.ok) return o;
  l.VtxBuffer.resize((int)nv), l.IdxBuffer.resize((int)ni);
  auto u16 = [](const uint8_t* p, size_t i) {
    uint16_t v;
    memcpy(&v, p + i * 2, 2);
    return (uint32_t)v;
  };
  int32_t x = 0, y = 0;
  for (size_t i = 0; i < nv; i++) {
    uint32_t a = u16(col[0], i) | u16(col[1], i) << 16, b = u16(col[2], i) | u16(col[3], i) << 16;
    x += (int32_t)(a >> 1) ^ -(int32_t)(a & 1), y += (int32_t)(b >> 1) ^ -(int32_t)(b & 1);
    ImDrawVert& v = l.VtxBuffer[(int)i];
    v.pos = ImVec2(x / 16.f, y / 16.f);
    memcpy(&v.uv, uv + i * 8, 8), memcpy(&v.col, cl + i * 4, 4);
  }
  uint16_t last = 0;
  for (size_t i = 0; i < ni; i++) l.IdxBuffer[(int)i] = last = (uint16_t)(last + u16(ix, i));
  // the graphics driver doesn't check these
  for (auto& c : l.CmdBuffer)
    for (uint32_t i = 0; i < c.ElemCount; i++)
      if (c.VtxOffset + l.IdxBuffer[(int)(c.IdxOffset + i)] >= nv) return r.ok = false, o;
  return o;
}

void client_tex(const Bytes& m) {
  R r(m, 1);
  uint64_t id = r.get<uint64_t>();
  int d[6];
  for (int& v : d) v = r.get<uint16_t>();
  auto [tw, th, x, y, w, h] = std::tie(d[0], d[1], d[2], d[3], d[4], d[5]);
  uint8_t f = r.get<uint8_t>();
  if (!r.ok || !tw || !th || x + w > tw || y + h > th || tw > 16384 || th > 16384) return;
  size_t n = (size_t)w * h;
  Bytes px;
  const uint8_t* src = nullptr;
  unsigned char* jpg = nullptr;
  if (f == TF_JPEG) {
    int jw, jh, jc;
    jpg = stbi_load_from_memory(r.p, (int)(r.e - r.p), &jw, &jh, &jc, 4);
    if (!jpg || jw != w || jh != h) return stbi_image_free(jpg);
    src = jpg;
  } else if (f == TF_RGBA) {
    if (!(src = r.take(n * 4))) return;
  } else {
    auto* a = r.take(n);
    if (!a) return;
    px.assign(n * 4, 255);
    for (size_t i = 0; i < n; i++) px[i * 4 + 3] = a[i];
    src = px.data();
  }
  Tex& t = C.tex[id];
  if (!t.id || t.w != tw || t.h != th) {
    images::destroy(t);
    Bytes zero((size_t)tw * th * 4);
    t = images::upload(zero.data(), tw, th);
  }
  glBindTexture(GL_TEXTURE_2D, t.id);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, w, h, GL_RGBA, GL_UNSIGNED_BYTE, src);
  stbi_image_free(jpg);
  C.redraw = true;
}

bool client_frame(const Bytes& m) {
  R r(m, 1);
  C.frame = r.get<uint32_t>();
  ImVec2 sz = r.get<ImVec2>();
  C.cursor = (int)r.get<uint8_t>() - 1;
  C.control = r.get<uint8_t>() != 0;
  int n = r.get<uint16_t>();
  std::vector<std::shared_ptr<RList>> l;
  for (int i = 0; i < n && r.ok; i++) {
    if (r.get<uint8_t>() == 0) {
      size_t k = r.get<uint16_t>();
      if (!r.ok || k >= C.lists.size()) return false;
      l.push_back(C.lists[k]);
    } else l.push_back(read_list(r));
  }
  if (!r.ok || !(sz.x >= 1 && sz.y >= 1 && sz.x <= 16384 && sz.y <= 16384)) return false;
  C.lists = std::move(l), C.W = (int)sz.x, C.H = (int)sz.y, C.redraw = true;
  W w;
  w.put(C.frame);
  C.link->post(M_ACK, std::move(w.b));
  return true;
}

void client_msg(const Bytes& m) {
  R r(m, 1);
  switch (m[0]) {
    case M_HELLO: {
      json j = json::parse(r.str(), nullptr, false);
      if (!j.is_object()) break;
      C.name = j.value("name", std::string("PC"));
      A->streak_merge(j.value("streak", json()));
      C.wrong_version = j.value("proto", 0) != kProto || j.value("imgui", 0) != IMGUI_VERSION_NUM;
      if (pc().value("name", std::string()) != C.name) pc()["name"] = C.name, A->save_config();
      break;
    }
    case M_TEX: client_tex(m); break;
    case M_TEXDEL:
      if (auto it = C.tex.find(r.get<uint64_t>()); it != C.tex.end()) images::destroy(it->second), C.tex.erase(it);
      break;
    case M_FRAME:
      if (!client_frame(m)) C.link->ch->close();  // out of step: connect again
      break;
    case M_CLIP: {
      std::string s = r.str();
      C.sent_clip = s;
      glfwSetClipboardString(nullptr, s.c_str());
      break;
    }
    case M_CLIPIMG: {
      std::string p = util::home() + "/.cache/ccdesk/pc-clipboard.png";
      util::write_file(p, r.str());
      plat::copy_image(p);
      break;
    }
    case M_NOTE: {
      std::string t = r.str(), b = r.str();
      if (!C.show || !A->focused) plat::notify((C.name.empty() ? "PC" : C.name) + ": " + t, b);
      break;
    }
    case M_TOAST: A->toast(r.str()); break;
    case M_TOKENS: hear_tokens(r); break;
    case M_OPENED: {
      bool bad = r.get<uint8_t>();
      std::string p = r.str();
      bool page = r.get<uint8_t>();
      std::string anchor = r.str();
      if (bad) A->toast("Couldn't save the files from the PC. Is the disk full?", warn);
      else if (page) A->open_browser(p, anchor);
      else plat::open(p);
      break;
    }
    case M_OPEN: {
      std::string u = r.str();
      if (u.starts_with("https://") || u.starts_with("http://")) plat::open(u);
      break;
    }
    case M_FILE: {
      std::string name = r.str(), data = r.str();
      static const std::set<std::string> ok = {".html", ".htm", ".pdf", ".png", ".jpg", ".jpeg", ".gif", ".webp", ".svg", ".md", ".txt", ".csv", ".json", ".log", ".mp4", ".webm"};
      std::string p = inbox_path(name), ext = util::lower(fs::path(p).extension().generic_string());
      if (!r.ok || !ok.count(ext)) break;  // never something that could run
      util::write_file(p, data);
      plat::open(p);
      break;
    }
    case M_SHOT: {
      C.shot_wait = false, C.shot_time = util::now();
      C.shot_jpg.assign((const char*)r.p, (size_t)(r.e - r.p));
      int w, h, n;
      unsigned char* px = stbi_load_from_memory(r.p, (int)(r.e - r.p), &w, &h, &n, 4);
      images::destroy(C.shot);
      if (px) C.shot = images::upload(px, w, h);
      else C.shot_live = false, A->toast("The PC couldn't take a picture of its screen (is it locked?)", warn);
      stbi_image_free(px);
      break;
    }
  }
}

void client_pump() {
  bool want = pc().value("on", false);
  {
    std::lock_guard lk(C.m);
    if (C.got) {
      client_drop();
      C.err.clear(), C.tries = 0, C.wrong_version = false;
      C.link = std::make_unique<Link>(std::move(C.got), true);
      C.streak = json(), C.tokens_at = 0, C.tokens.clear();
    } else if (!C.got_err.empty()) {
      C.err = std::move(C.got_err), C.got_err.clear();
      static const int wait[] = {1, 2, 4, 8, 15, 30};
      C.next_try = util::now() + (C.show ? std::min(4, wait[std::min(C.tries, 5)]) : wait[std::min(C.tries, 5)]);
      C.tries++;
    }
  }
  if (C.link && C.link->dead) client_drop(), C.err = "connection lost", C.next_try = util::now() + 0.5;
  if (!want && C.link) client_drop();
  if (want && !C.link && !C.dialing && util::now() >= C.next_try) client_dial();
  Bytes m;
  while (C.link && !C.link->dead && C.link->poll(m)) client_msg(m);
  if (C.link && !C.link->dead) say_hello(*C.link, C.streak), say_tokens(*C.link, C.tokens_at, C.tokens);
  if (C.shot_live && C.shot_open && !C.shot_wait && util::now() - C.shot_time > 1 && C.link) {
    C.shot_wait = true;
    C.link->post(M_SHOTREQ, {0});
  }
}

void render_pic() {
  if (!C.redraw || !C.W) return;
  C.redraw = false;
  if (!C.fbo) glGenFramebuffers(1, &C.fbo);
  if (!C.pic || C.pw != C.W || C.ph != C.H) {
    if (C.pic) glDeleteTextures(1, &C.pic);
    glGenTextures(1, &C.pic);
    glBindTexture(GL_TEXTURE_2D, C.pic);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, C.W, C.H, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    for (auto p : {GL_TEXTURE_MIN_FILTER, GL_TEXTURE_MAG_FILTER}) glTexParameteri(GL_TEXTURE_2D, p, GL_LINEAR);
    for (auto p : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T}) glTexParameteri(GL_TEXTURE_2D, p, GL_CLAMP_TO_EDGE);
    C.pw = C.W, C.ph = C.H;
  }
  ImDrawData d;
  d.Valid = true, d.DisplaySize = ImVec2((float)C.W, (float)C.H), d.FramebufferScale = ImVec2(1, 1);
  for (auto& l : C.lists) {
    for (int i = 0; i < l->l->CmdBuffer.Size; i++) {
      auto t = C.tex.find(l->tex[(size_t)i]);
      l->l->CmdBuffer[i].TexRef = ImTextureRef((ImTextureID)(t == C.tex.end() ? 0 : t->second.id));
    }
    d.CmdLists.push_back(l->l.get());
    d.TotalVtxCount += l->l->VtxBuffer.Size, d.TotalIdxCount += l->l->IdxBuffer.Size;
  }
#ifndef IMGUI_DISABLE_OBSOLETE_FUNCTIONS
  d.CmdListsCount = d.CmdLists.Size;
#endif
  glBindFramebuffer(GL_FRAMEBUFFER, C.fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, C.pic, 0);
  ImVec4 b = theme::v4(theme::bg);
  glDisable(GL_SCISSOR_TEST);
  glClearColor(b.x, b.y, b.z, 1);
  glClear(GL_COLOR_BUFFER_BIT);
  ImGui_ImplOpenGL3_RenderDrawData(&d);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

// 1: take control. 2: only if nobody sits at the PC
void tell_view(int w, int h, int take) {
  if (!C.link) return;
  bool on = C.show;
  if (C.told == on && (!on || (w == C.told_w && h == C.told_h && theme::scale == C.told_scale)) && !take) return;
  W o;
  if (!take && !C.told) take = C.ask ? 1 : 2;
  C.ask = false;
  o.put((uint8_t)on), o.put((uint8_t)take), o.put((uint16_t)w), o.put((uint16_t)h), o.put(theme::scale);
  C.link->post(M_VIEW, std::move(o.b));
  C.told = on, C.told_w = w, C.told_h = h, C.told_scale = theme::scale;
}

void send_clip() {
  const char* t = glfwGetClipboardString(nullptr);
  std::string s = t ? t : "";
  if (!s.empty()) {
    if (s == C.sent_clip) return;
    C.sent_clip = s;
    W w;
    w.str(s);
    C.link->post(M_CLIP, std::move(w.b));
    return;
  }
  std::string p = util::home() + "/.cache/ccdesk/clip-to-pc.png";
  if (!plat::clipboard_image(p)) return;
  W w;
  w.str(util::read_file(p).value_or(""));
  C.sent_clip.clear();
  C.link->post(M_CLIPIMG, std::move(w.b));
}

std::string lat_text() {
  if (!C.link) return "";
  float l = C.link->lat;
  if (l <= 0) return "connected";
  char b[80];
  snprintf(b, sizeof b, "%.0f ms", l * 1000);
  return b;
}

void request_shot(bool hide) {
  C.shot_wait = true, C.shot_open = true;
  C.link->post(M_SHOTREQ, {(uint8_t)hide});
}
}  // namespace

void remote::init(App& a) {
  A = &a;
  auto& pio = ImGui::GetPlatformIO();
  static auto set0 = pio.Platform_SetClipboardTextFn;
  static auto get0 = pio.Platform_GetClipboardTextFn;
  pio.Platform_SetClipboardTextFn = [](ImGuiContext* c, const char* t) {
    if (!remote::set_clipboard(t)) set0(c, t);
  };
  pio.Platform_GetClipboardTextFn = [](ImGuiContext* c) -> const char* {
    static std::string s;
    return remote::get_clipboard(s) ? s.c_str() : get0(c);
  };
}

void remote::shutdown() {
  *C.alive = false;
  client_drop();
  if (Sv.acc.joinable()) {
    set_control(false);
    Sv.stop = true;
    Sv.acc.join();
    Sv.link.reset();
  }
  ts::shutdown();
}

void remote::pump() {
  serve_pump();
  ts::pump(cfg().value("link_ts", false) && (pc().value("on", false) || A->view == View::Machines));
  client_pump();
}

void remote::before_frame(GLFWwindow* w) {
  ImGuiIO& io = ImGui::GetIO();
  static bool was = false;
  if (was != C.show) {
    was = C.show;
    if (was) io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableKeyboard;
    else io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
  }
  if (!Sv.link) return;
  auto& q = ImGui::GetCurrentContext()->InputEventsQueue;  // what ImGui kept back from the last batch goes first
  bool here = false;
  ImVec2 mouse(-1, -1);
  for (int i = Sv.control ? Sv.left : 0; i < q.Size; i++) {
    auto& e = q[i];
    if (e.Type == ImGuiInputEventType_MouseButton) here |= e.MouseButton.Down;
    else if (e.Type == ImGuiInputEventType_Key) here |= e.Key.Down;
    else if (e.Type == ImGuiInputEventType_MouseWheel) here = true;
    else if (e.Type == ImGuiInputEventType_MousePos && e.MousePos.PosX > -1e6f) {
      mouse = ImVec2(e.MousePos.PosX, e.MousePos.PosY);
      if (Sv.anchor.x < 0 || util::now() - Sv.anchor_at > 1) Sv.anchor = mouse, Sv.anchor_at = util::now();
      here |= std::hypot(mouse.x - Sv.anchor.x, mouse.y - Sv.anchor.y) > 15;
    }
  }
  if (here) Sv.local_at = util::now();
  if (!Sv.control) return;
  if (here) {
    q.clear();
    set_control(false);
    if (mouse.x >= 0) io.AddMousePosEvent(mouse.x, mouse.y);
    return;
  }
  if (q.Size > Sv.left) q.resize(Sv.left);
  for (auto& m : Sv.events) play(m);
  Sv.events.clear();
  io.DisplaySize = ImVec2((float)Sv.w, (float)Sv.h);
  io.DisplayFramebufferScale = ImVec2(1, 1);
  A->focused = Sv.focus;
  (void)w;
}

static void draw_cover() {
  if (!Sv.control) return;
  int fw, fh;
  glfwGetFramebufferSize(g_window, &fw, &fh);
  if (!Sv.cover) Sv.cover = std::make_unique<ImDrawList>(ImGui::GetDrawListSharedData());
  auto* l = Sv.cover.get();
  l->_ResetForNewFrame();
  l->PushTexture(ImGui::GetIO().Fonts->TexRef);
  l->PushClipRect(ImVec2(0, 0), ImVec2((float)fw, (float)fh));
  l->AddRectFilled(ImVec2(0, 0), ImVec2((float)fw, (float)fh), theme::bg);
  float s = Sv.mine > 0 ? Sv.mine : 1, y = fh * 0.5f - 34 * s;
  auto line = [&](const std::string& t, ImFont* f, float size, ImU32 c) {
    l->AddText(f, size, ImVec2(std::floor((fw - ui::text_w(t.c_str(), f, size)) / 2), std::floor(y)), c, t.c_str());
    y += size * 1.7f;
  };
  line("In use from " + Sv.who, F.semi, 22 * s, text);
  line("Move the mouse or press a key to use it here. The chats keep working.", F.ui, 14 * s, dim);
  l->PopClipRect();
  l->PopTexture();
}

void remote::present(ImDrawData* d, GLFWwindow* w) {
  render_pic();
  if (Sv.acc.joinable()) serve_present(d);
  int fw, fh;
  glfwGetFramebufferSize(w, &fw, &fh);
  if (Sv.control && Sv.cover) {
    d->CmdLists.clear(), d->TotalVtxCount = d->TotalIdxCount = 0;
    d->DisplaySize = ImVec2((float)fw, (float)fh), d->FramebufferScale = ImVec2(1, 1);
    d->AddDrawList(Sv.cover.get());
  }
  if ((fw <= 0 || fh <= 0) && d->Textures)  // minimized: the renderer does nothing then, but glyphs still need their texture
    for (ImTextureData* t : *d->Textures)
      if (t->Status != ImTextureStatus_OK) ImGui_ImplOpenGL3_UpdateTexture(t);
}

bool remote::animating() { return (Sv.control && Sv.left) || (C.shot_live && C.shot_open); }
bool remote::showing_pc() { return C.show; }
bool remote::serving() { return Sv.acc.joinable(); }
bool remote::active() { return Sv.link && Sv.control; }
float remote::own_scale(float s) { return Sv.control ? Sv.mine : s; }

bool remote::set_clipboard(const std::string& s) {
  if (!active()) return false;
  Sv.clip = s;
  W w;
  w.str(s);
  Sv.link->post(M_CLIP, std::move(w.b));
  return true;
}
bool remote::get_clipboard(std::string& s) {
  if (!active()) return false;
  s = Sv.clip;
  return true;
}
bool remote::copy_image(const std::string& png) {
  auto data = util::read_file(png);
  if (!active() || !data) return false;
  W w;
  w.str(*data);
  Sv.link->post(M_CLIPIMG, std::move(w.b));
  return true;
}
bool remote::clipboard_image(const std::string& p) {
  if (!active()) return plat::clipboard_image(p);
  return !Sv.clip_img.empty() && util::write_file(p, Sv.clip_img);
}

bool remote::open(const std::string& u, bool page, const std::string& anchor) {
  if (!active()) return false;
  auto toast = [](const char* t) {
    W w;
    w.str(t);
    Sv.link->post(M_TOAST, std::move(w.b));
  };
  if (u.starts_with("http://") || u.starts_with("https://")) {
    std::string h = u.substr(u.find("//") + 2, 12);
    if (h.starts_with("localhost") || h.starts_with("127.0.0.1") || h.starts_with("0.0.0.0")) {
      toast("Opened on the PC. \"PC screen\" at the top shows it.");
      return false;
    }
    W w;
    w.str(u);
    Sv.link->post(M_OPEN, std::move(w.b));
    return true;
  }
  std::string p = u.starts_with("file://") ? plat::from_file_url(u) : u;
  if (Sv.takes_files) {
    bool text;
    if (!util::is_dir(p) && util::fsize(p) >= 0 && util::fsize(p) <= bundle::kMax && bundle::can_open(p, &text)) {
      Sv.link->send_files(p, {{"page", page}, {"anchor", anchor}});
      return true;
    }
    toast("Opened on the PC. \"PC screen\" at the top shows it.");
    return false;
  }
  static const std::set<std::string> ok = {".html", ".htm", ".pdf", ".png", ".jpg", ".jpeg", ".gif", ".webp", ".svg", ".md", ".txt", ".csv", ".json", ".log", ".mp4", ".webm"};
  if (ok.count(util::lower(fs::path(p).extension().generic_string())) && util::fsize(p) < 100 << 20)
    if (auto d = util::read_file(p)) {
      W w;
      w.str(util::basename(p)), w.str(*d);
      Sv.link->post(M_FILE, std::move(w.b));
      return true;
    }
  toast("Opened on the PC. \"PC screen\" at the top shows it.");
  return false;
}

void remote::notify(const std::string& t, const std::string& b) {
  if (!Sv.link) return;
  W w;
  w.str(t), w.str(b);
  Sv.link->post(M_NOTE, std::move(w.b));
}

void remote::tex_new(unsigned id, int w, int h) {
  gl_size[id] = {w, h};
  if (Sv.link) Sv.changed.insert(id);
}
void remote::tex_gone(unsigned id) {
  gl_size.erase(id);
  Sv.changed.erase(id);
  if (Sv.link && Sv.known.erase(id)) {
    W w;
    w.put((uint64_t)id);
    Sv.link->post(M_TEXDEL, std::move(w.b));
  }
}

bool remote::have_pc() { return !net::clean_code(pc().value("code", std::string())).empty() && !pc().value("host", std::string()).empty(); }

void remote::show_pc(bool on) {
  if (on && !pc().value("on", false)) pc()["on"] = true, A->save_config();
  if (on) C.next_try = 0, C.tries = 0;
  C.show = C.ask = on;
  if (!on) tell_view(0, 0, 0);
}

void remote::after_new_frame() {
  Sv.left = Sv.control ? ImGui::GetCurrentContext()->InputEventsQueue.Size : 0;
  draw_cover();
  if (ImGui::IsKeyPressed(ImGuiKey_F8, false) && have_pc()) show_pc(!C.show);
  if (!C.show || !C.link || !C.told) return;
  ImGuiContext& g = *ImGui::GetCurrentContext();
  W o;
  auto pos = [&](ImVec2 p) {
    if (p == C.sent_pos) return;
    C.sent_pos = p;
    o.put((uint8_t)ImGuiInputEventType_MousePos), o.put((p.x - C.at.x) / C.k), o.put((p.y - C.at.y) / C.k);
  };
  bool moves = false;
  for (auto& e : g.InputEventsTrail) moves |= e.Type == ImGuiInputEventType_MousePos;
  bool uses = false;
  if (C.hot && !C.control) {
    uses = std::fabs(g.IO.MouseDelta.x) + std::fabs(g.IO.MouseDelta.y) > 0;
    for (auto& e : g.InputEventsTrail) uses |= e.Type == ImGuiInputEventType_MouseWheel;
  }
  if (uses && util::now() - C.soft_at > 0.5) C.soft_at = util::now(), tell_view(C.told_w, C.told_h, 2);
  if (C.hot && !moves && ImGui::IsMousePosValid()) pos(g.IO.MousePos);
  for (auto& e : g.InputEventsTrail) {
    uint8_t t = (uint8_t)e.Type;
    if (e.Type == ImGuiInputEventType_MousePos) {
      if (e.MousePos.PosX < -1e6f || (!C.hot && !ImGui::IsAnyMouseDown())) continue;
      pos(ImVec2(e.MousePos.PosX, e.MousePos.PosY));
    } else if (e.Type == ImGuiInputEventType_MouseWheel) {
      if (C.hot) o.put(t), o.put(e.MouseWheel.WheelX), o.put(e.MouseWheel.WheelY);
    } else if (e.Type == ImGuiInputEventType_MouseButton) {
      int b = e.MouseButton.Button;
      if (b < 0 || b >= 5 || (e.MouseButton.Down && !C.hot) || (!e.MouseButton.Down && !C.held[b])) continue;
      if (e.MouseButton.Down && !C.control) tell_view(C.told_w, C.told_h, 1);
      if (e.MouseButton.Down && b == 1) send_clip();
      C.held[b] = e.MouseButton.Down;
      o.put(t), o.put((uint8_t)b), o.put((uint8_t)e.MouseButton.Down);
    } else if (e.Type == ImGuiInputEventType_Key) {
      if (e.Key.Key == ImGuiKey_F8 || C.shot_open) continue;
      if (e.Key.Down && ((e.Key.Key == ImGuiKey_V && g.IO.KeyCtrl) || (e.Key.Key == ImGuiKey_Insert && g.IO.KeyShift))) send_clip();
      o.put(t), o.put((uint32_t)e.Key.Key), o.put((uint8_t)e.Key.Down), o.put(e.Key.AnalogValue);
    } else if (e.Type == ImGuiInputEventType_Text) {
      if (!C.shot_open) o.put(t), o.put((uint32_t)e.Text.Char);
    } else if (e.Type == ImGuiInputEventType_Focus) o.put(t), o.put((uint8_t)e.AppFocused.Focused);
  }
  if (!o.b.empty()) C.link->post(M_INPUT, std::move(o.b));
}

bool remote::drop(const std::vector<std::string>& paths) {
  if (!C.show) return false;
  for (auto& p : paths) {
    if (!C.link || util::is_dir(p) || util::fsize(p) > 200 << 20) {
      A->toast(C.link ? "Only single files up to 200 MB can go to the PC." : "Not connected to the PC.", warn);
      continue;
    }
    W w;
    w.str(util::basename(p)), w.str(util::read_file(p).value_or(""));
    C.link->post(M_DROP, std::move(w.b));
  }
  return true;
}

bool remote::draw(float W, float H) {
  if (!C.show) return false;
  ImGuiViewport* vp = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(vp->Pos), ImGui::SetNextWindowSize(vp->Size);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0);
  ImGui::Begin("##pc", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollWithMouse);
  ImGui::PopStyleVar(3);
  float ts = text_size(), bar = floorf(S(44));
  std::string name = !C.name.empty() ? C.name : pc().value("name", std::string("PC"));
  auto* dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(ImVec2(0, 0), ImVec2(W, bar), panel);
  dl->AddRectFilled(ImVec2(0, bar - 1), ImVec2(W, bar), border);
  ImGui::SetCursorPos(ImVec2(S(8), S(6)));
  if (ui::ghost_button(IC_CHEV_LEFT "  This computer")) show_pc(false);
  if (ImGui::IsItemHovered()) ui::tooltip("Back to this computer's CCDesk (F8). The PC keeps working.");
  ImGui::SameLine(0, S(14));
  ImGui::SetCursorPosY(S(12));
  ui::dot(C.link && C.W ? ok : warn);
  ImGui::SameLine(0, S(8));
  ImGui::SetCursorPosY(S(6));
  ui::text(name.c_str(), F.semi, ts * 0.95f);
  ImGui::SameLine(0, S(10));
  ImGui::SetCursorPosY(S(7));
  std::string st = !C.link ? (C.dialing || C.err.empty() ? "connecting…" : C.err) : C.wrong_version ? "has another CCDesk version: update both" : lat_text();
  ui::text(st.c_str(), F.ui, ts * 0.85f, C.link ? faint : warn);
  if (C.link) {
    ImGui::SameLine(0, S(18));
    ImGui::SetCursorPosY(S(6));
    if (ui::ghost_button(IC_IMAGE "  PC screen")) request_shot(true);
    if (ImGui::IsItemHovered()) ui::tooltip("A picture of the PC's whole screen: a game or window Claude started there. The PC's CCDesk window steps aside first.");
    if (!C.control && C.W) {
      ImGui::SameLine(0, S(8));
      ImGui::SetCursorPosY(S(7));
      ui::text("In use at the PC itself: click in the picture to take over", F.ui, ts * 0.85f, warn);
    }
  }

  float aw = W, ah = H - bar;
  C.hot = false;
  tell_view((int)aw, (int)ah, 0);
  if (C.link && C.W && C.pic) {
    C.k = std::min(aw / C.W, ah / C.H);
    if (C.W == (int)aw && C.H == (int)ah) C.k = 1;
    ImVec2 sz(C.W * C.k, C.H * C.k);
    C.at = ImVec2(floorf((aw - sz.x) / 2), bar + floorf((ah - sz.y) / 2));
    ImGui::SetCursorPos(C.at);
    ImGui::InvisibleButton("##view", sz, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
    C.hot = !C.shot_open && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    if (C.hot && C.cursor >= 0 && C.cursor < ImGuiMouseCursor_COUNT) ImGui::SetMouseCursor(C.cursor);
    dl->AddImage((ImTextureID)C.pic, C.at, ImVec2(C.at.x + sz.x, C.at.y + sz.y), ImVec2(0, 1), ImVec2(1, 0));
  } else {
    ImGui::SetCursorPos(ImVec2(W / 2 - S(200), H * 0.4f));
    ImGui::BeginGroup();
    ui::text(("Connecting to " + name).c_str(), F.semi, ts * 1.3f);
    ImGui::Dummy(ImVec2(0, S(6)));
    ImGui::PushTextWrapPos(W / 2 + S(260));
    ui::text(C.link ? "Connected, waiting for the picture…" : C.err.empty() ? "One moment…" : ("Not yet: " + C.err + ". Trying again.").c_str(), F.ui, ts, faint);
    if (!C.link && C.tries >= 2)
      ui::text(C.err.find("pairing code") != std::string::npos ? "Type the code from the PC's \"My PC\" page into the same page on this computer."
               : "The PC must be on, with CCDesk open and \"Allow another computer\" switched on (its \"My PC\" page). Away from home, Tailscale must be on at both ends.", F.ui, ts * 0.9f, faint);
    ImGui::PopTextWrapPos();
    ImGui::EndGroup();
  }

  if (C.shot_open) {
    dl->AddRectFilled(ImVec2(0, bar), ImVec2(W, H), IM_COL32(0, 0, 0, 200));
    ImGui::SetCursorPos(ImVec2(0, bar));
    ImGui::SetNextWindowPos(ImVec2(0, bar));
    ImGui::BeginChild("##shot", ImVec2(aw, ah));
    float top = S(56), bw = aw - S(48), bh = ah - top - S(24);
    ImGui::SetCursorPos(ImVec2(S(24), S(12)));
    if (ui::button(IC_PLUS "  Attach to the chat", ImVec2(0, 0), true, C.shot.id != 0) && C.link) {
      C.link->post(M_ATTACH, {});
      C.shot_open = C.shot_live = false;
    }
    ImGui::SameLine();
    if (ui::ghost_button(C.shot_wait ? "Taking it…" : IC_REFRESH "  Again") && !C.shot_wait && C.link) request_shot(false);
    ImGui::SameLine();
    ui::check("Every second", &C.shot_live);
    ImGui::SameLine();
    if (ui::ghost_button(IC_COPY "  Copy") && !C.shot_jpg.empty()) {
      std::string p = util::home() + "/.cache/ccdesk/pc-screen-copy.jpg";
      util::write_file(p, C.shot_jpg), plat::copy_image(p);
    }
    ImGui::SameLine();
    if (ui::ghost_button(IC_TIMES "  Close") || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) C.shot_open = C.shot_live = false;
    if (C.shot.id) {
      float k = std::min(bw / C.shot.w, bh / C.shot.h);
      ImVec2 a = ImGui::GetWindowPos();
      a.x += (aw - C.shot.w * k) / 2, a.y += top;
      ImGui::GetWindowDrawList()->AddImage((ImTextureID)C.shot.id, a, ImVec2(a.x + C.shot.w * k, a.y + C.shot.h * k));
    }
    ImGui::EndChild();
  }
  ImGui::End();
  return true;
}

void remote::draw_pc_button(float w) {
  if (!have_pc()) return;
  std::string n = pc().value("name", std::string());
  if (n.empty()) n = "my PC";
  ImVec2 p = ImGui::GetCursorScreenPos();
  if (ui::ghost_button((IC_DESKTOP "  Open " + n).c_str(), ImVec2(w, 0))) show_pc(true);
  if (ImGui::IsItemHovered()) ui::tooltip(C.link ? "Connected. Shows the PC's CCDesk here (F8)." : "Shows the PC's CCDesk here (F8).");
  float h = ImGui::GetItemRectSize().y;
  ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(p.x + w - S(14), p.y + h / 2), S(4), C.link ? ok : pc().value("on", false) ? warn : faint);
}

namespace {
struct Finder {
  std::mutex m;
  std::vector<net::Found> lan;
  bool busy = false;
  double last = 0;
} N;
void find_pcs() {
  if (N.busy || util::now() - N.last < 5) return;
  N.busy = true, N.last = util::now();
  std::thread([] {
    auto v = net::beacon_ask(remote::kPort, 1200);
    std::lock_guard lk(N.m);
    N.lan = std::move(v), N.busy = false;
    wake_ui();
  }).detach();
}
void line_of(const char* s, ImU32 c = 0) {
  ImGui::PushTextWrapPos(ImGui::GetContentRegionAvail().x + ImGui::GetCursorPosX());
  ui::text(s, F.ui, text_size() * 0.9f, c ? c : dim);
  ImGui::PopTextWrapPos();
}
}  // namespace

void remote::draw_page(float cw) {
  float ts = text_size(), fh = ImGui::GetFrameHeight();
  sui::page_begin(*A, cw);
  float W = sui::width();
  sui::group("Use your PC from here", "Shows the CCDesk that runs on the PC, with its chats, accounts and handoffs. The PC does the work.", IC_DESKTOP, ui::tint(5));
  if (have_pc()) {
    std::string n = pc().value("name", std::string("PC"));
    if (n.empty()) n = "PC";
    std::string st = C.link ? "connected, " + lat_text() : !pc().value("on", false) ? "not connected" : C.err.empty() ? "connecting…" : C.err;
    if (sui::block("")) {
      ImVec2 p = ImGui::GetCursorScreenPos();
      auto* dl = ImGui::GetWindowDrawList();
      float t = ts * 2.6f, bw = S(120), x = p.x + t + S(12);
      ImU32 c = C.link ? ok : pc().value("on", false) ? warn : faint;
      ui::tile_at(dl, p, t, IC_DESKTOP, ui::tint(5));
      ui::dtext(dl, ImVec2(x, p.y + t * 0.28f), n.c_str(), F.semi, ts * 1.02f, text, W - t - bw - S(26));
      dl->AddCircleFilled(ImVec2(x + S(4), p.y + t * 0.77f), S(4), c);
      ui::dtext(dl, ImVec2(x + S(15), p.y + t * 0.77f), st.c_str(), F.ui, ts * 0.84f, dim, W - t - bw - S(40));
      ImGui::SetCursorScreenPos(ImVec2(p.x + W - bw, p.y + (t - fh) * 0.5f));
      if (ui::button(IC_DESKTOP "  Open", ImVec2(bw, 0), true)) show_pc(true);
      ImGui::SetCursorScreenPos(p);
      ImGui::Dummy(ImVec2(W, t));
      sui::block_end();
    }
    bool on = pc().value("on", false);
    if (sui::sw("Stay connected", &on, "Keeps the link open while you use this computer's own CCDesk, so the PC's notifications show up here.")) pc()["on"] = on, C.next_try = 0, A->save_config();
    if (sui::action("This PC", "Forget this PC", "Removes it from this computer. You need its code to connect again.")) pc() = json::object(), A->save_config();
  } else {
    find_pcs();
    static std::string host, code, name, lan;
    std::vector<net::Found> f;
    {
      std::lock_guard lk(N.m);
      f = N.lan;
    }
    auto own = net::own_addresses();
    if (sui::block("")) {
      bool any = false;
      for (auto& q : f)
        if (std::find(own.begin(), own.end(), q.host) == own.end()) {
          any = true;
          std::string sub = q.host + ", this network";
          if (ui::row((q.name + q.host).c_str(), q.name.c_str(), {.icon = IC_DESKTOP, .col = ui::tint(5), .sel = lan == q.host && !lan.empty(), .sub = sub.c_str(), .w = W})) {
            host = lan = q.host, name = q.name;
            for (auto& t : ts::peers())
              if (util::lower(t.name) == util::lower(q.name)) host = t.ip;
          }
        }
      for (auto& t : ts::peers()) {
        bool there = false;
        for (auto& q : f) there |= util::lower(q.name) == util::lower(t.name);
        if (there || t.os == "android" || t.os == "iOS") continue;
        any = true;
        std::string sub = t.ip + ", Tailscale" + (t.online ? "" : ", offline");
        if (ui::row((t.name + t.ip).c_str(), t.name.c_str(), {.icon = IC_GLOBE, .col = t.online ? ui::tint(0) : faint, .sel = host == t.ip && lan.empty(), .sub = sub.c_str(), .w = W}))
          host = t.ip, name = t.name, lan.clear();
      }
      if (!any) {
        ImVec2 p = ImGui::GetCursorScreenPos();
        auto* dl = ImGui::GetWindowDrawList();
        float t = ts * 2.0f;
        if (N.busy) ui::busy_tile(dl, p, t, ui::tint(5));
        else ui::tile_at(dl, p, t, IC_SEARCH, dim);
        ui::dtext(dl, ImVec2(p.x + t + S(11), p.y + t * 0.5f), N.busy ? "Looking for PCs on this network…" : "No PC found on this network", F.medium, ts * 0.92f, dim, W - t - S(12));
        ImGui::Dummy(ImVec2(W, t));
      }
      sui::block_end();
    }
    if (sui::block("Connect", "The address and the code are on the PC's own \"My PC\" page, once \"Allow another computer\" is on there.")) {
      float g = S(8), bw = S(110), iw = (W - bw - g * 2) * 0.5f;
      bool wide = iw > S(150);
      if (!wide) iw = (W - g) * 0.5f;
      ImGui::SetNextItemWidth(iw);
      ui::input_hint("##host", "Address, e.g. 192.168.0.10", &host);
      ImGui::SameLine(0, g);
      ImGui::SetNextItemWidth(iw);
      ui::input_hint("##code", "Code shown on the PC", &code, ImGuiInputTextFlags_CharsUppercase);
      if (wide) ImGui::SameLine(0, g);
      std::string c = net::clean_code(code), h = util::trim(host);
      if (ui::button("Connect", ImVec2(wide ? bw : W, 0), true, !c.empty() && !h.empty())) {
        pc() = {{"host", h}, {"lan", h == lan ? "" : lan}, {"name", name}, {"code", c}, {"on", true}};
        A->save_config();
        code.clear();
        show_pc(true);
      }
      sui::block_end();
    }
  }

  sui::group("Away from home", "Tailscale connects your own computers over the internet. Free, sign in with the same account on both.", IC_GLOBE, ui::tint(0));
  bool use = cfg().value("link_ts", false);
  auto st = ts::state();
  if (plat::win ? st == ts::St::None || st == ts::St::Off : !use || st == ts::St::None) {
    if (sui::action("Tailscale", plat::win ? "Get Tailscale" : "Set up Tailscale",
                    plat::win ? nullptr : "Downloads it into ~/.local/share/ccdesk/tailscale (about 60 MB). It only runs while the link to your PC is on, inside your account, without root.")) {
      cfg()["link_ts"] = true;
      A->save_config();
      ts::setup();
    }
  } else {
    const char* t = st == ts::St::On ? "On" : st == ts::St::Login ? "Needs you to sign in" : st == ts::St::Installing ? "Downloading…" : st == ts::St::Starting ? "Starting…" : "Off";
    sui::status("Tailscale", t, st == ts::St::On ? ok : warn);
    if (!ts::my_ip().empty()) sui::status("This computer's address", ts::my_ip());
    if (st == ts::St::Login && sui::action("Your Tailscale account", "Sign in")) ts::login();
    if (!plat::win && sui::action("Use Tailscale", "Turn off")) cfg()["link_ts"] = false, A->save_config();
  }
  if (!ts::error().empty() && sui::block("")) line_of(ts::error().c_str(), bad), sui::block_end();

  sui::group("Let another computer use this CCDesk", "Switch this on at the PC. Only a computer with the code can connect; everything between them is encrypted.", IC_LINK, ui::tint(1));
  bool on = cfg().value("link_serve", false);
  if (sui::sw("Allow another computer", &on, "This computer stays awake while this is on.")) cfg()["link_serve"] = on, A->save_config();
  if (on) {
    std::string e;
    {
      std::lock_guard lk(Sv.m);
      e = Sv.err;
    }
    std::string a;
    for (auto& ip : net::own_addresses()) a += (a.empty() ? "" : "   or   ") + ip;
    if (sui::block("Code", "Type it on the other computer, on its \"My PC\" page.")) {
      ImGui::AlignTextToFramePadding();
      ui::text(Sv.code.c_str(), F.mono, ts * 1.5f, ui::tint(1));
      ImGui::SameLine(0, S(12));
      if (ui::icon_button("cpc", IC_COPY, "Copy the code")) util::set_clipboard(Sv.code), A->toast("Copied", ok);
      sui::block_end();
    }
    sui::status("Address", a);
    if (!e.empty()) sui::status("Not reachable", e, bad);
    else sui::status("Status", Sv.link ? (Sv.control ? "In use from " : "Connected: ") + Sv.who : "Ready", Sv.link ? ok : dim);
    if (sui::action("Change the code", IC_KEY "  New code", "Computers that connected before need the new one too.")) {
      cfg()["link_code"] = net::new_code();
      A->save_config();
      serve_set(false);
    }
  }
  if (plat::win) {
    static int as = -1;
    if (as < 0) as = plat::autostart();
    bool b = as != 0;
    if (sui::sw("Open CCDesk when I sign in to Windows", &b)) plat::autostart(b), as = b;
  }
  sui::page_end();
}
