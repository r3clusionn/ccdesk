#include "mathtex.h"

#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

#include "quickjs.h"
#include "util.h"

static const char kMathJax[] = {
#embed "mathjax-bundle.js"
    , 0};

void wake_ui();

namespace mathtex {
namespace {
struct Job {
  std::string key, tex;
  bool display;
  float font_px;
  unsigned rgba;
};
struct Done {
  std::string key;
  std::vector<unsigned char> px;
  int w = 0, h = 0;
  float descent = 0;
  bool failed = false;
};

std::mutex mu;
std::condition_variable cv;
std::deque<Job> jobs;
std::deque<Done> done;
std::unordered_map<std::string, Tex> cache;
std::unordered_map<std::string, bool> inflight;
std::thread worker;
std::atomic<bool> quit{false};
std::atomic<int> active{0};

double attr_ex(const std::string& svg, const char* name) {
  std::string pat = std::string(name) + "=\"";
  auto p = svg.find(pat);
  if (p == std::string::npos) return 0;
  return atof(svg.c_str() + p + pat.size());
}

double valign_ex(const std::string& svg) {
  auto p = svg.find("vertical-align:");
  if (p == std::string::npos) return 0;
  return atof(svg.c_str() + p + 15);
}

void run() {
  JSRuntime* rt = JS_NewRuntime();
  JS_SetMaxStackSize(rt, 8 * 1024 * 1024);
  JSContext* ctx = JS_NewContext(rt);
  JSValue r = JS_Eval(ctx, kMathJax, sizeof(kMathJax) - 1, "mathjax.js", JS_EVAL_TYPE_GLOBAL);
  bool ok = !JS_IsException(r);
  JS_FreeValue(ctx, r);
  JSValue global = JS_GetGlobalObject(ctx);
  JSValue fn = JS_GetPropertyStr(ctx, global, "tex2svg");

  while (!quit) {
    Job j;
    {
      std::unique_lock lk(mu);
      cv.wait(lk, [] { return quit || !jobs.empty(); });
      if (quit) break;
      j = std::move(jobs.front());
      jobs.pop_front();
    }
    active++;
    Done d;
    d.key = j.key;
    std::string svg;
    if (ok) {
      JSValue args[2] = {JS_NewStringLen(ctx, j.tex.data(), j.tex.size()), JS_NewBool(ctx, j.display)};
      JSValue out = JS_Call(ctx, fn, global, 2, args);
      JS_FreeValue(ctx, args[0]);
      if (!JS_IsException(out)) {
        const char* s = JS_ToCString(ctx, out);
        if (s) svg = s;
        JS_FreeCString(ctx, s);
      } else {
        JS_FreeValue(ctx, JS_GetException(ctx));
      }
      JS_FreeValue(ctx, out);
    }
    if (svg.empty() || svg.starts_with("ERR:") || svg.find("data-mjx-error") != std::string::npos ||
        svg.find("<svg") == std::string::npos) {
      d.failed = true;
    } else {
      double ex = j.font_px * 0.5;  // MathJax assumes 1ex = 0.5em
      double w_ex = attr_ex(svg, "width"), h_ex = attr_ex(svg, "height");
      d.w = (int)(w_ex * ex + 0.999);
      d.h = (int)(h_ex * ex + 0.999);
      d.descent = (float)(-valign_ex(svg) * ex);
      char hex[8];
      snprintf(hex, sizeof hex, "#%02x%02x%02x", j.rgba & 0xFF, (j.rgba >> 8) & 0xFF, (j.rgba >> 16) & 0xFF);
      svg = util::replace_all(svg, "currentColor", hex);
      if (d.w <= 0 || d.h <= 0 || d.w > 8000 || d.h > 4000 || !images::rasterize_svg(svg, d.w, d.h, d.px))
        d.failed = true;
    }
    active--;
    {
      std::lock_guard lk(mu);
      done.push_back(std::move(d));
    }
    wake_ui();
  }
  JS_FreeValue(ctx, fn);
  JS_FreeValue(ctx, global);
  JS_FreeContext(ctx);
  JS_FreeRuntime(rt);
}

}  // namespace

void start() {
  if (!worker.joinable()) worker = std::thread(run);
}

void stop() {
  quit = true;
  cv.notify_all();
  if (worker.joinable()) worker.join();
}

const Tex* get(const std::string& tex, bool display, float font_px, unsigned rgba) {
  std::string key = std::to_string((int)(font_px * 4)) + (display ? "D" : "I") + std::to_string(rgba) + tex;
  auto it = cache.find(key);
  if (it != cache.end()) return &it->second;
  if (!inflight[key]) {
    inflight[key] = true;
    std::lock_guard lk(mu);
    jobs.push_back({key, tex, display, font_px, rgba});
    cv.notify_one();
  }
  return nullptr;
}

bool upload_pending() {
  std::deque<Done> ready;
  {
    std::lock_guard lk(mu);
    ready.swap(done);
  }
  for (auto& d : ready) {
    Tex t;
    if (d.failed) t.failed = true;
    else {
      t = images::upload(d.px.data(), d.w, d.h);
      t.descent = d.descent;
    }
    cache[d.key] = t;
    inflight.erase(d.key);
  }
  return !ready.empty();
}

bool busy() {
  std::lock_guard lk(mu);
  return !jobs.empty() || active > 0;
}

}  // namespace mathtex
